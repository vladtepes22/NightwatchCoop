using System.Text.Json;
using System.Text.Json.Nodes;

namespace BloodborneLauncher.Core.Online.Friends;

/// <summary>What <see cref="LiveFriendsTransport"/> needs from the online client: the identity once it is registered, signed
/// calls, and the presence socket (PROTOCOL 3.2). <see cref="OnlineFriendsLink"/> is the launcher's (over
/// <see cref="OnlineService"/>); the tests use a fake one. Events may come on any thread.</summary>
public interface IFriendsLink
{
    /// <summary>The identity once the client exists and is registered (PROTOCOL 2.3: before the first socket); waits until
    /// then. Null when the client went away.</summary>
    Task<OnlineIdentity?> ReadyAsync(CancellationToken ct);
    Task<bool> RegisterAsync(CancellationToken ct);
    Task<OnlineAnswer> SignedAsync(string path, JsonObject body, int maxAnswer, CancellationToken ct);
    /// <summary>Opens the presence socket (idempotent) and forwards its events; a socket that is ready already raises
    /// <see cref="Ready"/> at once.</summary>
    void OpenPresence();
    /// <summary>Stops forwarding (the socket itself belongs to the client).</summary>
    void ClosePresence();
    /// <summary>One frame on the presence socket; false when it is not ready or the send failed.</summary>
    Task<bool> SendAsync(JsonObject frame);
    /// <summary>"ready" (with its sockets count), every later frame, and the socket's end.</summary>
    event Action<int>? Ready;
    event Action<ServerFrame>? Frame;
    event Action? Down;
}

/// <summary>Client frames on one socket stay under the Worker's token bucket (PROTOCOL 3.1: 10 frames, one back per second; an
/// empty bucket closes the socket with 1008 and bans the key for 10 minutes): at most <see cref="Burst"/> at once, then one
/// per <see cref="Every"/>; a send waits for its token instead. The auth frame takes one of the Worker's ten, and the rest
/// is a margin for timing. Full again after each "ready" (a new connection, a new bucket).</summary>
public sealed class FramePacer
{
    public const int Burst = 8;
    public static readonly TimeSpan Every = TimeSpan.FromMilliseconds(1100);

    private readonly Func<long> _nowMs;
    private readonly object _lock = new();
    private double _tokens = Burst;
    private long _at;

    public FramePacer(Func<long>? nowMs = null)
    {
        _nowMs = nowMs ?? (() => Environment.TickCount64);
        _at = _nowMs();
    }

    /// <summary>A new connection: the bucket is full.</summary>
    public void Reset()
    {
        lock (_lock) { _tokens = Burst; _at = _nowMs(); }
    }

    /// <summary>Takes a token now (TimeSpan.Zero) or says how long to wait before trying again.</summary>
    public TimeSpan TryTake()
    {
        lock (_lock)
        {
            var now = _nowMs();
            _tokens = Math.Min(Burst, _tokens + (now - _at) / Every.TotalMilliseconds);
            _at = now;
            if (_tokens >= 1)
            {
                _tokens -= 1;
                return TimeSpan.Zero;
            }
            return TimeSpan.FromMilliseconds(Math.Ceiling((1 - _tokens) * Every.TotalMilliseconds));
        }
    }

    public async Task TakeAsync(CancellationToken ct = default)
    {
        for (var wait = TryTake(); wait > TimeSpan.Zero; wait = TryTake()) await Task.Delay(wait, ct).ConfigureAwait(false);
    }
}

/// <summary>The launcher's <see cref="IFriendsLink"/>: the running <see cref="OnlineService"/>'s client and presence socket.
/// The friends and the lobby each have one over the same socket; they share its <see cref="FramePacer"/>.</summary>
public sealed class OnlineFriendsLink : IFriendsLink
{
    private static readonly System.Runtime.CompilerServices.ConditionalWeakTable<OnlineSocket, FramePacer> Pacers = new();

