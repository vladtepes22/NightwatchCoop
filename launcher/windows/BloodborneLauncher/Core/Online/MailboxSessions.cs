using System.Collections.Concurrent;
using System.IO;
using System.Text.Json.Nodes;

namespace BloodborneLauncher.Core.Online;

/// <summary>The host's mailbox as its launcher sees it.</summary>
public enum HostHelloState { Starting, Live, Polling, SlotTaken, Stopped }

/// <summary>Piece A + B, host side (friends.md A, B; PROTOCOL.md 1.8, 1.9, 3.3): while this launcher's game hosts on an
/// Internet route it holds its party's mailbox. A fresh session ECDH key per hosting session; the signed hello is posted
/// over the mailbox socket (again every 60 s, so guests always find one younger than their 300 s window, and after
/// "resync"); guest codes sealed to the session key are pushed to it, opened, checked (strict decoder, endpoint rules,
/// replay guard), deduplicated and capped (<see cref="GuestCodeIntake"/>) and handed to the game, one command per
/// batch through its command queue (<see cref="GameCommandQueue"/>). A guest that is not a member yet is
/// answered with relay candidates (<see cref="RelayPlanner"/>); who is a member is the host's game's word
/// (<see cref="UpdateGame"/>, review S1). When the socket breaks the hello goes by HTTP at once, so it never lapses while
/// the socket reconnects (review S3); without a socket for 20 s (16 places taken, network) the hello goes by HTTP every
/// 60 s and the blobs are taken every 5 s until the socket is back. "slot_taken" stops everything and raises
/// <see cref="HostHelloState.SlotTaken"/>. A pass, a message or an event handler that throws is noted
/// (<see cref="OnlineFaults"/>) and the loop goes on (review T4).</summary>
public sealed class MailboxHost : IAsyncDisposable
{
    public static TimeSpan HelloEvery { get; set; } = TimeSpan.FromSeconds(60);
    public static TimeSpan TakeEvery { get; set; } = TimeSpan.FromSeconds(5);
    public static TimeSpan SocketGrace { get; set; } = TimeSpan.FromSeconds(20);
    /// <summary>A failed HTTP hello is tried again after this long (not on every pass).</summary>
    public static TimeSpan HelloRetry { get; set; } = TimeSpan.FromSeconds(5);

    private readonly OnlineClient _client;
    private readonly MailboxKeys _box;
    private readonly string _userDir;
    private readonly Func<GuestEndpoint, bool> _accept;
    private readonly byte[] _sessPriv, _sessPub;
    private readonly GuestCodeIntake _intake;
    private readonly RelayPlanner _planner = new();
    private readonly ReplayGuard _guard = new();
    private readonly Dictionary<string, byte[]> _relaySlots = new(StringComparer.Ordinal);
    /// <summary>The NAT word each guest code came with (its mailbox message), for the game's verdict of a failed punch.</summary>
    private readonly System.Collections.Concurrent.ConcurrentDictionary<string, string> _natOf = new(StringComparer.Ordinal);
    private readonly object _membersLock = new();
    private readonly Dictionary<string, long> _codeSeen = new(StringComparer.Ordinal);  // tag -> last guest code (under _membersLock)
    private readonly ConcurrentQueue<byte[]> _incoming = new();
    private readonly ConcurrentDictionary<BlobRefusal, int> _refused = new();
    private readonly CancellationTokenSource _stop = new();
    private OnlineSocket? _socket;
    private Task? _loop;
    private volatile bool _helloNow = true;
    private volatile bool _dropped;  // the socket just broke: the hello goes by HTTP at once (review S3)
    private volatile HostHelloState _state = HostHelloState.Starting;
    private int _handed;

    public HostHelloState State => _state;
    public event Action<HostHelloState>? StateChanged;
    /// <summary>A batch of guest codes was written for the game (the count).</summary>
    public event Action<int>? CodesHanded;
    public int Handed => Volatile.Read(ref _handed);
    /// <summary>A guest's join request or a member's answer to a move (kind 10, piece F), raised on the session's loop.</summary>
    public event Action<Move.ToHostMessage>? PartyRequest;
    /// <summary>During a party move the game is gone or about to be: guest codes are no longer handed to it.</summary>
    public bool HandOverPaused { get; set; }
    public int RelayAnswers { get; private set; }
    public IReadOnlyDictionary<BlobRefusal, int> Refused => _refused;
    internal byte[] MailboxId => _box.Id;
    internal MailboxKeys Box => _box;

