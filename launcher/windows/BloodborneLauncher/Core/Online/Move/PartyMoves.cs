using System.Collections.Concurrent;
using System.IO;
using System.Security.Cryptography;
using System.Text;
using BloodborneLauncher.Core.Online.Friends;

namespace BloodborneLauncher.Core.Online.Move;

/// <summary>What come along and a failed join need from the launcher's window (MoveActions there; a fake in the tests).
/// Every call may come from a thread-pool thread; the implementation marshals to the UI itself. The game is never killed
/// mid-save: CloseGameAsync posts the game's clean quit first and only then uses GameRunner's stop for what is left.</summary>
public interface IMoveActions
{
    /// <summary>This player's display name (the host's name in a come-along message).</summary>
    string OwnName { get; }
    Task CloseGameAsync(string userDir);
    /// <summary>Join <paramref name="party"/> (come along); <paramref name="hostKeyId"/>: the key id its host must answer with
    /// (null: none known, the pasted-code rules apply).</summary>
    Task JoinPartyAsync(string hostName, FriendStatus party, byte[]? hostKeyId);
    /// <summary>A message for the player.</summary>
    void Notice(Notice notice, string text);
}

/// <summary>
/// The I/O around come along (friends.md D) and a failed join's messages (F2 rows 7 and 8), one per
/// <see cref="OnlineService"/> and driven by its loop (every 500 ms, also while no game runs): reads the game's answers
/// (party_requests.json), hands questions to the game one command at a time, opens the host-signed messages of the
/// service's guest session (kind 4, <see cref="PartyMessages"/>), runs the flow's effects and feeds their results back.
/// Never logs codes, keys or names.
/// </summary>
public sealed class PartyMoves : IAsyncDisposable
{
    public static TimeSpan CloseWait { get; set; } = TimeSpan.FromSeconds(20);

    private readonly OnlineService _service;
    private readonly IMoveActions _actions;
    private readonly ConcurrentQueue<Func<long, (ComeAlongFlow? Flow, List<MoveEffect>? Effects)>> _events = new();
    private readonly ReplayGuard _guard = new();
    private readonly Queue<byte[]> _commands = new();
    private readonly HashSet<string> _asks = new(StringComparer.Ordinal);
    private readonly HashSet<string> _seenRefs = new(StringComparer.Ordinal);
    private readonly byte[] _slotSalt = RandomNumberGenerator.GetBytes(16);
    private readonly CancellationTokenSource _stop = new();
    private readonly ConcurrentDictionary<PartyRefusal, int> _refused = new();
    private GameBridge? _bridge;
    private string? _bridgeDir;
    private bool _wasRunning;
    private string _userDir = "";

    private MailboxGuest? _guestBox;
    private ComeAlongFlow? _come;

    // F2 rows 7 / 8 for the run being watched
    private PartyRun? _watchRun;
    private long? _joiningSince;
    private bool _helloSeen, _wasIn, _notHostingTold, _refusalTold;
    private bool? _hostLiveSent;

    public PartyMoves(OnlineService service, IMoveActions actions)
    {
        _service = service;
        _actions = actions;
    }

    public ComeAlongFlow? ComeAlong => _come;
    public IReadOnlyDictionary<PartyRefusal, int> Refused => _refused;
    internal IMoveActions Actions => _actions;
    private OnlineClient Client => _service.Client!;

    // ---------------------------------------------------------------- the loop

    internal Task TickAsync(GameView? view, PartyRun? run)
    {
        if (_service.Client == null) return Task.CompletedTask;
        var now = Client.NowMs;
        var running = view?.Running == true;
        if (view != null) _userDir = view.UserDir;
        if (running && (!_wasRunning || _bridgeDir != _userDir))
        {
            _bridge = new GameBridge(_userDir);
            _bridgeDir = _userDir;
            _bridge.SkipExisting();
            _commands.Clear();
        }
        if (!running && _wasRunning)
        {
            _commands.Clear();
            // a question the game took with it counts as closed (the engine may not get to write that answer)
            if (_come is { Phase: ComePhase.Asked } come) Apply(come.Answer("closed", now));
        }
        _wasRunning = running;
        Sync();
        while (_events.TryDequeue(out var e))
        {
            var (flow, effects) = e(Client.NowMs);
            if (effects != null && (flow == null || ReferenceEquals(flow, _come))) Apply(effects);
        }
        var status = running ? SeamlessSession.Read(_userDir) : null;
        if (running && _bridge != null)
            foreach (var request in _bridge.ReadNewRequests()) GameAnswer(request, now);
        Watch(run, status, now);
        if (running) Pump();
        return Task.CompletedTask;
    }

