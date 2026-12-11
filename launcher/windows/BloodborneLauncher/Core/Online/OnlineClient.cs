using System.IO;
using System.Net;
using System.Net.Http;
using System.Net.WebSockets;
using System.Text;
using System.Text.Json.Nodes;

namespace BloodborneLauncher.Core.Online;

/// <summary>An answer from the Worker: the HTTP status and the body read strictly, or the error code. Status 0 = no answer
/// (network, timeout, an answer too large or not JSON: <see cref="Error"/> says which).</summary>
public sealed record OnlineAnswer(int Status, StrictJson? Body, string? Error)
{
    public bool Ok => Status is >= 200 and < 300 && Body != null;
    public static OnlineAnswer Failed(string error) => new(0, null, error);
}

/// <summary>Result of <see cref="OnlineClient.RegisterAsync"/> (PROTOCOL.md 2.3 register, 5).</summary>
public enum RegisterResult { Registered, Exists, CodeTaken, Limit, Failed }

/// <summary>The launcher's transport to the Worker (PROTOCOL.md 1.10, 2): signed and plain HTTPS calls with the protocol's
/// retry rules, and the factory for its sockets (<see cref="OnlineSocket"/>). Every answer is read with a size cap and a
/// deadline (a slow or endless answer ends as "timeout" / "too_large", never a hang) and parsed with <see cref="StrictJson"/>.
/// Thread-safe; never logs keys, bodies or answers.</summary>
public sealed class OnlineClient : IDisposable
{
    public const int MaxAnswer = 64 * 1024;
    public static TimeSpan CallTimeout { get; set; } = TimeSpan.FromSeconds(15);

    private readonly HttpClient _http;
    private long _offsetMs;  // server clock minus ours, learnt from a "stale" answer

    /// <summary>The largest clock difference taken from the server: two days cover a wrong time zone and a date one day off.
    /// A PC further off keeps its own clock, its calls stay "stale", and <see cref="ClockRefused"/> says so once.</summary>
    public const long MaxClockOffsetMs = 48L * 3600 * 1000;

    /// <summary>The server's clock is further from this PC's than <see cref="MaxClockOffsetMs"/> (raised once per client).</summary>
    public event Action? ClockRefused;
    private int _clockRefused;

    /// <summary>Takes the server's clock from a "stale" answer if it is within the bound; false (and nothing changes) otherwise.</summary>
    internal bool AdoptServerClock(long serverMs)
    {
        var offset = serverMs - OnlineEnvelope.NowMs();
        if (Math.Abs(offset) > MaxClockOffsetMs)
        {
            if (Interlocked.Exchange(ref _clockRefused, 1) == 0) ClockRefused?.Invoke();
            return false;
        }
        Interlocked.Exchange(ref _offsetMs, offset);
        return true;
    }

    public Uri Server { get; }
    public OnlineIdentity Identity { get; }

    /// <summary>Set once the Worker answered register (this run); <see cref="OnlineService"/> remembers it across runs.</summary>
    public bool Registered { get; set; }

    /// <summary>Raised after a call or socket answer "not_registered" made the client register again.</summary>
    public event Action? Reregistered;

    public OnlineClient(Uri server, OnlineIdentity identity, HttpMessageHandler? handler = null)
    {
        Server = server;
        Identity = identity;
        _http = handler == null ? new HttpClient() : new HttpClient(handler, disposeHandler: false);
        _http.Timeout = Timeout.InfiniteTimeSpan;  // each call has its own deadline
        _http.DefaultRequestHeaders.UserAgent.ParseAdd("NightwatchLauncher/1");
    }

    public void Dispose() => _http.Dispose();

    /// <summary>Tests: the address a local dev Worker (NW_DEV=1) counts this client's calls and sockets under ("nw-dev-ip");
    /// only sent to an http loopback server (a production Worker ignores it anyway).</summary>
    public string? DevAddress
    {
        get => _devAddress;
        init
        {
            if (value == null || Server.Scheme != Uri.UriSchemeHttp || !Server.IsLoopback) return;
            _devAddress = value;
            _http.DefaultRequestHeaders.TryAddWithoutValidation("nw-dev-ip", value);
        }
    }
    private readonly string? _devAddress;