    private static FramePacer PacerOf(OnlineSocket socket) => Pacers.GetValue(socket, _ => new FramePacer());

    private readonly OnlineService _service;
    private readonly object _lock = new();
    private OnlineSocket? _socket;

    public OnlineFriendsLink(OnlineService service) => _service = service;

    public event Action<int>? Ready;
    public event Action<ServerFrame>? Frame;
    public event Action? Down;

    public async Task<OnlineIdentity?> ReadyAsync(CancellationToken ct)
    {
        // The service registers by itself right after it made the client; only when that did not work (no network at
        // start) this asks again, 10 s later, then less and less often.
        var wait = TimeSpan.FromSeconds(10);
        DateTime? next = null;
        while (true)
        {
            ct.ThrowIfCancellationRequested();
            if (_service.Client is { } client && _service.Identity is { } identity)
            {
                if (client.Registered) return identity;
                next ??= DateTime.UtcNow + wait;
                if (DateTime.UtcNow >= next)
                {
                    if (await _service.EnsureRegisteredAsync().ConfigureAwait(false)) return identity;
                    wait = TimeSpan.FromTicks(Math.Min(wait.Ticks * 2, TimeSpan.FromMinutes(10).Ticks));
                    next = DateTime.UtcNow + wait;
                }
            }
            await Task.Delay(250, ct).ConfigureAwait(false);
        }
    }

    public Task<bool> RegisterAsync(CancellationToken ct) => _service.EnsureRegisteredAsync();

    public Task<OnlineAnswer> SignedAsync(string path, JsonObject body, int maxAnswer, CancellationToken ct) =>
        _service.Client is { } client ? client.SignedAsync(path, body, ct, maxAnswer) : Task.FromResult(OnlineAnswer.Failed("network"));

    public void OpenPresence()
    {
        var socket = _service.StartPresence();
        if (socket == null) return;
        lock (_lock)
        {
            if (_socket == socket) return;
            Unsubscribe();
            _socket = socket;
            socket.Ready += OnReady;
            socket.Frame += OnFrame;
            socket.Disconnected += OnDisconnected;
            socket.Stopped += OnDisconnected;
        }
        if (socket.IsReady) Ready?.Invoke(1);
    }

    public void ClosePresence()
    {
        lock (_lock) Unsubscribe();
    }

    private void Unsubscribe()
    {
        if (_socket is not { } socket) return;
        socket.Ready -= OnReady;
        socket.Frame -= OnFrame;
        socket.Disconnected -= OnDisconnected;
        socket.Stopped -= OnDisconnected;
        _socket = null;
    }

    private void OnReady(ServerFrame ready)
    {
        if (_socket is { } socket) PacerOf(socket).Reset();
        Ready?.Invoke((int)(ready.Json.Int("sockets") ?? 1));
    }
    private void OnFrame(ServerFrame frame) => Frame?.Invoke(frame);
    private void OnDisconnected(int? code) => Down?.Invoke();

    public async Task<bool> SendAsync(JsonObject frame)
    {
        OnlineSocket? socket;
        lock (_lock) socket = _socket;
        if (socket == null || !socket.IsReady) return false;
        await PacerOf(socket).TakeAsync().ConfigureAwait(false);
        return await socket.SendAsync(frame).ConfigureAwait(false);
    }
}