    /// <summary>The party's members now (tag and per-join key J, from their guest codes), for host-signed messages: only
    /// senders the host's game has in its party (<see cref="MemberRules"/>, review S1).</summary>
    internal List<(byte[] Tag, byte[] JoinPub)> Members()
    {
        lock (_membersLock) return _planner.MemberKeys(_client.NowMs);
    }

    /// <summary>The host's game status (OnlineService, every ~0.5 s while it hosts): the members it has connected decide which
    /// senders are members. Without a fresh hosting status (the game closed for a party move, a restart) the last party is
    /// kept, so a move still reaches the members it had.</summary>
    public void UpdateGame(SeamlessSession.Status? status)
    {
        if (!PartyStates.Hosting(status?.role, status?.state)) return;
        var keys = MemberRules.GameKeys(status);
        lock (_membersLock) _planner.SetGame(keys);
    }

    /// <summary>A sender the host's game knows lately (friends-review S2): a member by the game's word (S1, <see cref="IsMember"/>),
    /// or one whose guest code this mailbox handed to the game within <paramref name="windowMs"/> (a guest still joining).
    /// Move requests are taken only from these.</summary>
    internal bool SeenRecently(byte[] tag, long nowMs, long windowMs)
    {
        lock (_membersLock)
            return _planner.IsMember(tag, nowMs) ||
                   _codeSeen.TryGetValue(B64u.Encode(tag), out var at) && nowMs - at <= windowMs && at - nowMs <= 120_000;
    }

    /// <summary>The sender is a member by the game's word (its guest code at an address the game has connected; S1).</summary>
    internal bool IsMember(byte[] tag, long nowMs)
    {
        lock (_membersLock) return _planner.IsMember(tag, nowMs);
    }

    /// <summary>Puts a blob for one tag (a host-signed party message) in the mailbox, replacing <paramref name="slot"/>'s last one.</summary>
    internal async Task<bool> PutAsync(byte[] tag, byte[] blob, byte[] slot, CancellationToken token) =>
        (await _client.PostAsync("/v1/mbox/put", new JsonObject
        {
            ["mbox"] = B64u.Encode(_box.Id), ["to"] = B64u.Encode(tag), ["blob"] = B64u.Encode(blob), ["slot"] = B64u.Encode(slot),
        }, token).ConfigureAwait(false)).Ok;

    public MailboxHost(OnlineClient client, MailboxKeys box, int maxPlayers, string userDir, Func<GuestEndpoint, bool> accept)
    {
        _client = client;
        _box = box;
        _userDir = userDir;
        _accept = accept;
        (_sessPriv, _sessPub) = P256.Current.NewKeyPair();
        _intake = new GuestCodeIntake(maxPlayers);
    }

    public void Start()
    {
        if (_loop != null) return;
        _socket = new OnlineSocket(_client, "mailbox", "/v1/ws/mbox",
            () => new JsonObject { ["sign_pub"] = B64u.Encode(_client.Identity.SignPub) }, ("NW-Mbox", B64u.Encode(_box.Id)));
        _socket.Ready += _ => _helloNow = true;
        // review S3: the hello must not lapse while the socket reconnects (another identity's hello would take the slot):
        // when it breaks, the hello goes by HTTP at once (120 s more), and again on "ready" over the new socket
        _socket.Disconnected += _ => _dropped = true;
        _socket.Frame += OnFrame;
        _socket.Start();
        _loop = Task.Run(LoopAsync);
    }

    public async ValueTask DisposeAsync()
    {
        _stop.Cancel();
        try
        {
            if (_loop != null) await _loop.ConfigureAwait(false);
        }
        catch (OperationCanceledException) { }
        catch (Exception e) { OnlineFaults.Note("mailbox host end", e); }
        finally
        {
            // the socket closes whatever the loop did (review T4: teardown always finishes)
            var socket = _socket;
            _socket = null;
            if (socket != null)
            {
                try { await socket.DisposeAsync().ConfigureAwait(false); }
                catch (Exception e) { OnlineFaults.Note("mailbox host socket end", e); }
            }
            System.Security.Cryptography.CryptographicOperations.ZeroMemory(_sessPriv);
            SetState(HostHelloState.Stopped);
        }
    }