    /// <summary>Follows the service's guest session: its host-signed messages are read.</summary>
    private void Sync()
    {
        if (_service.Guest is { } guest && !ReferenceEquals(guest, _guestBox))
        {
            _guestBox = guest;
            guest.PartyBlob += blob => _events.Enqueue(now => GuestBlob(guest, blob, now));
        }
        else if (_service.Guest == null) _guestBox = null;
    }

    /// <summary>A blob for a member's tag that is not relay candidates: a host-signed party message, verified against the hello
    /// the session trusted.</summary>
    private (ComeAlongFlow?, List<MoveEffect>?) GuestBlob(MailboxGuest guest, byte[] blob, long now)
    {
        if (guest.Hello is not { } hello) return (null, null);
        var (priv, _) = guest.JoinKeyCopy();
        try
        {
            var m = PartyMessages.OpenParty(guest.Box, priv, hello.SignPub, blob, _guard, now, out var why);
            if (m == null)
            {
                if (why != PartyRefusal.NotSealedToUs) _refused.AddOrUpdate(why, 1, (_, n) => n + 1);
                return (null, null);
            }
            switch (m.Type)
            {
                case PartyMessageType.ComeAlong:
                    if (_come is { Phase: not ComePhase.Done } || !_seenRefs.Add(m.RefKey)) return (null, null);
                    _come = ComeAlongFlow.Start(m, AskIds.New(), out var come);
                    return (_come, come);
                case PartyMessageType.NoRoom:
                    if (!_seenRefs.Add(m.RefKey)) return (null, null);
                    return (null, new List<MoveEffect> { new Notice(MoveNotice.NoRoom, m.Host, m.Target) });
            }
            return (null, null);
        }
        finally { CryptographicOperations.ZeroMemory(priv); }
    }

    /// <summary>The game's answers to the questions this class asked.</summary>
    private void GameAnswer(GameRequest r, long now)
    {
        if (r.Type != "answer" || !_asks.Remove(r.Id)) return;
        if (_come != null && r.Id == _come.AskId) Apply(_come.Answer(r.Answer, now));
    }

    /// <summary>T1: what the title's login wait shows: "isn't hosting" while this says not live (no word: the cause).</summary>
    private void SendHostLive(bool? live)
    {
        if (live is not { } word || word == _hostLiveSent) return;
        _hostLiveSent = word;
        _commands.Enqueue(PartyCommandWriter.SerializeOnlineHost(word));
    }

    /// <summary>F2 rows 7 and 8 while a join with a mailbox runs.</summary>
    private void Watch(PartyRun? run, SeamlessSession.Status? status, long now)
    {
        if (!ReferenceEquals(run, _watchRun))
        {
            _watchRun = run;
            _joiningSince = null;
            _helloSeen = _wasIn = _notHostingTold = _refusalTold = false;
            _hostLiveSent = null;
        }
        if (run is not { Mode: "join" } || status == null) return;
        var guest = _guestBox;
        if (guest == null) return;  // no mailbox (online features off, a LAN or plain address): the title tells the cause
        if (guest.Hello != null) _helloSeen = true;
        if (PartyStates.InParty(status.role, status.state)) _wasIn = true;
        if (PartyStates.Joining(status.role, status.state)) _joiningSince ??= now;
        // T1: the title says "isn't hosting" while this join's host is not live
        var live = guest.Hello is { } h && JoinFailure.HostLive(h.T, guest.State is GuestJoinState.HostChanged or GuestJoinState.WrongHost, now);
        SendHostLive(JoinFailure.TitleWord(live, _helloSeen, _joiningSince, now));
        if (!_notHostingTold && guest.State is not (GuestJoinState.HostChanged or GuestJoinState.WrongHost) && !_wasIn &&
            JoinFailure.NotHosting(_joiningSince, _helloSeen, now))
        {
            _notHostingTold = true;
            Apply(new() { new Notice(MoveNotice.HostNotHosting, run.HostName) });
        }
        if (!_refusalTold && JoinFailure.Refusal(status.role, status.state, status.detail, _wasIn) is { } reason)
        {
            _refusalTold = true;
            Apply(new() { new Notice(MoveNotice.Refused, run.HostName, reason) });
        }
    }

    // ---------------------------------------------------------------- effects

    private void Apply(List<MoveEffect>? effects)
    {
        if (effects == null) return;
        foreach (var effect in effects) Do(effect);
    }