    /// <summary>Unix ms on the server's clock as far as the client knows it.</summary>
    public long NowMs => OnlineEnvelope.NowMs() + Interlocked.Read(ref _offsetMs);

    // ---------------------------------------------------------------- plain calls

    public Task<OnlineAnswer> GetAsync(string path, CancellationToken cancel, int maxAnswer = MaxAnswer) =>
        SendAsync(HttpMethod.Get, path, null, null, maxAnswer, cancel);

    /// <summary>An unsigned POST (mailbox, statistics).</summary>
    public Task<OnlineAnswer> PostAsync(string path, JsonObject body, CancellationToken cancel, int maxAnswer = MaxAnswer) =>
        SendAsync(HttpMethod.Post, path, Encoding.UTF8.GetBytes(body.ToJsonString()), null, maxAnswer, cancel);

    /// <summary>A signed POST (PROTOCOL.md 2.2): NW-Sig + NW-Pub, a fresh nonce per try; one retry with the server's clock on
    /// "stale", one with a new nonce on "replay", and register-then-retry on "not_registered".</summary>
    public async Task<OnlineAnswer> SignedAsync(string path, JsonObject body, CancellationToken cancel, int maxAnswer = MaxAnswer)
    {
        var bytes = Encoding.UTF8.GetBytes(body.ToJsonString());
        bool staleTried = false, replayTried = false, registerTried = path == "/v1/id/register";
        for (var attempt = 0; attempt < 4; attempt++)
        {
            var ts = NowMs;
            var headers = new[]
            {
                ("NW-Sig", Identity.HttpSignature("POST", path, ts, bytes)),
                ("NW-Pub", B64u.Encode(Identity.SignPub)),
            };
            var answer = await SendAsync(HttpMethod.Post, path, bytes, headers, maxAnswer, cancel).ConfigureAwait(false);
            var error = answer.Body?.Str("error");
            if (answer.Status == 401 && error == "stale" && !staleTried && answer.Body!.Int("server_ms") is { } server and > 0)
            {
                staleTried = true;
                if (AdoptServerClock(server)) continue;
                return answer;
            }
            if (answer.Status == 409 && error == "replay" && !replayTried) { replayTried = true; continue; }
            if (answer.Status == 403 && error == "not_registered" && !registerTried)
            {
                registerTried = true;
                Registered = false;
                if (await RegisterAsync(cancel).ConfigureAwait(false) == RegisterResult.Registered)
                {
                    Reregistered?.Invoke();
                    continue;
                }
            }
            return answer;
        }
        return OnlineAnswer.Failed("retries");
    }

    /// <summary>mbox/hello or mbox/take (PROTOCOL.md 1.9, 2.3): the slot owner's proof in the body (owner_pub, ts, a fresh
    /// 16-byte nonce, the signature); one retry with the server's clock on "stale" and one with a new nonce on "replay".</summary>
    public async Task<OnlineAnswer> OwnerAsync(string path, byte[] mbox, byte[]? blob, CancellationToken cancel)
    {
        OnlineAnswer answer = OnlineAnswer.Failed("retries");
        for (var attempt = 0; attempt < 2; attempt++)
        {
            var ts = NowMs;
            var nonce = System.Security.Cryptography.RandomNumberGenerator.GetBytes(16);
            var body = new JsonObject
            {
                ["mbox"] = B64u.Encode(mbox),
                ["owner_pub"] = B64u.Encode(Identity.SignPub),
                ["ts"] = ts,
                ["nonce"] = B64u.Encode(nonce),
                ["sig"] = B64u.Encode(Identity.SignMailboxOwner(mbox, ts, nonce)),
            };
            if (blob != null) body["blob"] = B64u.Encode(blob);
            answer = await PostAsync(path, body, cancel).ConfigureAwait(false);
            if (attempt == 0 && answer.Status == 401 && answer.Error == "stale" && answer.Body?.Int("server_ms") is { } server and > 0)
            {
                if (AdoptServerClock(server)) continue;
                break;
            }
            if (attempt == 0 && answer.Status == 409 && answer.Error == "replay") continue;
            break;
        }
        return answer;
    }