    private void SetState(HostHelloState state)
    {
        if (_state == state || _state == HostHelloState.Stopped) return;
        if (_state == HostHelloState.SlotTaken && state != HostHelloState.Stopped) return;
        _state = state;
        OnlineFaults.Raise("mailbox host state", StateChanged, state);
    }

    private void OnFrame(ServerFrame frame)
    {
        switch (frame.Type)
        {
            case "blob" when frame.Str("to") == "host" && frame.Bytes("blob") is { } blob:
                if (_incoming.Count < 256) _incoming.Enqueue(blob);
                break;
            case "hello_ok":
                SetState(HostHelloState.Live);
                break;
            case "resync":
                _helloNow = true;
                break;
            case "error" when frame.Str("code") == "slot_taken":
                SetState(HostHelloState.SlotTaken);
                break;
        }
    }

    private async Task LoopAsync()
    {
        var started = DateTime.UtcNow;
        DateTime lastSocket = started, helloAt = DateTime.MinValue, takeAt = DateTime.MinValue;
        var faults = 0;
        while (!_stop.IsCancellationRequested)
        {
            try { await Task.Delay(250, _stop.Token).ConfigureAwait(false); }
            catch (OperationCanceledException) { break; }
            var now = DateTime.UtcNow;
            try
            {
                if (_state == HostHelloState.SlotTaken)
                {
                    if (_socket is { } taken) { _socket = null; await taken.DisposeAsync().ConfigureAwait(false); }
                    continue;
                }
                if (_socket is { IsReady: true } socket)
                {
                    lastSocket = now;
                    if (_helloNow || now - helloAt >= HelloEvery)
                    {
                        _helloNow = false;
                        helloAt = now;
                        var blob = MailboxCrypto.HelloBlob(_box, _client.Identity, _sessPub, _client.NowMs);
                        if (!await socket.SendAsync(new JsonObject { ["type"] = "hello", ["blob"] = B64u.Encode(blob) }).ConfigureAwait(false))
                            _helloNow = true;
                    }
                }
                else if (_dropped || now - lastSocket >= SocketGrace)
                {
                    // no socket: the hello over HTTP (at once after a drop), the blobs by take once the grace is over
                    var grace = now - lastSocket >= SocketGrace;
                    if (_dropped || (_helloNow && now - helloAt >= HelloRetry) || now - helloAt >= HelloEvery)
                    {
                        _dropped = false;
                        helloAt = now;
                        var blob = MailboxCrypto.HelloBlob(_box, _client.Identity, _sessPub, _client.NowMs);
                        var answer = await _client.OwnerAsync("/v1/mbox/hello", _box.Id, blob, _stop.Token).ConfigureAwait(false);
                        _helloNow = !answer.Ok;
                        if (answer.Status == 409 && answer.Error == "slot_taken") { SetState(HostHelloState.SlotTaken); continue; }
                        if (answer.Ok && grace) SetState(HostHelloState.Polling);
                    }
                    if (grace && now - takeAt >= TakeEvery && !_helloNow)
                    {
                        takeAt = now;
                        var answer = await _client.OwnerAsync("/v1/mbox/take", _box.Id, null, _stop.Token).ConfigureAwait(false);
                        if (answer.Ok && answer.Body!.Raw("blobs") is { } list && ServerFrames.BlobList(list) is { } blobs)
                            foreach (var b in blobs) _incoming.Enqueue(b.Blob);
                    }
                }
                while (_incoming.TryDequeue(out var blob))
                {
                    // one message that throws is dropped on its own; the rest of the queue still runs (review T4)
                    try { await HandleAsync(blob).ConfigureAwait(false); }
                    catch (OperationCanceledException) when (_stop.IsCancellationRequested) { throw; }
                    catch (Exception e) { OnlineFaults.Note("mailbox host message", e); }
                }
                HandOver();
                faults = 0;
            }
            catch (OperationCanceledException) when (_stop.IsCancellationRequested) { break; }
            catch (Exception e)
            {
                // a pass that throws is logged and retried after a pause; the mailbox stays up while the UI says Live
                OnlineFaults.Note("mailbox host", e);
                try { await Task.Delay(OnlineFaults.Backoff(++faults), _stop.Token).ConfigureAwait(false); }
                catch (OperationCanceledException) { break; }
            }
        }
    }

