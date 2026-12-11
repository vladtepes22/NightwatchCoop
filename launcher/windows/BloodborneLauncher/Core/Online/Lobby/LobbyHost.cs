using System.Security.Cryptography;
using System.Text.Json.Nodes;

namespace BloodborneLauncher.Core.Online.Lobby;

/// <summary>The hosting side of the public lobby (friends.md G, friends-security.md 4 G): posts, updates and removes this
/// launcher's row over the presence socket, answers guests' asks with the party code sealed to each guest, and runs the
/// password gate for a passworded party. One hosting session = one random row id, one session ECDH key (its public half
/// signed in the row) and, with a password, one random salt and the slow gate key; a new password starts a new
/// session (asks of the old one die with it).
///
/// The gate: the host sends a 32-byte nonce, the guest answers HMAC(K_pw, "nw-gate-v1" || nonce || guest key id || row id)
/// (PROTOCOL 1.12) inside the sealed channel, the host checks it in fixed time and answers exactly one second after the
/// answer arrived, right or wrong; wrong answers are counted by <see cref="LobbyGate"/>. The game's own password check stays
/// behind it (the release carries the password the game asks for).</summary>
public sealed class LobbyHost : IDisposable
{
    public const int MaxPending = 64, AskLifeMs = 60_000;

    private readonly ILobbyTransport _transport;
    private readonly OnlineIdentity _identity;
    private readonly LobbyClock _clock;
    private readonly SemaphoreSlim _update = new(1, 1);
    private readonly object _lock = new();
    private Session? _session;

    private sealed class Session
    {
        public required byte[] RowId, SessPriv, SessPub, SessSig;
        public byte[]? Salt, GateKey;
        public required LobbyOffer Offer;
        public string? Posted;
        public readonly LobbyGate Gate = new();
        public readonly ReplayGuard Guard = new();
        public readonly Dictionary<string, Pending> Pending = new(StringComparer.Ordinal);
    }

    private sealed record Pending(byte[] Ask, byte[] Guest, byte[] ReplyPub, byte[] Nonce, long Since);

    /// <summary>This hosting session's counts, for the host's own line: asks heard, codes given, refusals, wrong passwords.</summary>
    public int Asks { get; private set; }
    public int Released { get; private set; }
    public int Refused { get; private set; }
    public int WrongAnswers { get; private set; }
    /// <summary>Invade requests answered with the party's address.</summary>
    public int InvadeAnswers { get; private set; }
    /// <summary>The relay of last resort for one invader of this party (null: none now): makes the one-off secret, hands it
    /// to the running game and returns it with a guest token (<see cref="RelayTokens.InvaderPassAsync"/>). Called once per
    /// answered invade request.</summary>
    public Func<Task<LobbyRelayPass?>>? InvaderRelay { get; set; }
    /// <summary>The Worker refused the row (<c>row_taken</c>, <c>lobby_ip_limit</c>, <c>lobby_full</c>, <c>bad_field</c>...).</summary>
    public string? RowError { get; private set; }
    public bool Listed => _session?.Posted != null;
    public bool GateClosed
    {
        get { lock (_lock) return _session?.Gate.IsClosed(_clock.NowMs) == true; }
    }
    public byte[]? RowId => _session?.RowId;

    /// <summary>Any count or state above changed (raised on the transport's thread).</summary>
    public event Action? Changed;
    /// <summary>The password gate closed after 30 wrong passwords in an hour (for 15 minutes).</summary>
    public event Action? GateClosedNow;

    public LobbyHost(ILobbyTransport transport, OnlineIdentity identity, LobbyClock? clock = null)
    {
        _transport = transport;
        _identity = identity;
        _clock = clock ?? LobbyClock.Real;
        _transport.FrameReceived += OnFrame;
        _transport.Ready += OnReady;
    }

    public void Dispose()
    {
        _transport.FrameReceived -= OnFrame;
        _transport.Ready -= OnReady;
    }

    /// <summary>Posts or updates the row for <paramref name="offer"/> (sent only when it changed), or removes it (null).</summary>
    public async Task UpdateAsync(LobbyOffer? offer, CancellationToken cancel = default)
    {
        await _update.WaitAsync(cancel);
        try { await UpdateLockedAsync(offer, force: false, cancel); }
        finally { _update.Release(); }
    }