    private readonly SemaphoreSlim _registering = new(1, 1);
    private RegisterWork.Found? _work;  // the last work found: sent again if a call was lost on the way

    /// <summary>Tests: how many times work was searched, and the threads a search uses (0: the default).</summary>
    internal int WorkSearches { get; private set; }
    internal int WorkThreads { get; init; }

    /// <summary>POST /v1/id/register: safe to repeat (the same keys answer existing: true). Checks that the answer names this
    /// identity's key id and friend code. A new identity is first refused with "pow_required" and what to bring (PROTOCOL.md
    /// 1.13): the work is searched on background threads and the call repeated with it; the server may ask more on a busy
    /// day, so that happens up to three times. One registration at a time: a second caller waits and takes its result.</summary>
    public async Task<RegisterResult> RegisterAsync(CancellationToken cancel)
    {
        await _registering.WaitAsync(cancel).ConfigureAwait(false);
        try
        {
            if (Registered) return RegisterResult.Registered;
            return await RegisterOnceAsync(cancel).ConfigureAwait(false);
        }
        finally { _registering.Release(); }
    }

    private async Task<RegisterResult> RegisterOnceAsync(CancellationToken cancel)
    {
        OnlineAnswer answer;
        RegisterWork.Found? sent = null;
        for (var round = 0; ; round++)
        {
            var request = new JsonObject { ["dh_pub"] = B64u.Encode(Identity.DhPub), ["dh_sig"] = B64u.Encode(Identity.DhSig) };
            if (sent != null) request["pow"] = new JsonObject { ["day"] = sent.Day, ["n"] = B64u.Encode(sent.Counter) };
            answer = await SignedAsync("/v1/id/register", request, cancel).ConfigureAwait(false);
            if (answer.Status != 428 || answer.Error != "pow_required" || round == 3) break;
            if (RegisterWork.Read(answer.Body) is not { } asked) return RegisterResult.Failed;  // more than this launcher does
            var kept = _work;
            if (kept != null && !ReferenceEquals(kept, sent) && kept.Day == asked.Day && kept.Bits >= asked.Bits) sent = kept;
            else
            {
                WorkSearches++;
                sent = await RegisterWork.SolveAsync(Identity.KeyId, asked.Day, asked.Bits, cancel, WorkThreads).ConfigureAwait(false);
                cancel.ThrowIfCancellationRequested();
                if (sent == null) return RegisterResult.Failed;
                _work = sent;
            }
        }
        var error = answer.Body?.Str("error");
        if (answer.Status is 200 or 201 && answer.Body is { } body)
        {
            var mine = body.Bytes("key_id", OnlineCrypto.KeyIdLength) is { } id && OnlineCrypto.Same(id, Identity.KeyId) &&
                       OnlineCrypto.ParseFriendCode(body.Str("code")) is { } code && code == OnlineCrypto.ParseFriendCode(Identity.FriendCode);
            Registered = mine;
            if (mine) _work = null;
            return mine ? RegisterResult.Registered : RegisterResult.Failed;
        }
        return (answer.Status, error) switch
        {
            (409, "exists") => RegisterResult.Exists,
            (409, "code_taken") => RegisterResult.CodeTaken,
            (429, "register_limit") => RegisterResult.Limit,
            _ => RegisterResult.Failed,
        };
    }

    /// <summary>GET /v1/info: true when the Worker answers protocol version 1, false when it answers without it, null when it
    /// cannot be reached.</summary>
    public async Task<bool?> SupportsAsync(CancellationToken cancel)
    {
        var answer = await GetAsync("/v1/info", cancel).ConfigureAwait(false);
        if (!answer.Ok || answer.Body!.Raw("versions") is not { ValueKind: System.Text.Json.JsonValueKind.Array } versions) return null;
        foreach (var v in versions.EnumerateArray())
            if (v.ValueKind == System.Text.Json.JsonValueKind.Number && v.TryGetInt32(out var n) && n == 1) return true;
        return false;
    }

    // ---------------------------------------------------------------- the one sender