/// <summary>
/// The friends transport over the online client (friends.md D, PROTOCOL 2.3 friend routes and 3.2 presence frames): signed
/// HTTP for the list and requests, the presence socket for statuses, "appear offline" and invites. Every key the Worker
/// returns is checked (<see cref="FriendCrypto.Check"/>: code recomputed, dh_sig verified) before it is used; statuses and
/// invites are opened under the friend's channel key. Statuses: the newest per friend by (seq, t) is kept (PROTOCOL 1.4), a
/// status from a key not listed yet waits until the next list, and after each list the kept statuses are raised again (the
/// service drops repeats), so the cached copies the Worker sends right after "ready" are never lost. The last status frames
/// are sent again on "resync"; the service publishes again after "ready" and "friends_changed". A status of more than 100
/// friends goes as "status" + "status_more". Failures surface only as <see cref="FriendsException"/> with the PROTOCOL 5
/// code ("offline" for no answer). Nothing here logs or stores a status, a code, a password or a key.
/// </summary>
public sealed class LiveFriendsTransport : IFriendsTransport
{
    public const int ListAnswerMax = 1 << 20;
    /// <summary>How long an invite waits for the Worker's answer ("invite_ack", or the error "invite_limit").</summary>
    public static TimeSpan InviteErrorWait { get; set; } = TimeSpan.FromSeconds(3);
    /// <summary>Kept statuses are raised again this long after a list returned (after the service applied it).</summary>
    public static TimeSpan ReplayDelay { get; set; } = TimeSpan.FromMilliseconds(150);
    private const int MaxWaiting = FriendLimits.MaxFriends;

    private readonly IFriendsLink _link;
    private readonly object _lock = new();
    private readonly Dictionary<string, FriendKeys> _friends = new(StringComparer.Ordinal);
    private readonly Dictionary<string, FriendKeys> _known = new(StringComparer.Ordinal);
    private readonly Dictionary<string, FriendStatus> _latest = new(StringComparer.Ordinal);
    private readonly Dictionary<string, (byte[] Body, byte[] Wrap)> _waiting = new(StringComparer.Ordinal);
    private readonly List<DateTimeOffset> _invites = new();
    private IReadOnlyList<JsonObject>? _lastFrames;
    private readonly SemaphoreSlim _statusLock = new(1, 1);
    private long _statusVersion;
    private TaskCompletionSource<string>? _inviteError;
    private OnlineIdentity? _identity;
    private CancellationTokenSource? _run;
    private volatile bool _connected;
    private bool _subscribed;

    public LiveFriendsTransport(IFriendsLink link) => _link = link;

    public string OwnCode { get; private set; } = "";
    public string OwnKeyId { get; private set; } = "";
    public bool Connected => _connected;

    public event Action<string, FriendStatus>? StatusReceived;
    public event Action<string>? FriendOffline;
    public event Action<string, Invite>? InviteReceived;
    public event Action<string, string>? InviteUnreadable;
    public event Action? FriendsChanged;
    public event Action<bool>? ConnectionChanged;
    public event Action<int>? SocketsChanged;
    public event Action<int?>? OnlinePlayersChanged;
    public int? OnlinePlayers { get; private set; }
    public event Action<Broadcast?>? BroadcastReceived;

    /// <summary>The status frames sent last (tests).</summary>
    internal IReadOnlyList<JsonObject>? LastFrames => _lastFrames;

    // ---------------------------------------------------------------- start / stop

    public void Start()
    {
        if (_run != null) return;
        _run = new CancellationTokenSource();
        var token = _run.Token;
        if (!_subscribed)
        {
            _subscribed = true;
            _link.Ready += OnReady;
            _link.Frame += OnFrame;
            _link.Down += OnDown;
        }
        _ = Task.Run(async () =>
        {
            try
            {
                var identity = await _link.ReadyAsync(token).ConfigureAwait(false);
                if (identity == null || token.IsCancellationRequested) return;
                _identity = identity;
                OwnKeyId = FriendCrypto.Hex(identity.KeyId);
                OwnCode = identity.FriendCode;
                _link.OpenPresence();
            }
            catch (OperationCanceledException) { }
            catch (Exception e) { OnlineFaults.Note("friends start", e); }
        });
    }

    public void Stop()
    {
        _run?.Cancel();
        _run = null;
        if (_subscribed)
        {
            _subscribed = false;
            _link.Ready -= OnReady;
            _link.Frame -= OnFrame;
            _link.Down -= OnDown;
            _link.ClosePresence();
        }
        OnDown();
    }

    public void Dispose() => Stop();

