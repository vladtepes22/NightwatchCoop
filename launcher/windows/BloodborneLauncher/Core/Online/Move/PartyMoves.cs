using System.Collections.Concurrent;
using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core.Online.Friends;

namespace BloodborneLauncher.Core.Online.Move;

/// <summary>How a VPN step ended: ok, or the reason in the player's words (F2 row 13).</summary>
public sealed record VpnOutcome(bool Ok, string Why);

/// <summary>What the move needs from the launcher's window (MoveActions there; a fake in the tests). Every call may come from
/// a thread-pool thread; the implementation marshals to the UI itself. The game is never killed mid-save: CloseGameAsync posts
/// the game's clean quit first and only then uses GameRunner's stop for what is left.</summary>
public interface IMoveActions
{
    /// <summary>The Nightwatch VPN can connect without an install first (the question then has no install line).</summary>
    bool VpnInstalled { get; }
    /// <summary>This player's display name (the host's name in a move message).</summary>
    string OwnName { get; }
    Task CloseGameAsync(string userDir);
    /// <summary>Install (the player said yes in game; Windows asks for permission), enroll and connect. Never asks again in the launcher.</summary>
    Task<VpnOutcome> ConnectVpnAsync();
    /// <summary>Starts the game as a guest of <paramref name="joinCode"/> (the code it joined before, for the start's checks)
    /// with <paramref name="env"/> (MoveEnv.Restart: it takes its code from the code file). True when the game runs.</summary>
    Task<bool> StartGuestAsync(string joinCode, string password, IReadOnlyDictionary<string, string> env);
    /// <summary>Starts the game hosting on the VPN route with Continue on the same save (MoveEnv.HostRestart). True when it runs.</summary>
    Task<bool> StartHostAsync();
    /// <summary>The friends join path for a party's status (come along).</summary>
    /// <summary>Join <paramref name="party"/> (come along); <paramref name="hostKeyId"/>: the key id its host must answer with
    /// (null: none known, the pasted-code rules apply).</summary>
    Task JoinPartyAsync(string hostName, FriendStatus party, byte[]? hostKeyId);
    /// <summary>A message for the player; <paramref name="final"/>: the VPN failed too (F2 row 13, with the report action).</summary>
    void Notice(Notice notice, string text, bool final);
    /// <summary>A guest failed with this host here (the network mark from two hosts on). Called off the UI thread.</summary>
    void NoteFailedHost(byte[] hostKeyId);
    /// <summary>A guest could not reach this host's party: the host's network is marked. Called off the UI thread.</summary>
    void MarkNetworkFailed();
}

/// <summary>
/// The I/O around the move flows (friends.md F, D "come along"), one per <see cref="OnlineService"/> and driven by its loop
/// (every 500 ms, also while no game runs): reads the game's answers (party_requests.json), hands questions to the game one
/// command at a time, opens the mailbox messages of the service's sessions (kind 10 at the host, kind 4 at guests and members,
/// <see cref="PartyMessages"/>), runs the flows' effects and feeds their results back. A host's mailbox session is kept alive
/// past its game while a move runs (the waiting guests and members are reached through it); a follower whose game closed
/// fetches the mailbox for its tag itself. Never logs codes, keys or names.
/// </summary>
public sealed class PartyMoves : IAsyncDisposable
{
    public const string CodeFileName = "party_move_code.txt";
    public static TimeSpan FetchEvery { get; set; } = TimeSpan.FromSeconds(3);
    /// <summary>The fetch while the follower's game plays alone (its request may wait long; the host posts every 30 s and a blob
    /// lives 120 s).</summary>
    public static TimeSpan FetchEveryAlone { get; set; } = TimeSpan.FromSeconds(10);
    public static TimeSpan CloseWait { get; set; } = TimeSpan.FromSeconds(20);

    private enum Owner { Host, Follow, Come }

    /// <summary>What a follower needs once its game (and the guest session) is gone.</summary>
    private sealed record FollowContext(MailboxKeys Box, byte[] JoinPriv, byte[] JoinPub, byte[] HostSignPub, byte[] HostKeyId, byte[] SessPub,
        byte[] Slot, string JoinCode, string Password, string CodeFile)
    {
        public byte[] Tag { get; } = OnlineCrypto.Tag(JoinPub);
    }