    internal static bool PathAllowed(string path) =>
        path.StartsWith("/v1/", StringComparison.Ordinal) && path.Length <= 64 && !path.Contains('?') && !path.Contains('#') &&
        path.All(c => c is >= 'a' and <= 'z' or >= '0' and <= '9' or '/' or '_');

    private async Task<OnlineAnswer> SendAsync(HttpMethod method, string path, byte[]? body, (string, string)[]? headers, int maxAnswer,
        CancellationToken cancel)
    {
        if (!PathAllowed(path)) throw new ArgumentException("not a protocol path");
        using var deadline = CancellationTokenSource.CreateLinkedTokenSource(cancel);
        deadline.CancelAfter(CallTimeout);
        try
        {
            using var request = new HttpRequestMessage(method, new Uri(Server, path));
            if (body != null)
            {
                request.Content = new ByteArrayContent(body);
                request.Content.Headers.ContentType = new System.Net.Http.Headers.MediaTypeHeaderValue("application/json");
            }
            foreach (var (name, value) in headers ?? Array.Empty<(string, string)>()) request.Headers.TryAddWithoutValidation(name, value);
            using var response = await _http.SendAsync(request, HttpCompletionOption.ResponseHeadersRead, deadline.Token).ConfigureAwait(false);
            if (response.Content.Headers.ContentLength is { } length && length > maxAnswer) return new OnlineAnswer((int)response.StatusCode, null, "too_large");
            await using var stream = await response.Content.ReadAsStreamAsync(deadline.Token).ConfigureAwait(false);
            var data = await ReadCapped(stream, maxAnswer, deadline.Token).ConfigureAwait(false);
            if (data == null) return new OnlineAnswer((int)response.StatusCode, null, "too_large");
            var json = StrictJson.Parse(data, maxAnswer);
            return new OnlineAnswer((int)response.StatusCode, json, json == null ? "bad_answer" : json.Str("error"));
        }
        catch (OperationCanceledException) when (!cancel.IsCancellationRequested) { return OnlineAnswer.Failed("timeout"); }
        catch (HttpRequestException) { return OnlineAnswer.Failed("network"); }
        catch (IOException) { return OnlineAnswer.Failed("network"); }
    }

    /// <summary>The stream's bytes, or null past <paramref name="cap"/>.</summary>
    internal static async Task<byte[]?> ReadCapped(Stream stream, int cap, CancellationToken cancel)
    {
        var buffer = new byte[Math.Min(cap + 1, 16 * 1024)];
        using var all = new MemoryStream();
        for (;;)
        {
            var n = await stream.ReadAsync(buffer, cancel).ConfigureAwait(false);
            if (n == 0) return all.ToArray();
            if (all.Length + n > cap) return null;
            all.Write(buffer, 0, n);
        }
    }

    /// <summary>The socket URI for a path ("/v1/ws/presence", "/v1/ws/mbox"): wss for https, ws for a local http test server.</summary>
    internal Uri SocketUri(string path)
    {
        var b = new UriBuilder(new Uri(Server, path)) { Scheme = Server.Scheme == "https" ? "wss" : "ws" };
        return b.Uri;
    }
}

/// <summary>One authenticated socket to the Worker (presence or mailbox, PROTOCOL.md 3), kept open until stopped: connect,
/// answer the challenge (1.11), wait for "ready", then hand every checked frame to <see cref="Frame"/>; reconnect with backoff
/// and jitter when it breaks; honour the close codes (1008: wait 10 minutes; 4000: stop; 4003: register, then connect).
/// Keep-alive: WebSocket protocol keep-alive frames (KeepAliveInterval), plus the free {"type":"ping"} auto-response after a
/// quiet minute, so a dead path is noticed: no complete frame for 120 s aborts the socket and reconnects. Frames over 16 KiB,
/// binary frames and garbage abort the socket too. All work runs on the thread pool; events are raised there.</summary>
public sealed class OnlineSocket : IAsyncDisposable
{
    public static TimeSpan ConnectTimeout { get; set; } = TimeSpan.FromSeconds(15);
    public static TimeSpan AuthTimeout { get; set; } = TimeSpan.FromSeconds(10);
    public static TimeSpan QuietPing { get; set; } = TimeSpan.FromSeconds(60);
    public static TimeSpan DeadAfter { get; set; } = TimeSpan.FromSeconds(120);
    public static TimeSpan StableAfter { get; set; } = TimeSpan.FromSeconds(60);