    private void OnReady(int sockets)
    {
        if (_identity == null) return;
        _connected = true;
        ConnectionChanged?.Invoke(true);
        SocketsChanged?.Invoke(Math.Max(1, sockets));
    }

    private void OnDown()
    {
        if (OnlinePlayers != null)
        {
            OnlinePlayers = null;
            OnlinePlayersChanged?.Invoke(null);
        }
        lock (_lock)
        {
            // Nothing a closed socket said stays true; the Worker sends its cached statuses again after the next "ready".
            _latest.Clear();
            _waiting.Clear();
            _lastFrames = null;
        }
        _inviteError?.TrySetResult("offline");
        if (!_connected) return;
        _connected = false;
        ConnectionChanged?.Invoke(false);
    }

    // ---------------------------------------------------------------- frames

    private void OnFrame(ServerFrame frame)
    {
        switch (frame.Type)
        {
            case "status":
                if (frame.Bytes("from", OnlineCrypto.KeyIdLength) is { } sender && frame.Bytes("body") is { } body && frame.Bytes("wrap", 60) is { } wrap)
                    OnStatus(FriendCrypto.Hex(sender), body, wrap);
                break;
            case "offline":
                if (frame.Bytes("from", OnlineCrypto.KeyIdLength) is { } gone)
                {
                    var hex = FriendCrypto.Hex(gone);
                    lock (_lock)
                    {
                        _latest.Remove(hex);
                        _waiting.Remove(hex);
                    }
                    FriendOffline?.Invoke(hex);
                }
                break;
            case "invite":
                if (frame.Bytes("from", OnlineCrypto.KeyIdLength) is { } inviter && frame.Bytes("blob") is { } blob)
                {
                    var hex = FriendCrypto.Hex(inviter);
                    FriendKeys? keys;
                    lock (_lock) keys = _friends.GetValueOrDefault(hex);
                    if (keys == null) InviteUnreadable?.Invoke(hex, "from a key this launcher has no friend for (its friends list not loaded yet?)");
                    else if (_identity == null) InviteUnreadable?.Invoke(hex, "this launcher's identity is not loaded yet");
                    else if (FriendCrypto.OpenInvite(_identity, keys, blob) is { } invite) InviteReceived?.Invoke(hex, invite);
                    else InviteUnreadable?.Invoke(hex, "it could not be opened (the friend's keys here do not match)");
                }
                break;
            case "invite_ack":
                _inviteError?.TrySetResult(frame.Json.Bool("delivered") == true ? "delivered" : "not_delivered");
                break;
            case "online":
                if (_connected && frame.Json.Int("n") is { } n and >= 0 and <= int.MaxValue && OnlinePlayers != (int)n)
                {
                    OnlinePlayers = (int)n;
                    OnlinePlayersChanged?.Invoke(OnlinePlayers);
                }
                break;
            case "broadcast":
                // PROTOCOL 12: shown only when the owner's signature verifies against the pinned key; a bad one is dropped
                if (Broadcasts.FromFrame(frame, Broadcasts.PinnedKey) is { Ok: true } b) BroadcastReceived?.Invoke(b.Value);
                break;
            case "friends_changed":
                FriendsChanged?.Invoke();
                break;
            case "resync":
                _ = ResendAsync();
                break;
            case "error":
                var code = frame.Str("code") ?? "internal";
                if (frame.Str("ref") == "invite") _inviteError?.TrySetResult(code);
                else if (frame.Str("ref") == "status_more" && code == "no_status") _ = ResendAsync();
                break;
        }
    }

    private void OnStatus(string sender, byte[] body, byte[] wrap)
    {
        FriendStatus? status = null;
        lock (_lock)
        {
            if (!_friends.TryGetValue(sender, out var keys))
            {
                // Not listed yet (the cached copies come right after "ready", before the list): opened after the next list.
                if (_waiting.Count < MaxWaiting || _waiting.ContainsKey(sender)) _waiting[sender] = (body, wrap);
                return;
            }
            status = Keep(sender, keys, body, wrap);
        }
        if (status != null) StatusReceived?.Invoke(sender, status);
    }