    private async Task HandleAsync(byte[] blob)
    {
        var nowMs = _client.NowMs;
        var message = MailboxCrypto.OpenGuestCode(_box, _sessPriv, blob, _guard, nowMs, _accept, out var why);
        if (message == null)
        {
            if (why == BlobRefusal.NotSealedToUs && Move.PartyMessages.OpenToHost(_box, _sessPriv, blob, _guard, nowMs) is { } request)
            {
                OnlineFaults.Raise("mailbox host request", PartyRequest, request);
                return;
            }
            _refused.AddOrUpdate(why, 1, (_, n) => n + 1);
            return;
        }
        List<GuestEndpoint>? codes;
        lock (_membersLock)
        {
            _planner.Note(message.Tag, message.Code, message.Code6, message.JoinPub, nowMs);
            var tagKey = B64u.Encode(message.Tag);
            if (_codeSeen.Count >= 64 && !_codeSeen.ContainsKey(tagKey)) _codeSeen.Remove(_codeSeen.MinBy(e => e.Value).Key);
            _codeSeen[tagKey] = nowMs;
            // a member (by the game's word, not the message's "member" flag) is only a relay candidate
            if (_planner.IsMember(message.Tag, nowMs)) return;
            codes = _planner.AnswerFor(message.Tag, nowMs);
        }
        foreach (var code in message.All)
        {
            if (message.Nat.Length > 0)
            {
                if (_natOf.Count >= 64 && !_natOf.ContainsKey(code.Code)) _natOf.Clear();  // a bound, not a cache
                _natOf[code.Code] = message.Nat;
            }
            _intake.Offer(code, nowMs);
        }
        if (codes == null) return;
        var key = B64u.Encode(message.Tag);
        if (!_relaySlots.TryGetValue(key, out var slot))
        {
            if (_relaySlots.Count >= 64) _relaySlots.Remove(_relaySlots.Keys.First());
            _relaySlots[key] = slot = System.Security.Cryptography.RandomNumberGenerator.GetBytes(16);
        }
        var answer = await _client.PostAsync("/v1/mbox/put", new JsonObject
        {
            ["mbox"] = B64u.Encode(_box.Id),
            ["to"] = key,
            ["blob"] = B64u.Encode(MailboxCrypto.RelayBlob(_box, message.JoinPub, codes, nowMs)),
            ["slot"] = B64u.Encode(slot),
        }, _stop.Token).ConfigureAwait(false);
        if (answer.Ok)
        {
            lock (_membersLock) _planner.Answered(message.Tag, codes, nowMs);
            RelayAnswers++;
        }
    }

    /// <summary>One command per batch, into the game's command queue (acknowledged by the game, sent again until then).</summary>
    private void HandOver()
    {
        if (HandOverPaused || _intake.Waiting == 0) return;
        var batch = _intake.TakeBatch();
        try { PartyCommandWriter.AddGuestCodes(_userDir, batch, c => _natOf.TryGetValue(c.Code, out var nat) ? nat : null); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            _intake.Return(batch);
            return;
        }
        Interlocked.Add(ref _handed, batch.Count);
        OnlineFaults.Raise("mailbox host handed", CodesHanded, batch.Count);
    }
}

/// <summary>How the guest's side of the mailbox stands.</summary>
public enum GuestJoinState { WaitingForHost, Sent, InParty, HostChanged, WrongHost, Stopped }

/// <summary>Piece A + B, guest side: from the moment the game joins with an Internet party code. Fetches the mailbox every
/// 2 s while the game is joining (every 15 s after 10 minutes without getting in) (the hello, and relay candidates for this join's tag); checks the hello (a friend's or lobby
/// row's expected key, else the pin of this code: the first hello is trusted, a later other identity is reported and nothing
/// is sent until <see cref="TrustHost"/>); seals the game's guest code with a per-join key J to the hello's session key and
/// posts it with one stable slot, again every 20 s and whenever the game's code changes. Relay candidates go to the game
/// (add_relay_code). Once the link is up the fetching stops; the member then holds a mailbox socket for its tag (relay
/// answers, later the host's party messages) and posts its code as a member on a change or every 5 minutes.</summary>
public sealed class MailboxGuest : IAsyncDisposable
{
    public static TimeSpan FetchEvery { get; set; } = TimeSpan.FromSeconds(2);
    /// <summary>After this long without getting in, the fetch slows to <see cref="SlowFetchEvery"/> (a host that is gone
    /// must not cost 30 requests a minute for hours).</summary>
    public static TimeSpan SlowAfter { get; set; } = TimeSpan.FromMinutes(10);
    public static TimeSpan SlowFetchEvery { get; set; } = TimeSpan.FromSeconds(15);