    private async Task UpdateLockedAsync(LobbyOffer? offer, bool force, CancellationToken cancel)
    {
        var current = _session;
        if (offer == null)
        {
            if (current == null) return;
            lock (_lock) _session = null;
            CryptographicOperations.ZeroMemory(current.SessPriv);
            if (current.Posted != null) await _transport.SendAsync(LobbyPayloads.LobbyClear(), cancel);
            Changed?.Invoke();
            return;
        }
        if (current == null || current.Offer.Password != offer.Password)
        {
            var rowId = RandomNumberGenerator.GetBytes(LobbyRows.RowIdLength);
            var (sessPriv, sessPub) = P256.Current.NewKeyPair();
            byte[]? salt = null, gateKey = null;
            if (offer.Password.Length > 0)
            {
                salt = RandomNumberGenerator.GetBytes(LobbyRows.SaltLength);
                var password = offer.Password;
                gateKey = await Task.Run(() => OnlineCrypto.GateKey(password, salt), cancel);  // ~0.1 s, once per session
            }
            var session = new Session
            {
                RowId = rowId, SessPriv = sessPriv, SessPub = sessPub, SessSig = LobbyRows.SignSession(_identity, rowId, sessPub),
                Salt = salt, GateKey = gateKey, Offer = offer,
            };
            session.Gate.Closed += () => GateClosedNow?.Invoke();
            lock (_lock) _session = session;
            if (current != null) CryptographicOperations.ZeroMemory(current.SessPriv);
            Asks = Released = Refused = WrongAnswers = InvadeAnswers = 0;
            RowError = null;
            current = session;
            force = true;
        }
        else current.Offer = offer;
        var row = LobbyRows.BuildOwn(offer, current.RowId, current.Salt, current.SessPub, current.SessSig, _identity);
        if (row == null)
        {
            if (current.Posted != null) await _transport.SendAsync(LobbyPayloads.LobbyClear(), cancel);
            current.Posted = null;
            Changed?.Invoke();
            return;
        }
        var text = row.ToJsonString();
        if (!force && text == current.Posted) return;
        current.Posted = text;  // before the send: a refusal (an error frame) may come back inside it and clears this
        if (!await _transport.SendAsync(LobbyPayloads.LobbySet(row), cancel)) current.Posted = null;
        Changed?.Invoke();
    }

    /// <summary>After <c>ready</c> / <c>resync</c>: the Worker forgot the row; the session (and its asks' keys) stays.</summary>
    private async void OnReady()
    {
        try
        {
            await _update.WaitAsync();
            try { if (_session is { } s) await UpdateLockedAsync(s.Offer, force: true, CancellationToken.None); }
            finally { _update.Release(); }
        }
        catch (Exception e) when (e is OperationCanceledException or ObjectDisposedException) { }
        catch (Exception e) { OnlineFaults.Note("lobby host ready", e); }  // async void: nothing may escape (review T4)
    }

    private void OnFrame(string text) => _ = HandleAsync(text);

    /// <summary>One server frame (the tests await it; the transport's event does not).</summary>
    internal async Task HandleAsync(string text)
    {
        try
        {
            if (LobbyPayloads.ReadFrame(text) is not { } frame) return;
            switch (frame.Str("type"))
            {
                case "ask": await OnAsk(frame); break;
                case "ask_msg": await OnAskMsg(frame); break;
                case "ask_end":
                    if (frame.Bytes("ask", 16) is { } ended && _session is { } s)
                        lock (_lock) s.Pending.Remove(B64u.Encode(ended));
                    break;
                case "error":
                    if (frame.Str("ref") is "lobby_set" && frame.Str("code") is { Length: <= 64 } code)
                    {
                        RowError = code;
                        if (_session is { } own) own.Posted = null;
                        Changed?.Invoke();
                    }
                    break;
            }
        }
        catch (Exception e) when (e is CryptographicException or ArgumentException or InvalidOperationException or OperationCanceledException) { }
        catch (Exception e) { OnlineFaults.Note("lobby host frame", e); }  // that frame only (review T4)
    }