    /// <summary>Opens a status and keeps it when it is newer than the kept one (PROTOCOL 1.4: seq first, then t). Under the lock.</summary>
    private FriendStatus? Keep(string sender, FriendKeys keys, byte[] body, byte[] wrap)
    {
        if (_identity == null || FriendCrypto.OpenStatus(_identity, keys, wrap, body) is not { } status) return null;
        if (_latest.TryGetValue(sender, out var kept) && !StatusFreshness.Newer((status.Seq, status.T), (kept.Seq, kept.T))) return null;
        _latest[sender] = status;
        return status;
    }

    private void ReplayLater()
    {
        _ = Task.Run(async () =>
        {
            await Task.Delay(ReplayDelay).ConfigureAwait(false);
            List<KeyValuePair<string, FriendStatus>> kept;
            lock (_lock) kept = _latest.Where(p => _friends.ContainsKey(p.Key)).ToList();
            foreach (var (sender, status) in kept) OnlineFaults.Guard("friends replay", () => StatusReceived?.Invoke(sender, status));
        });
    }

    private async Task ResendAsync()
    {
        IReadOnlyList<JsonObject>? frames;
        lock (_lock) frames = _lastFrames;
        if (frames == null) return;
        try { await SendFramesAsync(frames).ConfigureAwait(false); }
        catch (FriendsException) { }  // the socket went: "ready" brings a new publish
    }

    // ---------------------------------------------------------------- calls

    /// <summary>The PROTOCOL 5 code of a failed answer: "offline" when nothing answered, else the Worker's code.</summary>
    internal static string ErrorCode(OnlineAnswer answer) =>
        answer.Status == 0 ? "offline" : answer.Body?.Str("error") is { Length: > 0 } code ? code : "internal";

    private async Task<StrictJson> CallAsync(string path, JsonObject body, CancellationToken ct, int maxAnswer = OnlineClient.MaxAnswer)
    {
        if (_identity == null) throw new FriendsException("offline");
        var answer = await _link.SignedAsync(path, body, maxAnswer, ct).ConfigureAwait(false);
        if (!answer.Ok) throw new FriendsException(ErrorCode(answer));
        return answer.Body!;
    }

    private OnlineIdentity Me => _identity ?? throw new FriendsException("offline");

    private static string Wire(string keyId) =>
        FriendCrypto.KeyIdOf(keyId) is { } bytes ? B64u.Encode(bytes) : throw new FriendsException("unknown_identity");

    public async Task RegisterAsync(CancellationToken ct = default)
    {
        if (!await _link.RegisterAsync(ct).ConfigureAwait(false)) throw new FriendsException("offline");
    }

    public async Task<FriendIdentity> LookupAsync(string friendCode, CancellationToken ct = default)
    {
        if (OnlineCrypto.ParseFriendCode(friendCode) is not { } code) throw new FriendsException("bad_code");
        var answer = await CallAsync("/v1/id/lookup", new JsonObject { ["code"] = code }, ct).ConfigureAwait(false);
        var keys = FriendCrypto.Check(Me, answer.Str("key_id"), answer.Str("sign_pub"), answer.Str("dh_pub"), answer.Str("dh_sig"), code)
                   ?? throw new FriendsException("bad_code");
        lock (_lock) Remember(keys);
        return new FriendIdentity(keys.KeyIdHex, keys.Code, "");
    }

    private void Remember(FriendKeys keys)
    {
        if (_known.Count >= 4 * FriendLimits.MaxFriends) _known.Clear();
        _known[keys.KeyIdHex] = keys;
    }

    private static string? S(JsonElement e, string name) =>
        e.TryGetProperty(name, out var v) ? StrictJson.ElementStr(v) : null;