    private readonly OnlineService _service;
    private readonly IMoveActions _actions;
    private readonly ConcurrentQueue<Func<long, (object? Flow, Owner Owner, List<MoveEffect>? Effects)>> _events = new();
    private readonly ReplayGuard _guard = new();
    private readonly Queue<byte[]> _commands = new();
    private readonly Dictionary<string, Owner> _asks = new(StringComparer.Ordinal);
    private readonly HashSet<string> _seenRefs = new(StringComparer.Ordinal);
    private readonly byte[] _slotSalt = RandomNumberGenerator.GetBytes(16);
    private readonly CancellationTokenSource _stop = new();
    private readonly ConcurrentDictionary<PartyRefusal, int> _refused = new();
    private GameBridge? _bridge;
    private string? _bridgeDir;
    private bool _wasRunning;
    private string _userDir = "";

    private MailboxHost? _hostBox;
    private HostMoveFlow? _hostFlow;
    private MailboxGuest? _guestBox;
    private PartyRun? _guestRun;
    private FollowFlow? _follow;
    private FollowContext? _ctx;
    private DateTime _fetchAt;
    private ComeAlongFlow? _come;

    // F2 rows 7 / 8 for the run being watched
    private PartyRun? _watchRun;
    private long? _joiningSince;
    private bool _helloSeen, _wasIn, _notHostingTold, _refusalTold, _peerReported;

    public PartyMoves(OnlineService service, IMoveActions actions)
    {
        _service = service;
        _actions = actions;
    }

    public HostMoveFlow? HostFlow => _hostFlow;
    public FollowFlow? Follow => _follow;
    public ComeAlongFlow? ComeAlong => _come;
    public IReadOnlyDictionary<PartyRefusal, int> Refused => _refused;
    internal IMoveActions Actions => _actions;
    private OnlineClient Client => _service.Client!;

    /// <summary>The service is about to stop this hosting session: true when a move needs it, which then lives on here (and
    /// is disposed here when the move ends). Otherwise the session's flow ends with it.</summary>
    internal bool KeepAlive(MailboxHost host)
    {
        if (!ReferenceEquals(host, _hostBox)) return false;
        if (_hostFlow is { Moving: true }) return true;
        // the question went with the game: the guests waiting on it hear Keep playing now, not after their 5 minutes
        if (_hostFlow is { Phase: HostPhase.Asked } asked)
            Apply(Owner.Host, asked.Answer(asked.AskId, "closed", Array.Empty<(byte[], byte[])>(), Client.NowMs));
        _hostBox = null;
        _hostFlow = null;
        return false;
    }

    // ---------------------------------------------------------------- the loop