    private readonly OnlineClient _client;
    private readonly MailboxKeys _box;
    private readonly string _userDir;
    private readonly Func<GuestEndpoint, bool> _accept;
    private readonly HostPins? _pins;
    private readonly byte[]? _expectedHost;
    private readonly byte[] _joinPriv, _joinPub, _tag, _slot;
    private readonly ReplayGuard _helloGuard = new(), _blobGuard = new();
    private readonly HashSet<string> _relayHanded = new(StringComparer.Ordinal);
    private readonly List<GuestEndpoint> _relayWaiting = new();
    private readonly ConcurrentQueue<(string Type, byte[]? Owner, byte[] Blob)> _pushed = new();
    private readonly CancellationTokenSource _stop = new();
    private Task? _loop;
    private OnlineSocket? _memberSocket;
    private volatile SeamlessSession.Status? _status;
    private HostHello? _hello;
    private byte[]? _helloBlob;
    private byte[]? _distrusted;  // the key id we were told about and not (yet) trusted
    private HostHello? _pending;  // its hello, used once the player trusts it
    private volatile bool _trust;
    private string? _postedCode;
    private bool _postedMember;
    private long _postedAt;
    private volatile GuestJoinState _state = GuestJoinState.WaitingForHost;

    public GuestJoinState State => _state;
    public event Action<GuestJoinState>? StateChanged;
    /// <summary>The key id of the host identity that answered (for the friends / lobby steps).</summary>
    public byte[]? HostKeyId => _hello?.KeyId;
    /// <summary>The friend code of the host identity that answered (its tail is shown for a pasted code, review S4).</summary>
    public string? HostFriendCode => _hello is { } h ? OnlineCrypto.FriendCode(h.SignPub) : null;
    /// <summary>This join expects a known host key (a friend, a lobby row, come along); false: a pasted code (first hello).</summary>
    public bool HostExpected => _expectedHost != null;
    /// <summary>The host key id this join pinned from a trusted source (a friend, a lobby row, come along, a guest's invite);
    /// null for a pasted code (the first hello is trusted). The only key a guest may vouch for in its own invites.</summary>
    public byte[]? ExpectedHostKeyId => _expectedHost?.ToArray();
    public int Posts { get; private set; }
    public int RelayCodesHanded => _relayHanded.Count;
    public byte[] Tag => _tag;
    /// <summary>A blob for this join's tag that is not relay candidates (a host-signed party message, piece F / come along),
    /// raised on the session's loop; the reader checks it against the host key.</summary>
    public event Action<byte[]>? PartyBlob;
    internal MailboxKeys Box => _box;
    /// <summary>The host hello this join uses (verified, pinned or expected); null before one.</summary>
    internal HostHello? Hello => _hello;
    /// <summary>A copy of this join's key pair J (the session clears its own when it ends; a party move outlives it).</summary>
    internal (byte[] Priv, byte[] Pub) JoinKeyCopy() => ((byte[])_joinPriv.Clone(), (byte[])_joinPub.Clone());

    public MailboxGuest(OnlineClient client, MailboxKeys box, string userDir, Func<GuestEndpoint, bool> accept, HostPins? pins,
        byte[]? expectedHostKeyId = null)
    {
        _client = client;
        _box = box;
        _userDir = userDir;
        _accept = accept;
        _pins = pins;
        _expectedHost = expectedHostKeyId;
        (_joinPriv, _joinPub) = P256.Current.NewKeyPair();
        _tag = OnlineCrypto.Tag(_joinPub);
        _slot = System.Security.Cryptography.RandomNumberGenerator.GetBytes(16);
    }

    /// <summary>The game's latest party_status.json (null when there is none).</summary>
    public void Update(SeamlessSession.Status? status) => _status = status;

    public void Start() => _loop ??= Task.Run(LoopAsync);

    /// <summary>The player trusts the host identity that replaced the pinned one: pin it and send.</summary>
    public void TrustHost() => _trust = true;