    private async Task OnAsk(StrictJson frame)
    {
        if (!frame.HasExactly("type", "ask", "row", "from", "sign_pub", "blob") || frame.Bytes("ask", 16) is not { } ask) return;
        var s = _session;
        if (s == null || frame.Bytes("row", 16) is not { } row || !OnlineCrypto.Same(row, s.RowId) ||
            frame.Bytes("from", OnlineCrypto.KeyIdLength) is not { } guest || frame.Bytes("sign_pub", P256.PublicLength) is not { } guestPub ||
            !OnlineCrypto.Same(OnlineCrypto.KeyId(guestPub), guest) || LobbyPayloads.Blob(frame) is not { } blob)
        {
            await _transport.SendAsync(LobbyPayloads.AskEnd(ask), CancellationToken.None);
            return;
        }
        var now = _clock.NowMs;
        var opened = OnlineCrypto.Open(s.SessPriv, AeadKind.Lobby, s.RowId, guest, blob);
        var body = opened == null ? null : OnlineEnvelope.Read(opened, s.Guard, now, LobbyPayloads.MaxBody);
        if (body == null || LobbyPayloads.ReadAsk(body) is not { } asked)
        {
            await _transport.SendAsync(LobbyPayloads.AskEnd(ask), CancellationToken.None);
            return;
        }
        var replyPub = asked.ReplyPub;
        var guestKey = B64u.Encode(guest);
        var pending = new Pending(ask, guest, replyPub, RandomNumberGenerator.GetBytes(32), now);
        if (asked.Want == LobbyWant.Invade)
        {
            await OnInvadeAsk(s, pending, guestKey, now);
            return;
        }
        JsonObject answer;
        var end = true;
        // One lock for every count: answers of several asks may finish their second at once on other threads.
        lock (_lock)
        {
            Asks++;
            if (s.Gate.AdmitAsk(guestKey, now) != LobbyGate.AskVerdict.Ok) answer = LobbyPayloads.Refuse(LobbyRefusal.Busy);
            else if (s.Offer.Players >= s.Offer.Max) answer = LobbyPayloads.Refuse(LobbyRefusal.Full);
            else if (s.GateKey == null) answer = LobbyPayloads.Release(s.Offer.Code, s.Offer.Password, s.Offer.World);
            else if (s.Gate.IsClosed(now)) answer = LobbyPayloads.Refuse(LobbyRefusal.GateClosed, wait: s.Gate.ClosedWaitSeconds(now));
            else if (s.Gate.TriesLeft(guestKey, now) == 0)
                answer = LobbyPayloads.Refuse(LobbyRefusal.TooManyTries, 0, s.Gate.GuestWaitSeconds(guestKey, now));
            else
            {
                foreach (var old in s.Pending.Where(p => p.Value.Since + AskLifeMs < now).Select(p => p.Key).ToList()) s.Pending.Remove(old);
                if (s.Pending.Count >= MaxPending) answer = LobbyPayloads.Refuse(LobbyRefusal.Busy);
                else
                {
                    s.Pending[B64u.Encode(ask)] = pending;
                    answer = LobbyPayloads.Gate(pending.Nonce);
                    end = false;
                }
            }
            if (answer.ContainsKey("code")) Released++;
            else if (end) Refused++;
        }
        await Reply(s, pending, answer, end, now);
        Changed?.Invoke();
    }