    private readonly OnlineClient _client;
    private readonly string _path;
    private readonly Func<JsonObject> _authExtra;
    private readonly (string Name, string Value)[] _headers;
    private readonly CancellationTokenSource _stop = new();
    private readonly SemaphoreSlim _sendLock = new(1, 1);
    private ClientWebSocket? _ws;
    private Task? _loop;
    private volatile bool _ready;
    private int _attempt;

    /// <summary>The name for diagnostics ("presence", "mailbox"); never an id.</summary>
    public string Name { get; }
    public bool IsReady => _ready;
    /// <summary>The last close code (null while none, or when the connection broke without a close frame).</summary>
    public int? LastClose { get; private set; }
    /// <summary>Connect attempts so far (tests).</summary>
    public int Attempts { get; private set; }

    /// <summary>"ready" arrived (also after every reconnect): send your state again (PROTOCOL.md 3.1).</summary>
    public event Action<ServerFrame>? Ready;
    /// <summary>Every checked frame after "ready" (unknown types included, with Known false).</summary>
    public event Action<ServerFrame>? Frame;
    /// <summary>The socket ended (it will reconnect unless <see cref="Stopped"/> follows).</summary>
    public event Action<int?>? Disconnected;
    /// <summary>The socket gave up for good: stopped, or replaced (4000).</summary>
    public event Action<int?>? Stopped;

    public OnlineSocket(OnlineClient client, string name, string path, Func<JsonObject>? authExtra = null,
        params (string Name, string Value)[] headers)
    {
        _client = client;
        Name = name;
        _path = path;
        _authExtra = authExtra ?? (() => new JsonObject());
        _headers = headers;
    }

    public void Start() => _loop ??= Task.Run(RunAsync);

    public async ValueTask DisposeAsync()
    {
        _stop.Cancel();
        try { _ws?.Abort(); } catch (Exception) { }
        if (_loop != null)
        {
            try { await _loop.ConfigureAwait(false); }
            catch (Exception e) when (e is not OperationCanceledException) { OnlineFaults.Note("socket " + Name + " end", e); }
            catch (OperationCanceledException) { }
        }
        _stop.Dispose();
    }

    /// <summary>Sends one frame (at most 16 KiB) while the socket is ready; false when it is not or the send failed.</summary>
    public async Task<bool> SendAsync(JsonObject frame)
    {
        var ws = _ws;
        if (!_ready || ws == null) return false;
        var bytes = Encoding.UTF8.GetBytes(frame.ToJsonString());
        if (bytes.Length > ServerFrames.MaxFrame) throw new ArgumentException("frame over 16 KiB");
        return await SendRawAsync(ws, bytes).ConfigureAwait(false);
    }

    private async Task<bool> SendRawAsync(ClientWebSocket ws, byte[] bytes)
    {
        try
        {
            await _sendLock.WaitAsync(_stop.Token).ConfigureAwait(false);
            try
            {
                using var deadline = CancellationTokenSource.CreateLinkedTokenSource(_stop.Token);
                deadline.CancelAfter(TimeSpan.FromSeconds(10));
                await ws.SendAsync(bytes, WebSocketMessageType.Text, true, deadline.Token).ConfigureAwait(false);
                return true;
            }
            finally { _sendLock.Release(); }
        }
        catch (Exception e) when (e is WebSocketException or OperationCanceledException or ObjectDisposedException or InvalidOperationException)
        {
            return false;
        }
    }