    public async ValueTask DisposeAsync()
    {
        _stop.Cancel();
        try
        {
            if (_loop != null) await _loop.ConfigureAwait(false);
        }
        catch (OperationCanceledException) { }
        catch (Exception e) { OnlineFaults.Note("mailbox guest end", e); }
        finally
        {
            var socket = _memberSocket;
            _memberSocket = null;
            if (socket != null)
            {
                try { await socket.DisposeAsync().ConfigureAwait(false); }
                catch (Exception e) { OnlineFaults.Note("mailbox guest socket end", e); }
            }
            System.Security.Cryptography.CryptographicOperations.ZeroMemory(_joinPriv);
            SetState(GuestJoinState.Stopped);
        }
    }

    private void SetState(GuestJoinState state)
    {
        if (_state == state || _state == GuestJoinState.Stopped) return;
        _state = state;
        OnlineFaults.Raise("mailbox guest state", StateChanged, state);
    }

    private async Task LoopAsync()
    {
        var fetchAt = DateTime.MinValue;
        DateTime? joiningSince = null;
        var faults = 0;
        while (!_stop.IsCancellationRequested)
        {
            try { await Task.Delay(250, _stop.Token).ConfigureAwait(false); }
            catch (OperationCanceledException) { break; }
            var status = _status;
            var member = PartyStates.InParty(status?.role, status?.state);
            try
            {
                if (_trust)
                {
                    _trust = false;
                    if (_pending is { } trusted && _expectedHost == null)
                    {
                        _pins?.Set(_box.Id, trusted.KeyId);
                        _distrusted = null;
                        _pending = null;
                        Use(trusted);
                        SetState(GuestJoinState.WaitingForHost);
                    }
                }
                // fetch only while the game is trying to join (not before its status exists, not after an error)
                var joining = PartyStates.Joining(status?.role, status?.state);
                joiningSince = joining ? joiningSince ?? DateTime.UtcNow : null;
                var every = joiningSince is { } since && DateTime.UtcNow - since >= SlowAfter ? SlowFetchEvery : FetchEvery;
                if (joining && DateTime.UtcNow - fetchAt >= every)
                {
                    fetchAt = DateTime.UtcNow;
                    await FetchAsync().ConfigureAwait(false);
                }
                if (member && _memberSocket == null) OpenMemberSocket();
                while (_pushed.TryDequeue(out var item))
                {
                    try
                    {
                        if (item.Type == "hello") ReadHello(item.Owner!, item.Blob);
                        else ReadRelay(item.Blob);
                    }
                    catch (Exception e) { OnlineFaults.Note("mailbox guest message", e); }  // that message only
                }
                if (member && _state is GuestJoinState.Sent or GuestJoinState.WaitingForHost) SetState(GuestJoinState.InParty);
                await PostAsync(status, member).ConfigureAwait(false);
                HandRelays();
                faults = 0;
            }
            catch (OperationCanceledException) when (_stop.IsCancellationRequested) { break; }
            catch (Exception e)
            {
                OnlineFaults.Note("mailbox guest", e);
                try { await Task.Delay(OnlineFaults.Backoff(++faults), _stop.Token).ConfigureAwait(false); }
                catch (OperationCanceledException) { break; }
            }
        }
    }

    private async Task FetchAsync()
    {
        var answer = await _client.PostAsync("/v1/mbox/fetch",
            new JsonObject { ["mbox"] = B64u.Encode(_box.Id), ["tag"] = B64u.Encode(_tag) }, _stop.Token).ConfigureAwait(false);
        if (!answer.Ok) return;
        var hello = ServerFrames.FetchHello(answer.Body!, out var blobs, out var ok);
        if (!ok) return;
        if (hello is { } h) OnlineFaults.Guard("mailbox guest hello", () => ReadHello(h.OwnerPub, h.Blob));
        foreach (var b in blobs!) OnlineFaults.Guard("mailbox guest message", () => ReadRelay(b.Blob));
    }