    internal async Task TickAsync(GameView? view, PartyRun? run)
    {
        if (_service.Client == null) return;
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
            if (_follow is { Phase: FollowPhase.Asked } asked) Apply(Owner.Follow, asked.Answer("closed", now));
            // the player closed a game whose request still waits: it ends quietly (a close of ours is in phase Closing)
            else if (_follow != null) Apply(Owner.Follow, _follow.GameGone(now));
            if (_come is { Phase: ComePhase.Asked } come) Apply(Owner.Come, come.Answer("closed", now));
        }
        _wasRunning = running;
        Sync(run);
        while (_events.TryDequeue(out var e))
        {
            var (flow, owner, effects) = e(Client.NowMs);
            if (effects != null && Current(owner) == flow) Apply(owner, effects);
        }
        var status = running ? SeamlessSession.Read(_userDir) : null;
        if (running && _bridge != null)
            foreach (var request in _bridge.ReadNewRequests()) GameAnswer(request, run, now);
        if (_hostFlow is { Phase: HostPhase.Starting } host && running && PartyStates.Hosting(status?.role, status?.state) && TunnelCode(_userDir) is { } code)
            Apply(Owner.Host, host.Hosting(code, now));
        Watch(run, status, now);
        if (_hostFlow != null) Apply(Owner.Host, _hostFlow.Tick(now));
        if (_follow != null)
        {
            Apply(Owner.Follow, _follow.Tick(now));
            if (_follow.Phase != FollowPhase.Asked && !_follow.Done &&
                DateTime.UtcNow - _fetchAt >= (_follow.Phase == FollowPhase.Alone ? FetchEveryAlone : FetchEvery))
            {
                _fetchAt = DateTime.UtcNow;
                await FetchAsync().ConfigureAwait(false);
            }
        }
        if (_hostFlow is { Ended: true }) await EndHostAsync().ConfigureAwait(false);
        if (running) Pump();
    }

    private object? Current(Owner owner) => owner switch { Owner.Host => _hostFlow, Owner.Follow => _follow, _ => _come };

    /// <summary>Follows the service's sessions: a new hosting session gets a flow; a guest session's messages are read.</summary>
    private void Sync(PartyRun? run)
    {
        if (_service.Host is { } host && !ReferenceEquals(host, _hostBox) && _hostFlow is not { Moving: true })
        {
            _hostBox = host;
            _hostFlow = new HostMoveFlow(_actions.OwnName, _actions.VpnInstalled);
            host.PartyRequest += m => _events.Enqueue(now => (_hostFlow, Owner.Host, HostRequest(host, m, now)));
        }
        if (_service.Guest is { } guest && !ReferenceEquals(guest, _guestBox))
        {
            _guestBox = guest;
            _guestRun = run;
            guest.PartyBlob += blob => _events.Enqueue(now => GuestBlob(guest, blob, now));
        }
        else if (_service.Guest == null) _guestBox = null;
    }

    private List<MoveEffect>? HostRequest(MailboxHost host, ToHostMessage m, long now)
    {
        if (!ReferenceEquals(host, _hostBox) || _hostFlow == null) return null;
        return m.Type == ToHostType.Join ? _hostFlow.Request(m, now) : _hostFlow.MemberAnswer(m, now);
    }

    /// <summary>A blob for a member's tag that is not relay candidates: a host-signed party message, verified against the hello
    /// the session trusted.</summary>
    private (object?, Owner, List<MoveEffect>?) GuestBlob(MailboxGuest guest, byte[] blob, long now)
    {
        if (guest.Hello is not { } hello) return (null, Owner.Follow, null);
        var (priv, pub) = guest.JoinKeyCopy();
        var m = PartyMessages.OpenParty(guest.Box, priv, hello.SignPub, blob, _guard, now, out var why);
        if (m == null)
        {
            if (why != PartyRefusal.NotSealedToUs) _refused.AddOrUpdate(why, 1, (_, n) => n + 1);
            CryptographicOperations.ZeroMemory(priv);
            return (null, Owner.Follow, null);
        }
        var run = _guestRun;
        switch (m.Type)
        {
            case PartyMessageType.Move:
                if (_follow is { Done: false } || !_seenRefs.Add(m.RefKey)) break;
                _ctx = new FollowContext(guest.Box, priv, pub, hello.SignPub, hello.KeyId, hello.SessPub, RandomNumberGenerator.GetBytes(16),
                    run?.Code ?? "", run?.Password ?? "", Path.Combine(_userDir, CodeFileName));
                ClearCodeFile(_ctx.CodeFile);
                _follow = FollowFlow.Member(m.Ref, m.Host, AskIds.New(), _actions.VpnInstalled, now, out var fx);
                return (_follow, Owner.Follow, fx);
            case PartyMessageType.Code or PartyMessageType.Stay when _follow != null:
                CryptographicOperations.ZeroMemory(priv);
                return (_follow, Owner.Follow, _follow.FromHost(m, now));
            case PartyMessageType.ComeAlong:
                CryptographicOperations.ZeroMemory(priv);
                if (_come is { Phase: not ComePhase.Done } || !_seenRefs.Add(m.RefKey)) return (null, Owner.Come, null);
                _come = ComeAlongFlow.Start(m, AskIds.New(), _actions.VpnInstalled, out var come);
                return (_come, Owner.Come, come);
            case PartyMessageType.NoRoom:
                CryptographicOperations.ZeroMemory(priv);
                if (!_seenRefs.Add(m.RefKey)) return (null, Owner.Come, null);
                return (_come, Owner.Come, new List<MoveEffect> { new Notice(MoveNotice.NoRoom, m.Host, m.Target) });
        }
        if (_ctx == null || !ReferenceEquals(_ctx.JoinPriv, priv)) CryptographicOperations.ZeroMemory(priv);
        return (null, Owner.Follow, null);
    }

    /// <summary>The game's answers: the title's "unreachable" for this join, a restarted game's code wait that ended without a
    /// code ("code_wait": it plays alone), the game's own connection questions and signals (F2 rows 9 / 10 / 11,
    /// <see cref="GameSignals"/>), and the questions / notices this class asked.</summary>
    private void GameAnswer(GameRequest r, PartyRun? run, long now)
    {
        switch (GameSignals.Action(r, run is { Mode: "join" }, _follow is { Done: false }, _peerReported))
        {
            case SignalAction.GuestMove:
                StartGuestMove(run!, now);
                return;
            case SignalAction.ReportToHost:
                _peerReported = true;
                ReportToHost(now);
                return;
        }
        if (r.Type != "answer") return;
        if (r.Kind == "unreachable")
        {
            if (run is { Mode: "join" } && r.Id == run.JoinId && r.Answer == "yes") StartGuestMove(run, now);
            return;
        }
        if (r.Kind == "code_wait")
        {
            if (_follow is { } waiting && r.Id == waiting.WaitId) Apply(Owner.Follow, waiting.GameAlone(now));
            return;
        }
        if (!_asks.Remove(r.Id, out var owner)) return;
        switch (owner)
        {
            case Owner.Host when _hostFlow != null:
                var members = _hostBox?.Members() ?? new List<(byte[], byte[])>();
                Apply(Owner.Host, _hostFlow.Answer(r.Id, r.Answer, members, now));
                if (_hostFlow.Moving && _hostBox != null) _hostBox.HandOverPaused = true;
                break;
            case Owner.Follow when _follow != null:
                Apply(Owner.Follow, _follow.Answer(r.Answer, now));
                break;
            case Owner.Come when _come != null:
                Apply(Owner.Come, _come.Answer(r.Answer, now));
                break;
        }
    }

    /// <summary>The guest's title said yes: the move is asked for only while the host's hello is live (F2 row 7 otherwise).</summary>
    private void StartGuestMove(PartyRun run, long now)
    {
        if (_follow is { Done: false }) return;
        var guest = _guestBox;
        if (guest?.Hello is not { } hello || !JoinFailure.CanMove(hello.T, now))
        {
            if (!_notHostingTold) Apply(Owner.Follow, new() { new Notice(MoveNotice.HostNotHosting, run.HostName) });
            _notHostingTold = true;
            return;
        }
        var (priv, pub) = P256.Current.NewKeyPair();
        _ctx = new FollowContext(guest.Box, priv, pub, hello.SignPub, hello.KeyId, hello.SessPub, RandomNumberGenerator.GetBytes(16),
            run.Code, run.Password, Path.Combine(_userDir, CodeFileName));
        ClearCodeFile(_ctx.CodeFile);
        _follow = FollowFlow.Guest(RandomNumberGenerator.GetBytes(16), run.HostName, _actions.VpnInstalled, now, out var effects);
        Apply(Owner.Follow, effects);
    }

    /// <summary>F2 row 10: a member of the party asks its host to move the party to the VPN (a kind-10 join request under this
    /// member's own join key, so the host's "move" for it reaches this session; the host then asks every member). Only while the
    /// host's hello is live.</summary>
    private void ReportToHost(long now)
    {
        if (_guestBox is not { } guest || guest.Hello is not { } hello || !JoinFailure.CanMove(hello.T, now)) return;
        var (priv, pub) = guest.JoinKeyCopy();
        CryptographicOperations.ZeroMemory(priv);
        _ = PostAsync(guest.Box, hello.SessPub, pub, ToHostType.Join, RandomNumberGenerator.GetBytes(16), RandomNumberGenerator.GetBytes(16));
    }

    /// <summary>F2 rows 7 and 8 while a join with a mailbox runs (the VPN question is the game's, row 6).</summary>
    private void Watch(PartyRun? run, SeamlessSession.Status? status, long now)
    {
        if (!ReferenceEquals(run, _watchRun))
        {
            _watchRun = run;
            _joiningSince = null;
            _helloSeen = _wasIn = _notHostingTold = _refusalTold = _peerReported = false;
        }
        if (run is not { Mode: "join" } || status == null || _guestBox is not { } guest) return;
        if (guest.Hello != null) _helloSeen = true;
        if (PartyStates.InParty(status.role, status.state)) _wasIn = true;
        if (PartyStates.Joining(status.role, status.state)) _joiningSince ??= now;
        if (!_notHostingTold && guest.State is not (GuestJoinState.HostChanged or GuestJoinState.WrongHost) && !_wasIn &&
            JoinFailure.NotHosting(_joiningSince, _helloSeen, now))
        {
            _notHostingTold = true;
            Apply(Owner.Follow, new() { new Notice(MoveNotice.HostNotHosting, run.HostName) });
        }
        if (!_refusalTold && JoinFailure.Refusal(status.role, status.state, status.detail, _wasIn) is { } reason)
        {
            _refusalTold = true;
            Apply(Owner.Follow, new() { new Notice(MoveNotice.Refused, run.HostName, reason) });
        }
    }

    // ---------------------------------------------------------------- effects

    private void Apply(Owner owner, List<MoveEffect>? effects)
    {
        if (effects == null) return;
        foreach (var effect in effects) Do(owner, effect);
    }

    private void Do(Owner owner, MoveEffect effect)
    {
        var flow = Current(owner);
        switch (effect)
        {
            case AskInGame a:
                _asks[a.Id] = owner;
                _commands.Enqueue(PartyCommandWriter.SerializeAsk(a.Id, a.Kind, a.Who, a.Target, a.Count, a.Install));
                break;
            case CancelInGame c:
                _asks.Remove(c.Id);
                _commands.Enqueue(PartyCommandWriter.SerializeCancelAsk(c.Id));
                break;
            case CloseGame:
                var dir = _userDir;
                Background(flow, owner, async () =>
                {
                    await _actions.CloseGameAsync(dir).ConfigureAwait(false);
                    return now => flow switch
                    {
                        HostMoveFlow h => h.GameClosed(now),
                        FollowFlow f => f.GameClosed(now),
                        ComeAlongFlow c => c.GameClosed(now),
                        _ => null,
                    };
                });
                break;
            case ConnectVpn:
                Background(flow, owner, async () =>
                {
                    var outcome = await _actions.ConnectVpnAsync().ConfigureAwait(false);
                    return now => flow switch
                    {
                        HostMoveFlow h => h.VpnDone(outcome.Ok, outcome.Why, now),
                        FollowFlow f => f.VpnDone(outcome.Ok, outcome.Why, now),
                        _ => null,
                    };
                });
                break;
            case StartGuestGame when _ctx is { } ctx && flow is FollowFlow follow:
                var env = MoveEnv.Restart(ctx.CodeFile, follow.WaitId, follow.CodeWaitS);
                Background(flow, owner, async () =>
                {
                    var ok = await _actions.StartGuestAsync(ctx.JoinCode, ctx.Password, env).ConfigureAwait(false);
                    return now => follow.GameStarted(ok, now);
                });
                break;
            case StartHostGame when flow is HostMoveFlow host:
                Background(flow, owner, async () =>
                {
                    var ok = await _actions.StartHostAsync().ConfigureAwait(false);
                    return now => ok ? null : host.HostStartFailed(now);
                });
                break;
            case WriteCodeFile w when _ctx is { } ctx:
                WriteCode(ctx.CodeFile, MoveEnv.CodeFileText(w.Code));
                break;
            case PlayAlone when _ctx is { } ctx:
                WriteCode(ctx.CodeFile, MoveEnv.AloneFileText);
                break;
            case PostToHost p when _ctx is { } ctx:
                _ = PostToHostAsync(ctx, p);
                break;
            case SendParty s when _hostBox is { } box:
                _ = SendAsync(box, s);
                break;
            case NoteFailedJoin n:
                var keyId = _ctx?.HostKeyId;
                _ = Task.Run(() =>
                {
                    if (!n.Guest) _actions.MarkNetworkFailed();
                    else if (keyId != null) _actions.NoteFailedHost(keyId);
                });
                break;
            case Notice notice:
                _actions.Notice(notice, MoveTexts.Text(notice), notice.Kind == MoveNotice.VpnFailed);
                break;
            case JoinParty j:
                _ = Task.Run(() => _actions.JoinPartyAsync(j.HostName, j.Party, j.HostKey));
                break;
        }
    }

    /// <summary>Runs a slow step (game, VPN) off the loop; its result is applied on the next tick if its flow is still current.</summary>
    private void Background(object? flow, Owner owner, Func<Task<Func<long, List<MoveEffect>?>>> work)
    {
        _ = Task.Run(async () =>
        {
            Func<long, List<MoveEffect>?> next;
            try { next = await work().ConfigureAwait(false); }
            catch (Exception e) when (e is IOException or InvalidOperationException or UnauthorizedAccessException or TaskCanceledException)
            {
                next = now => flow switch
                {
                    HostMoveFlow h when h.Phase == HostPhase.Vpn => h.VpnDone(false, "", now),
                    HostMoveFlow h => h.HostStartFailed(now),
                    FollowFlow f when f.Phase == FollowPhase.Vpn => f.VpnDone(false, "", now),
                    FollowFlow f => f.GameStarted(false, now),
                    _ => null,
                };
            }
            _events.Enqueue(now => (flow, owner, next(now)));
        });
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

    private Task PostToHostAsync(FollowContext ctx, PostToHost p) =>
        PostAsync(ctx.Box, ctx.SessPub, ctx.JoinPub, p.Type, p.Ref, p.Type == ToHostType.Join ? ctx.Slot : Slot(ctx.Slot, PartyMessages.TypeName(p.Type)));

    private async Task PostAsync(MailboxKeys box, byte[] sessPub, byte[] joinPub, ToHostType type, byte[] reference, byte[] slot)
    {
        try
        {
            for (var attempt = 0; attempt < 3 && !_stop.IsCancellationRequested; attempt++)
            {
                var blob = PartyMessages.ToHostBlob(box, sessPub, type, reference, _actions.OwnName, joinPub, Client.NowMs);
                var answer = await Client.PostAsync("/v1/mbox/put", new JsonObject
                {
                    ["mbox"] = B64u.Encode(box.Id), ["to"] = "host", ["blob"] = B64u.Encode(blob), ["slot"] = B64u.Encode(slot),
                }, _stop.Token).ConfigureAwait(false);
                if (answer.Ok) return;
                await Task.Delay(3000, _stop.Token).ConfigureAwait(false);
            }
        }
        catch (OperationCanceledException) { }
    }

    /// <summary>A follower whose guest session is gone reads its tag's blobs itself (the host posts them again every 30 s).</summary>
    private async Task FetchAsync()
    {
        if (_ctx is not { } ctx || _follow is not { } follow) return;
        var answer = await Client.PostAsync("/v1/mbox/fetch",
            new JsonObject { ["mbox"] = B64u.Encode(ctx.Box.Id), ["tag"] = B64u.Encode(ctx.Tag) }, _stop.Token).ConfigureAwait(false);
        if (!answer.Ok) return;
        ServerFrames.FetchHello(answer.Body!, out var blobs, out var ok);
        if (!ok || blobs == null) return;
        foreach (var b in blobs)
        {
            var m = PartyMessages.OpenParty(ctx.Box, ctx.JoinPriv, ctx.HostSignPub, b.Blob, _guard, Client.NowMs, out var why);
            if (m == null)
            {
                if (why is not (PartyRefusal.Replay or PartyRefusal.NotSealedToUs)) _refused.AddOrUpdate(why, 1, (_, n) => n + 1);
                continue;
            }
            Apply(Owner.Follow, follow.FromHost(m, Client.NowMs));
        }
    }

    /// <summary>The game's VPN party code while it hosts on the tunnel: party_code.txt's Internet line, checked as a VPN code.</summary>
    public static string? TunnelCode(string userDir)
    {
        var (internet, _) = PartyCodes.ReadFile(userDir);
        return FriendStatus.AcceptJoinCode(internet, PartyRoute.Vpn);
    }

    private static void WriteCode(string file, string text)
    {
        try
        {
            File.WriteAllText(file + ".tmp", text);
            File.Move(file + ".tmp", file, true);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }

    private static void ClearCodeFile(string file)
    {
        try { File.Delete(file); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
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

    private async Task EndHostAsync()
    {
        var box = _hostBox;
        _hostFlow = null;
        _hostBox = null;
        if (box != null && !ReferenceEquals(box, _service.Host)) await box.DisposeAsync().ConfigureAwait(false);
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
        foreach (var notice in effects.OfType<Notice>()) _actions.Notice(notice, MoveTexts.Text(notice), false);
        // the members whose come-along the mailbox took within the wait (a refused put, e.g. 429, is not "asked")
        return comeAlong.Count(s => sends[s].IsCompletedSuccessfully && sends[s].Result);
    }

    public async ValueTask DisposeAsync()
    {
        _stop.Cancel();
        if (_hostBox != null && _hostFlow is { Moving: true } && !ReferenceEquals(_hostBox, _service.Host)) await _hostBox.DisposeAsync().ConfigureAwait(false);
        if (_ctx != null) CryptographicOperations.ZeroMemory(_ctx.JoinPriv);
    }
}