    /// <summary>A friend or request entry of friends/list, checked, with the name from its note ("" when none opens).</summary>
    private (FriendKeys Keys, string Name, long NameT)? Entry(JsonElement e)
    {
        if (e.ValueKind != JsonValueKind.Object) return null;
        try
        {
            if (FriendCrypto.Check(Me, S(e, "key_id"), S(e, "sign_pub"), S(e, "dh_pub"), S(e, "dh_sig")) is not { } keys) return null;
            var note = B64u.Decode(S(e, "note"));
            var named = note != null ? FriendCrypto.OpenNoteDated(Me, keys, note) : null;
            return (keys, named?.Name ?? "", named?.T ?? 0);
        }
        catch (Exception e2) when (e2 is not FriendsException)
        {
            OnlineFaults.Note("friends entry", e2);  // one bad entry is skipped, never the list (review T4)
            return null;
        }
    }

    private static IEnumerable<JsonElement> Items(StrictJson body, string name, int max) =>
        body.Raw(name) is { ValueKind: JsonValueKind.Array } list ? list.EnumerateArray().Take(max) : Enumerable.Empty<JsonElement>();

    public async Task<FriendListSnapshot> ListAsync(CancellationToken ct = default)
    {
        var body = await CallAsync("/v1/friends/list", new JsonObject(), ct, ListAnswerMax).ConfigureAwait(false);
        var friends = new List<(FriendKeys Keys, string Name, long NameT)>();
        foreach (var e in Items(body, "friends", FriendLimits.MaxFriends))
            if (Entry(e) is { } f && friends.All(x => x.Keys.KeyIdHex != f.Keys.KeyIdHex)) friends.Add(f);
        var incoming = new List<(FriendKeys Keys, string Name, long NameT)>();
        foreach (var e in Items(body, "incoming", 4 * FriendLimits.MaxPendingToTarget))
            if (Entry(e) is { } r) incoming.Add(r);
        var outgoingIds = Items(body, "outgoing", 4 * FriendLimits.MaxFriends)
            .Select(e => e.ValueKind == JsonValueKind.Object ? B64u.Decode(S(e, "key_id"), OnlineCrypto.KeyIdLength) : null)
            .OfType<byte[]>().Select(b => FriendCrypto.Hex(b)).Distinct().ToList();
        var blocked = Items(body, "blocked", 4 * FriendLimits.MaxFriends)
            .Select(e => B64u.Decode(StrictJson.ElementStr(e), OnlineCrypto.KeyIdLength))
            .OfType<byte[]>().Select(b => FriendCrypto.Hex(b)).Distinct().ToList();
        List<FriendIdentity> outgoing;
        var opened = new List<(string, FriendStatus)>();
        lock (_lock)
        {
            _friends.Clear();
            foreach (var (keys, _, _) in friends) _friends[keys.KeyIdHex] = keys;
            foreach (var (keys, _, _) in incoming) Remember(keys);
            foreach (var gone in _latest.Keys.Where(k => !_friends.ContainsKey(k)).ToList()) _latest.Remove(gone);
            foreach (var (sender, frame) in _waiting.Where(p => _friends.ContainsKey(p.Key)).ToList())
            {
                _waiting.Remove(sender);
                if (Keep(sender, _friends[sender], frame.Body, frame.Wrap) is { } status) opened.Add((sender, status));
            }
            outgoing = outgoingIds.Select(id => _known.TryGetValue(id, out var k) ? new FriendIdentity(id, k.Code, "") : new FriendIdentity(id, "", "")).ToList();
        }
        ReplayLater();
        return new FriendListSnapshot(
            friends.Select(f => new FriendIdentity(f.Keys.KeyIdHex, f.Keys.Code, f.Name, f.NameT)).ToList(),
            incoming.Select(r => new FriendIdentity(r.Keys.KeyIdHex, r.Keys.Code, r.Name)).ToList(),
            outgoing, blocked);
    }

    private FriendKeys KeysOf(string keyId)
    {
        lock (_lock) return _friends.GetValueOrDefault(keyId) ?? _known.GetValueOrDefault(keyId) ?? throw new FriendsException("unknown_identity");
    }