    private void Do(MoveEffect effect)
    {
        var flow = _come;
        switch (effect)
        {
            case AskInGame a:
                _asks.Add(a.Id);
                _commands.Enqueue(PartyCommandWriter.SerializeAsk(a.Id, a.Kind, a.Who, a.Target, a.Count));
                break;
            case CloseGame when flow != null:
                var dir = _userDir;
                _ = Task.Run(async () =>
                {
                    try { await _actions.CloseGameAsync(dir).ConfigureAwait(false); }
                    catch (Exception e) when (e is IOException or InvalidOperationException or UnauthorizedAccessException or TaskCanceledException) { }
                    _events.Enqueue(now => (flow, flow.GameClosed(now)));
                });
                break;
            case Notice notice:
                _actions.Notice(notice, MoveTexts.Text(notice));
                break;
            case JoinParty j:
                _ = Task.Run(() => _actions.JoinPartyAsync(j.HostName, j.Party, j.HostKey));
                break;
        }
    }

    private byte[] Slot(byte[] tag, string purpose) =>
        SHA256.HashData(OnlineCrypto.Concat(_slotSalt, tag, Encoding.ASCII.GetBytes(purpose)))[..16];

    /// <summary>Puts a host-signed message for one member (3 tries, 3 s apart); true when the mailbox took it.</summary>
    private async Task<bool> SendAsync(MailboxHost box, SendParty s)
    {
        try
        {
            for (var attempt = 0; attempt < 3 && !_stop.IsCancellationRequested; attempt++)
            {
                var blob = PartyMessages.PartyBlob(box.Box, Client.Identity, s.JoinPub, s.Message, Client.NowMs);
                if (await box.PutAsync(s.Tag, blob, Slot(s.Tag, PartyMessages.TypeName(s.Message.Type)), _stop.Token).ConfigureAwait(false)) return true;
                await Task.Delay(3000, _stop.Token).ConfigureAwait(false);
            }
        }
        catch (Exception e) when (e is OperationCanceledException or ArgumentException) { }
        return false;
    }

    private static readonly object CommandLock = new();

    /// <summary>The questions for the running game, into its command queue (<see cref="GameCommandQueue"/>: numbered,
    /// acknowledged, sent again until the game has them).</summary>
    private void Pump()
    {
        if (_commands.Count == 0 || _userDir.Length == 0) return;
        lock (CommandLock)
            while (_commands.TryDequeue(out var bytes)) PartyCommandWriter.WriteBytes(_userDir, bytes, this);
    }

    // ---------------------------------------------------------------- come along, host side

    /// <summary>The members of this player's hosted party its mailbox can reach (come along goes to these).</summary>
    public int ReachableGuests => _service.Host?.Members().Count ?? 0;

    /// <summary>"Come along" (friends.md D): this host accepted an invite to <paramref name="targetName"/>'s party; each member
    /// of its own party gets the new party's status (host-signed, sealed to its tag) as far as that party has seats, the rest
    /// "no room". Returns the members whose come-along the mailbox took (waits at most ~8 s), before this host's own join.
    /// <paramref name="targetKeyId"/>: the target host's key id, which each member's join then expects (review S4).</summary>
    public async Task<int> BringGuestsAsync(string targetName, FriendStatus party, byte[]? targetKeyId = null)
    {
        if (_service.Host is not { } box || _service.Client == null) return 0;
        var members = box.Members();  // the members the host's game has in its party (review S1), never a sender's own word
        if (members.Count == 0) return 0;
        var effects = ComeAlongPlan.Effects(members, _actions.OwnName, NameRules.Clean(targetName), party, () => RandomNumberGenerator.GetBytes(16),
            targetKeyId is { Length: OnlineCrypto.KeyIdLength } ? targetKeyId : null);
        var comeAlong = effects.OfType<SendParty>().Where(s => s.Message.Type == PartyMessageType.ComeAlong).ToList();
        var sends = effects.OfType<SendParty>().ToDictionary(s => s, s => SendAsync(box, s));
        await Task.WhenAny(Task.WhenAll(sends.Values), Task.Delay(8000)).ConfigureAwait(false);
        foreach (var notice in effects.OfType<Notice>()) _actions.Notice(notice, MoveTexts.Text(notice));
        // the members whose come-along the mailbox took within the wait (a refused put, e.g. 429, is not "asked")
        return comeAlong.Count(s => sends[s].IsCompletedSuccessfully && sends[s].Result);
    }

    public ValueTask DisposeAsync()
    {
        _stop.Cancel();
        return ValueTask.CompletedTask;
    }
}