    private async Task RunAsync()
    {
        var random = new Random();
        while (!_stop.IsCancellationRequested)
        {
            // one connection per pass; nothing a pass throws ends the socket for good (review T4)
            try
            {
                if (!await OneConnectionAsync(random).ConfigureAwait(false)) break;
            }
            catch (OperationCanceledException) when (_stop.IsCancellationRequested) { break; }
            catch (Exception e)
            {
                OnlineFaults.Note("socket " + Name, e);
                _ready = false;
                try { await Task.Delay(OnlineFaults.Backoff(++_attempt), _stop.Token).ConfigureAwait(false); }
                catch (OperationCanceledException) { break; }
            }
        }
        _ready = false;
        OnlineFaults.Raise("socket " + Name + " stopped", Stopped, LastClose);
    }

    /// <summary>One connect, session and wait; false when the socket stops for good.</summary>
    private async Task<bool> OneConnectionAsync(Random random)
    {
        Attempts++;
        int? close = null;
        var stable = false;
        using (var ws = new ClientWebSocket())
        {
            ws.Options.KeepAliveInterval = TimeSpan.FromSeconds(30);
            foreach (var (name, value) in _headers) ws.Options.SetRequestHeader(name, value);
            if (_client.DevAddress is { } dev) ws.Options.SetRequestHeader("nw-dev-ip", dev);
            _ws = ws;
            try { stable = await SessionAsync(ws).ConfigureAwait(false); }
            catch (Exception e) when (e is WebSocketException or OperationCanceledException or IOException or
                                          ObjectDisposedException or InvalidOperationException or HttpRequestException) { }
            catch (Exception e) { OnlineFaults.Note("socket " + Name + " session", e); }  // anything else: reconnect
            _ready = false;
            close = ws.CloseStatus is { } status ? (int)status : null;
            if (ws.State == WebSocketState.Open)
            {
                try
                {
                    using var bye = new CancellationTokenSource(TimeSpan.FromSeconds(2));
                    await ws.CloseOutputAsync(WebSocketCloseStatus.NormalClosure, "", bye.Token).ConfigureAwait(false);
                }
                catch (Exception e) when (e is WebSocketException or OperationCanceledException or ObjectDisposedException) { }
            }
            _ws = null;
        }
        LastClose = close;
        if (_stop.IsCancellationRequested) return false;
        OnlineFaults.Raise("socket " + Name + " disconnected", Disconnected, close);
        if (stable) _attempt = 0;
        if (close == Backoff.NotRegistered)
        {
            _client.Registered = false;
            using var registerDeadline = CancellationTokenSource.CreateLinkedTokenSource(_stop.Token);
            try { await _client.RegisterAsync(registerDeadline.Token).ConfigureAwait(false); }
            catch (OperationCanceledException) { return false; }
        }
        var wait = Backoff.AfterClose(close, _attempt++, random.NextDouble());
        if (wait == null) return false;
        try { await Task.Delay(wait.Value, _stop.Token).ConfigureAwait(false); }
        catch (OperationCanceledException) { return false; }
        return true;
    }

    /// <summary>One connection; true when it stayed ready long enough to reset the backoff.</summary>
    private async Task<bool> SessionAsync(ClientWebSocket ws)
    {
        using (var connect = CancellationTokenSource.CreateLinkedTokenSource(_stop.Token))
        {
            connect.CancelAfter(ConnectTimeout);
            await ws.ConnectAsync(_client.SocketUri(_path), connect.Token).ConfigureAwait(false);
        }
        var reader = new FrameReader(ws, _stop.Token);
        try { return await ReadyLoopAsync(ws, reader).ConfigureAwait(false); }
        finally { reader.Forget(); }
    }