    /// <summary>An invade request: the party's address (and maybe a relay pass) while the party allows invasions and has an
    /// invader's seat, within the gate's caps. Never the code or the password, whatever the party's password is.</summary>
    private async Task OnInvadeAsk(Session s, Pending pending, string guestKey, long now)
    {
        LobbyInvadeOffer? grant = null;
        JsonObject answer;
        lock (_lock)
        {
            Asks++;
            if (s.Gate.AdmitAsk(guestKey, now) != LobbyGate.AskVerdict.Ok) answer = LobbyPayloads.Refuse(LobbyRefusal.Busy);
            else if (s.Offer.Invade is not { } invade) answer = LobbyPayloads.Refuse(LobbyRefusal.NoInvasions);
            else if (invade.Full || s.Offer.Players >= s.Offer.Max) answer = LobbyPayloads.Refuse(LobbyRefusal.Full);
            else if (!s.Gate.AdmitInvade(guestKey, now)) answer = LobbyPayloads.Refuse(LobbyRefusal.Busy);
            else
            {
                grant = invade;
                answer = LobbyPayloads.Invade(invade.Address, null);
                InvadeAnswers++;
            }
            if (grant == null) Refused++;
        }
        if (grant != null && InvaderRelay is { } relay)
        {
            LobbyRelayPass? pass = null;
            try { pass = await relay(); }
            catch (Exception e) when (e is System.Net.Http.HttpRequestException or System.IO.IOException or OperationCanceledException or InvalidOperationException) { }
            if (pass != null) answer = LobbyPayloads.Invade(grant.Address, pass);
        }
        await Reply(s, pending, answer, end: true, _clock.NowMs);
        Changed?.Invoke();
    }

    private async Task OnAskMsg(StrictJson frame)
    {
        var received = _clock.NowMs;
        if (!frame.HasExactly("type", "ask", "blob") || frame.Bytes("ask", 16) is not { } ask || _session is not { } s) return;
        Pending? pending;
        lock (_lock)
        {
            // one answer per ask: a replayed or second answer finds nothing
            if (s.Pending.Remove(B64u.Encode(ask), out pending) && pending.Since + AskLifeMs < received) pending = null;
        }
        if (pending == null || s.GateKey == null) return;
        var blob = LobbyPayloads.Blob(frame);
        var opened = blob == null ? null : OnlineCrypto.Open(s.SessPriv, AeadKind.Lobby, s.RowId, pending.Guest, blob);
        var body = opened == null ? null : OnlineEnvelope.Read(opened, s.Guard, received, LobbyPayloads.MaxBody);
        var given = body == null ? null : LobbyPayloads.ReadAnswer(body);
        // Always the full HMAC compare, also for a malformed answer, so the work does not depend on what came in.
        var right = OnlineCrypto.GateAnswerMatches(s.GateKey, pending.Nonce, pending.Guest, s.RowId, given ?? new byte[32]) && given != null;
        await _clock.Delay((int)Math.Max(0, received + LobbyGate.AnswerDelayMs - _clock.NowMs), CancellationToken.None);
        var now = _clock.NowMs;
        if (!ReferenceEquals(s, _session))
        {
            await _transport.SendAsync(LobbyPayloads.AskEnd(ask), CancellationToken.None);
            return;
        }
        var guestKey = B64u.Encode(pending.Guest);
        JsonObject answer;
        lock (_lock)
        {
            if (s.Gate.IsClosed(now)) answer = LobbyPayloads.Refuse(LobbyRefusal.GateClosed, wait: s.Gate.ClosedWaitSeconds(now));
            else if (s.Gate.TriesLeft(guestKey, now) == 0)
                answer = LobbyPayloads.Refuse(LobbyRefusal.TooManyTries, 0, s.Gate.GuestWaitSeconds(guestKey, now));
            else if (right && s.Offer.Players < s.Offer.Max)
            {
                answer = LobbyPayloads.Release(s.Offer.Code, s.Offer.Password, s.Offer.World);
                Released++;
            }
            else if (right) answer = LobbyPayloads.Refuse(LobbyRefusal.Full);
            else
            {
                WrongAnswers++;
                var left = s.Gate.RecordWrong(guestKey, now);
                answer = LobbyPayloads.Refuse(LobbyRefusal.WrongPassword, left, left == 0 ? s.Gate.GuestWaitSeconds(guestKey, now) : null);
            }
            if (!answer.ContainsKey("code")) Refused++;
        }
        await Reply(s, pending, answer, end: true, now);
        Changed?.Invoke();
    }

    private Task<bool> Reply(Session s, Pending to, JsonObject body, bool end, long now)
    {
        var sealed_ = OnlineCrypto.Seal(to.ReplyPub, AeadKind.Lobby, s.RowId, to.Guest, OnlineEnvelope.Wrap(body, now));
        return _transport.SendAsync(LobbyPayloads.AskReply(to.Ask, sealed_, end), CancellationToken.None);
    }
}