    public async Task<bool> RequestAsync(FriendIdentity to, string myName, CancellationToken ct = default)
    {
        FriendKeys keys;
        try { keys = KeysOf(to.KeyId); }
        catch (FriendsException) when (to.Code.Length > 0)
        {
            await LookupAsync(to.Code, ct).ConfigureAwait(false);
            keys = KeysOf(to.KeyId);
        }
        var note = FriendCrypto.SealNote(Me, keys, myName, OnlineEnvelope.NowMs());
        var answer = await CallAsync("/v1/friends/request", new JsonObject { ["to"] = B64u.Encode(keys.KeyId), ["note"] = B64u.Encode(note) }, ct)
            .ConfigureAwait(false);
        return answer.Str("state") == "friends";
    }

    public async Task AcceptAsync(FriendIdentity from, string myName, CancellationToken ct = default)
    {
        FriendKeys keys;
        try { keys = KeysOf(from.KeyId); }
        catch (FriendsException) { throw new FriendsException("no_request"); }
        var note = FriendCrypto.SealNote(Me, keys, myName, OnlineEnvelope.NowMs());
        await CallAsync("/v1/friends/accept", new JsonObject { ["from"] = B64u.Encode(keys.KeyId), ["note"] = B64u.Encode(note) }, ct).ConfigureAwait(false);
    }

    /// <summary>Notes per call and the room their JSON may take (the Worker: 32 a call, a body of 8192 bytes).</summary>
    public const int NotesPerCall = 32, NotesBodyRoom = 7000;

    public async Task<IReadOnlyList<string>> SendNotesAsync(IReadOnlyList<string> keyIds, string myName, CancellationToken ct = default)
    {
        var me = Me;
        List<FriendKeys> friends;
        lock (_lock) friends = keyIds.Distinct().Select(id => _friends.GetValueOrDefault(id)).OfType<FriendKeys>().ToList();
        var sent = new List<string>();
        var now = OnlineEnvelope.NowMs();
        for (var at = 0; at < friends.Count;)
        {
            var notes = new JsonArray();
            var batch = new List<string>();
            var room = NotesBodyRoom;
            for (; at < friends.Count && batch.Count < NotesPerCall; at++)
            {
                var entry = new JsonObject { ["to"] = B64u.Encode(friends[at].KeyId), ["note"] = B64u.Encode(FriendCrypto.SealNote(me, friends[at], myName, now)) };
                var size = entry.ToJsonString().Length + 1;
                if (batch.Count > 0 && size > room) break;
                room -= size;
                notes.Add(entry);
                batch.Add(friends[at].KeyIdHex);
            }
            try { await CallAsync("/v1/friends/notes", new JsonObject { ["notes"] = notes }, ct).ConfigureAwait(false); }
            catch (FriendsException) when (sent.Count > 0) { break; }  // the rest goes with the next try
            sent.AddRange(batch);
        }
        return sent;
    }

    public Task DeclineAsync(string keyId, CancellationToken ct = default) =>
        CallAsync("/v1/friends/decline", new JsonObject { ["from"] = Wire(keyId) }, ct);

    public Task RemoveAsync(string keyId, CancellationToken ct = default) =>
        CallAsync("/v1/friends/remove", new JsonObject { ["key_id"] = Wire(keyId) }, ct);

    public Task BlockAsync(string keyId, CancellationToken ct = default) =>
        CallAsync("/v1/friends/block", new JsonObject { ["key_id"] = Wire(keyId) }, ct);

    public Task UnblockAsync(string keyId, CancellationToken ct = default) =>
        CallAsync("/v1/friends/unblock", new JsonObject { ["key_id"] = Wire(keyId) }, ct);

    // ---------------------------------------------------------------- status and invites