    private async Task<bool> ReadyLoopAsync(ClientWebSocket ws, FrameReader reader)
    {
        // challenge -> auth -> ready, each within the auth deadline
        var challenge = await reader.NextAsync(AuthTimeout).ConfigureAwait(false);
        if (challenge is not { Type: "challenge" } || challenge.Bytes("nonce", 32) is not { } nonce) return false;
        var auth = _authExtra();
        auth["type"] = "auth";
        auth["key_id"] = B64u.Encode(_client.Identity.KeyId);
        auth["sig"] = B64u.Encode(_client.Identity.Sign(OnlineCrypto.WsSignedBytes(nonce, _client.Identity.KeyId)));
        if (!await SendRawAsync(ws, Encoding.UTF8.GetBytes(auth.ToJsonString())).ConfigureAwait(false)) return false;
        var ready = await reader.NextAsync(AuthTimeout).ConfigureAwait(false);
        if (ready is not { Type: "ready" }) return false;
        _ready = true;
        var readyAt = DateTime.UtcNow;
        OnlineFaults.Raise("socket " + Name + " ready", Ready, ready);
        var lastFrame = DateTime.UtcNow;
        var pinged = false;
        while (!_stop.IsCancellationRequested)
        {
            var quiet = DateTime.UtcNow - lastFrame;
            if (quiet >= DeadAfter) break;  // the path is dead: reconnect
            if (quiet >= QuietPing && !pinged)
            {
                pinged = true;
                await SendRawAsync(ws, "{\"type\":\"ping\"}"u8.ToArray()).ConfigureAwait(false);
            }
            var wait = (pinged ? DeadAfter : QuietPing) - quiet;
            var frame = await reader.NextAsync(wait < TimeSpan.FromSeconds(1) ? TimeSpan.FromSeconds(1) : wait, allowTimeout: true).ConfigureAwait(false);
            if (reader.Ended) break;
            if (frame == null) continue;  // the wait ran out: check the clock again
            lastFrame = DateTime.UtcNow;
            pinged = false;
            if (frame.Type == "pong") continue;
            OnlineFaults.Raise("socket " + Name + " frame", Frame, frame);  // a handler that throws costs its frame only
        }
        return DateTime.UtcNow - readyAt >= StableAfter;
    }

    /// <summary>Reads whole text messages of at most 16 KiB. A binary frame, an oversized or malformed message, or a close
    /// ends the reader (<see cref="Ended"/>); a partial message that is not finished within the wait counts as no frame,
    /// and a message dribbled in over more than the dead-path time ends the socket through the caller's clock.</summary>
    private sealed class FrameReader
    {
        private readonly ClientWebSocket _ws;
        private readonly CancellationToken _stop;
        private readonly byte[] _buffer = new byte[ServerFrames.MaxFrame + 1];
        private int _filled;
        private Task<WebSocketReceiveResult>? _pending;

        public bool Ended { get; private set; }

        /// <summary>A receive still running when the socket ends faults when the socket goes: observe it.</summary>
        public void Forget() => _pending?.ContinueWith(t => _ = t.Exception, TaskContinuationOptions.OnlyOnFaulted);

        public FrameReader(ClientWebSocket ws, CancellationToken stop)
        {
            _ws = ws;
            _stop = stop;
        }

        /// <summary>The next complete, checked frame; null when the wait ran out (only with allowTimeout) or the reader
        /// ended. Without allowTimeout a timeout ends the reader.</summary>
        public async Task<ServerFrame?> NextAsync(TimeSpan wait, bool allowTimeout = false)
        {
            var until = DateTime.UtcNow + wait;
            while (!Ended)
            {
                _pending ??= _ws.ReceiveAsync(new ArraySegment<byte>(_buffer, _filled, _buffer.Length - _filled), _stop);
                var left = until - DateTime.UtcNow;
                if (left <= TimeSpan.Zero || await Task.WhenAny(_pending, Task.Delay(left, _stop)).ConfigureAwait(false) != _pending)
                {
                    _stop.ThrowIfCancellationRequested();
                    if (!allowTimeout) Ended = true;
                    return null;
                }
                var result = await _pending.ConfigureAwait(false);
                _pending = null;
                if (result.MessageType == WebSocketMessageType.Close) { Ended = true; return null; }
                if (result.MessageType == WebSocketMessageType.Binary) { Ended = true; return null; }
                _filled += result.Count;
                if (_filled > ServerFrames.MaxFrame) { Ended = true; return null; }
                if (!result.EndOfMessage) continue;
                string text;
                try { text = new UTF8Encoding(false, true).GetString(_buffer, 0, _filled); }
                catch (DecoderFallbackException) { Ended = true; return null; }
                finally { _filled = 0; }
                var frame = ServerFrames.Parse(text);
                if (frame == null) { Ended = true; return null; }
                return frame;
            }
            return null;
        }
    }
}