    private void ReadHello(byte[] ownerPub, byte[] blob)
    {
        var nowMs = _client.NowMs;
        if (_helloBlob != null && blob.AsSpan().SequenceEqual(_helloBlob))
        {
            if (_hello != null && nowMs - _hello.T > 300_000) _hello = null;  // the host stopped refreshing it
            return;
        }
        var hello = MailboxCrypto.OpenHello(_box, ownerPub, blob, _helloGuard, nowMs);
        if (hello == null) return;
        _helloBlob = blob;
        if (_expectedHost != null)
        {
            if (!OnlineCrypto.Same(hello.KeyId, _expectedHost)) { _hello = null; SetState(GuestJoinState.WrongHost); return; }
        }
        else if (_pins != null)
        {
            var pinned = _pins.Get(_box.Id);
            if (pinned == null) _pins.Set(_box.Id, hello.KeyId);
            else if (!OnlineCrypto.Same(pinned, hello.KeyId))
            {
                _hello = null;
                _pending = hello;
                if (_distrusted == null || !OnlineCrypto.Same(_distrusted, hello.KeyId))
                {
                    _distrusted = hello.KeyId;
                    _state = GuestJoinState.WaitingForHost;
                    SetState(GuestJoinState.HostChanged);
                }
                return;
            }
        }
        if (_hello != null && !OnlineCrypto.Same(_hello.KeyId, hello.KeyId) && _expectedHost == null && _pins == null)
        {
            // no pin store: another identity within one join is still a change
            _hello = null;
            _distrusted = hello.KeyId;
            _pending = hello;
            SetState(GuestJoinState.HostChanged);
            return;
        }
        Use(hello);
    }

    private void Use(HostHello hello)
    {
        var newSession = _hello == null || !hello.SessPub.AsSpan().SequenceEqual(_hello.SessPub);
        _hello = hello;
        if (newSession) _postedCode = null;  // a new hosting session: send again now
    }

    private void ReadRelay(byte[] blob)
    {
        var codes = MailboxCrypto.OpenRelay(_box, _joinPriv, blob, _blobGuard, _client.NowMs, _accept);
        if (codes == null)
        {
            OnlineFaults.Raise("mailbox guest party message", PartyBlob, blob);
            return;
        }
        foreach (var code in codes)
            if (_relayHanded.Count + _relayWaiting.Count < 16 && !_relayHanded.Contains(code.Code) && !_relayWaiting.Contains(code))
                _relayWaiting.Add(code);
    }

    private async Task PostAsync(SeamlessSession.Status? status, bool member)
    {
        if (_hello == null || status == null || status.role != "guest") return;
        if (!member && !PartyStates.Joining(status.role, status.state)) return;
        if (MailboxCrypto.OwnCodes(status.guest_code, _accept) is not { } own) return;
        var text = own.Code.Code + (own.Code6 is { } six ? "," + six.Code : "");
        var nowMs = _client.NowMs;
        if (!GuestPostRules.Due(text, _postedCode, _postedMember, _postedAt, member, nowMs)) return;
        var blob = MailboxCrypto.GuestCodeBlob(_box, _hello.SessPub, own.Code, own.Code6, _joinPub, member, nowMs, status.reach);
        var answer = await _client.PostAsync("/v1/mbox/put", new JsonObject
        {
            ["mbox"] = B64u.Encode(_box.Id),
            ["to"] = "host",
            ["blob"] = B64u.Encode(blob),
            ["slot"] = B64u.Encode(_slot),
        }, _stop.Token).ConfigureAwait(false);
        _postedAt = nowMs;  // also after a refusal: no tight retry loop
        if (!answer.Ok) return;
        _postedCode = text;
        _postedMember = member;
        Posts++;
        if (!member) SetState(GuestJoinState.Sent);
    }

    private void HandRelays()
    {
        if (_relayWaiting.Count == 0) return;
        try { PartyCommandWriter.AddRelayCodes(_userDir, _relayWaiting); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return; }
        foreach (var c in _relayWaiting) _relayHanded.Add(c.Code);
        _relayWaiting.Clear();
    }

    private void OpenMemberSocket()
    {
        _memberSocket = new OnlineSocket(_client, "mailbox", "/v1/ws/mbox",
            () => new JsonObject { ["sign_pub"] = B64u.Encode(_client.Identity.SignPub), ["tag"] = B64u.Encode(_tag) },
            ("NW-Mbox", B64u.Encode(_box.Id)));
        _memberSocket.Frame += frame =>
        {
            if (_pushed.Count >= 64) return;
            if (frame.Type == "hello" && frame.Bytes("owner_pub", P256.PublicLength) is { } owner && frame.Bytes("blob") is { } h)
                _pushed.Enqueue(("hello", owner, h));
            else if (frame.Type == "blob" && frame.Str("to") == B64u.Encode(_tag) && frame.Bytes("blob") is { } b)
                _pushed.Enqueue(("blob", null, b));
        };
        _memberSocket.Start();
    }
}