    /// <summary>The frames of a status to these friends: "status" with the body and the first 100 wraps, then "status_more"
    /// for each further 100 (PROTOCOL 3.2).</summary>
    public static IReadOnlyList<JsonObject> StatusFrames(OnlineIdentity self, FriendStatus status, IEnumerable<FriendKeys> friends)
    {
        var sealedStatus = FriendCrypto.SealStatus(self, status, friends);
        if (sealedStatus.Body.Length > ServerFrames.BlobMax) throw new FriendsException("too_large");
        var packs = FriendCrypto.PackWraps(sealedStatus);
        var first = new JsonObject { ["type"] = "status", ["body"] = B64u.Encode(sealedStatus.Body) };
        if (packs.Count > 0) first["wraps"] = packs[0];
        var frames = new List<JsonObject> { first };
        frames.AddRange(packs.Skip(1).Select(p => new JsonObject { ["type"] = "status_more", ["wraps"] = p }));
        return frames;
    }

    /// <summary>Sends a status (or "hidden") in order: one at a time, and one that a newer status replaced while it waited for
    /// the socket's pacing is not sent at all (the Worker keeps only the last; an older one sent late would replace it).</summary>
    private async Task SendFramesAsync(IReadOnlyList<JsonObject> frames)
    {
        var mine = Interlocked.Increment(ref _statusVersion);
        lock (_lock) _lastFrames = frames;
        await _statusLock.WaitAsync().ConfigureAwait(false);
        try
        {
            foreach (var f in frames)
            {
                if (Interlocked.Read(ref _statusVersion) != mine) return;
                bool sent;
                try { sent = await _link.SendAsync((JsonObject)f.DeepClone()).ConfigureAwait(false); }
                catch (ArgumentException) { throw new FriendsException("too_large"); }
                if (!sent) throw new FriendsException("offline");
            }
        }
        finally { _statusLock.Release(); }
    }

    public Task PublishStatusAsync(FriendStatus status, CancellationToken ct = default)
    {
        List<FriendKeys> friends;
        lock (_lock) friends = _friends.Values.ToList();
        return SendFramesAsync(StatusFrames(Me, status, friends));
    }

    public Task PublishHiddenAsync(CancellationToken ct = default) =>
        SendFramesAsync(new[] { new JsonObject { ["type"] = "status", ["hidden"] = true } });

    public async Task<InviteSend> SendInviteAsync(string keyId, Invite invite, CancellationToken ct = default)
    {
        FriendKeys keys;
        lock (_lock) keys = _friends.GetValueOrDefault(keyId) ?? throw new FriendsException("offline");
        var now = DateTimeOffset.UtcNow;
        lock (_invites)
        {
            _invites.RemoveAll(t => now - t >= TimeSpan.FromMinutes(10));
            if (_invites.Count >= FriendLimits.InvitesPer10Min) throw new FriendsException("invite_limit");
            _invites.Add(now);
        }
        var blob = FriendCrypto.SealInvite(Me, keys, invite);
        if (blob.Length > ServerFrames.BlobMax) throw new FriendsException("too_large");
        var error = new TaskCompletionSource<string>(TaskCreationOptions.RunContinuationsAsynchronously);
        _inviteError = error;
        bool sent;
        try { sent = await _link.SendAsync(new JsonObject { ["type"] = "invite", ["to"] = B64u.Encode(keys.KeyId), ["blob"] = B64u.Encode(blob) }).ConfigureAwait(false); }
        catch (ArgumentException) { throw new FriendsException("too_large"); }
        if (!sent) throw new FriendsException("offline");
        // The Worker answers "invite_ack" (handed on or dropped, PROTOCOL 3.2) or the error "invite_limit".
        var done = await Task.WhenAny(error.Task, Task.Delay(InviteErrorWait, ct)).ConfigureAwait(false);
        if (done != error.Task) return InviteSend.NoAnswer;
        return error.Task.Result switch
        {
            "delivered" => InviteSend.Delivered,
            "not_delivered" => InviteSend.NotDelivered,
            var code => throw new FriendsException(code),
        };
    }
}
