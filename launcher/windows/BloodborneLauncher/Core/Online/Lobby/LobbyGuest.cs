using System.Collections.Concurrent;
using System.Security.Cryptography;
using System.Threading.Channels;

namespace BloodborneLauncher.Core.Online.Lobby;

/// <summary>The joining side of the public lobby: Join on a row asks the host's launcher (through the Worker and the host's
/// socket) for its code; a passworded party first answers the gate; the answer comes sealed to a fresh key of this ask. The
/// result is checked like any code from the network (strict decoder, the address rules) and then goes the way of a
/// pasted code (<see cref="SeamlessSettings.PendingJoin"/>).</summary>
public sealed class LobbyGuest : IDisposable
{
    public const int AskTimeoutMs = 70_000;

    private readonly ILobbyTransport _transport;
    private readonly OnlineIdentity _identity;
    private readonly LobbyClock _clock;
    private readonly ConcurrentDictionary<string, Channel<StrictJson>> _waiting = new(StringComparer.Ordinal);
    private (string Password, string Salt, byte[] Key)? _lastKey;

    public LobbyGuest(ILobbyTransport transport, OnlineIdentity identity, LobbyClock? clock = null)
    {
        _transport = transport;
        _identity = identity;
        _clock = clock ?? LobbyClock.Real;
        _transport.FrameReceived += OnFrame;
    }

    public void Dispose() => _transport.FrameReceived -= OnFrame;

    private void OnFrame(string text)
    {
        if (LobbyPayloads.ReadFrame(text) is not { } frame || frame.Str("type") is not ("ask_reply" or "ask_end") ||
            frame.Bytes("ask", 16) is not { } ask || !_waiting.TryGetValue(B64u.Encode(ask), out var channel)) return;
        channel.Writer.TryWrite(frame);
    }

    /// <summary>The gate key for a password and row salt (PBKDF2, ~0.1 s): the last one is kept, so a retry with the same
    /// password does not pay again.</summary>
    private byte[] GateKey(string password, byte[] salt)
    {
        var saltText = B64u.Encode(salt);
        if (_lastKey is { } last && last.Password == password && last.Salt == saltText) return last.Key;
        var key = OnlineCrypto.GateKey(password, salt);
        _lastKey = (password, saltText, key);
        return key;
    }

    /// <summary>Asks the host of <paramref name="row"/> for its code (with the password for a passworded row).</summary>
    public Task<LobbyJoinResult> RequestAsync(LobbyRow row, string password, CancellationToken cancel = default) =>
        AskAsync(row, password, LobbyWant.Code, cancel);

    /// <summary>An invade request to the host of <paramref name="row"/>: no password; the answer is the party's address (and
    /// maybe a relay pass) in <see cref="LobbyJoinResult.Invade"/>, or a refusal. A host whose launcher does not know the
    /// request ends the ask (HostLeft).</summary>
    public Task<LobbyJoinResult> InvadeAsync(LobbyRow row, CancellationToken cancel = default) =>
        AskAsync(row, "", LobbyWant.Invade, cancel);

    private async Task<LobbyJoinResult> AskAsync(LobbyRow row, string password, LobbyWant want, CancellationToken cancel)
    {
        if (!LobbyRows.SessionValid(row)) return LobbyJoinResult.Refused(LobbyRefusal.Failed);
        byte[]? gateKey = null;
        if (row.Password && want == LobbyWant.Code)
        {
            if (password.Length == 0 || row.Salt == null) return LobbyJoinResult.Refused(LobbyRefusal.WrongPassword);
            var salt = row.Salt;
            gateKey = await Task.Run(() => GateKey(password, salt), cancel);
        }
        var ask = RandomNumberGenerator.GetBytes(16);
        var askKey = B64u.Encode(ask);
        var (replyPriv, replyPub) = P256.Current.NewKeyPair();
        var guard = new ReplayGuard();
        var channel = Channel.CreateUnbounded<StrictJson>(new UnboundedChannelOptions { SingleReader = true });
        _waiting[askKey] = channel;
        try
        {
            var blob = OnlineCrypto.Seal(row.SessPub, AeadKind.Lobby, row.RowId, _identity.KeyId,
                OnlineEnvelope.Wrap(LobbyPayloads.Ask(replyPub, want), _clock.NowMs));
            if (!await _transport.SendAsync(LobbyPayloads.AskFrame(ask, row.RowId, blob), cancel))
                return LobbyJoinResult.Refused(LobbyRefusal.Failed);
            using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancel);
            timeout.CancelAfter(AskTimeoutMs);
            var answered = false;
            while (true)
            {
                StrictJson frame;
                try { frame = await channel.Reader.ReadAsync(timeout.Token); }
                catch (OperationCanceledException) when (!cancel.IsCancellationRequested)
                {
                    await _transport.SendAsync(LobbyPayloads.AskEnd(ask), CancellationToken.None);
                    return LobbyJoinResult.Refused(LobbyRefusal.NoAnswer);
                }
                if (frame.Str("type") == "ask_end")
                    return LobbyJoinResult.Refused(frame.Str("code") switch
                    {
                        "no_row" or "gone" or "closed" => LobbyRefusal.HostLeft,
                        "ask_limit" or "gate_limit" => LobbyRefusal.Limit,
                        "expired" => LobbyRefusal.NoAnswer,
                        _ => LobbyRefusal.Failed,
                    });
                var shape = frame.Has("end") ? frame.HasExactly("type", "ask", "blob", "end") : frame.HasExactly("type", "ask", "blob");
                var end = frame.Bool("end") == true;
                var opened = shape && LobbyPayloads.Blob(frame) is { } reply
                    ? OnlineCrypto.Open(replyPriv, AeadKind.Lobby, row.RowId, _identity.KeyId, reply) : null;
                var body = opened == null ? null : OnlineEnvelope.Read(opened, guard, _clock.NowMs, LobbyPayloads.MaxBody);
                if (body != null && !end && gateKey != null && !answered && LobbyPayloads.ReadGate(body) is { } nonce)
                {
                    answered = true;
                    var proof = OnlineCrypto.GateAnswer(gateKey, nonce, _identity.KeyId, row.RowId);
                    var sealedAnswer = OnlineCrypto.Seal(row.SessPub, AeadKind.Lobby, row.RowId, _identity.KeyId,
                        OnlineEnvelope.Wrap(LobbyPayloads.Answer(proof), _clock.NowMs));
                    if (!await _transport.SendAsync(LobbyPayloads.AskMsg(ask, sealedAnswer), cancel))
                        return LobbyJoinResult.Refused(LobbyRefusal.Failed);
                    continue;
                }
                if (body != null && end && want == LobbyWant.Code && LobbyPayloads.ReadRelease(body) is { } release) return new LobbyJoinResult(release, null);
                if (body != null && end && want == LobbyWant.Invade && LobbyPayloads.ReadInvade(body) is { } invade)
                    return new LobbyJoinResult(null, null, Invade: invade);
                if (body != null && end && LobbyPayloads.ReadRefusal(body) is { } refusal)
                    return LobbyJoinResult.Refused(refusal.Why, refusal.Left, refusal.Wait);
                if (!end) await _transport.SendAsync(LobbyPayloads.AskEnd(ask), CancellationToken.None);
                return LobbyJoinResult.Refused(LobbyRefusal.Failed);
            }
        }
        finally
        {
            _waiting.TryRemove(askKey, out _);
            CryptographicOperations.ZeroMemory(replyPriv);
        }
    }
}

/// <summary>The public list for the Join page: fetched only while the page is visible in Join mode (<see cref="Tick"/> from
/// the page's one-second timer), about every 15 s (the Worker caches it 10 s), and checked row by row
/// (<see cref="LobbyRows.ParseList"/>) off the UI thread.</summary>
public sealed class LobbyBrowser
{
    public const int PollMs = 15_000, RetryMs = 5_000;

    private readonly Func<ILobbyTransport?> _transport;
    private readonly LobbyClock _clock;
    private long _last = long.MinValue / 2;
    private bool _busy;

    public IReadOnlyList<LobbyRow> Rows { get; private set; } = Array.Empty<LobbyRow>();
    /// <summary>A list came back at least once since the page showed.</summary>
    public bool Answered { get; private set; }
    /// <summary>The last fetch failed (no answer or not a list).</summary>
    public bool Failed { get; private set; }
    public int Fetches { get; private set; }
    /// <summary>The fetch in flight (the tests await it).</summary>
    internal Task? Pending { get; private set; }

    /// <summary>New rows (raised off the UI thread).</summary>
    public event Action? Changed;

    public LobbyBrowser(Func<ILobbyTransport?> transport, LobbyClock? clock = null)
    {
        _transport = transport;
        _clock = clock ?? LobbyClock.Real;
    }

    /// <summary>Fetches when <paramref name="visible"/> and the last fetch is old enough; nothing otherwise.</summary>
    public void Tick(bool visible)
    {
        if (!visible || _busy || _transport() is not { } transport) return;
        var now = _clock.NowMs;
        if (now - _last < (Failed ? RetryMs : PollMs)) return;
        _last = now;
        _busy = true;
        Fetches++;
        Pending = Fetch(transport);
    }

    /// <summary>The Refresh button: the next tick fetches.</summary>
    public void RefreshSoon() => _last = long.MinValue / 2;

    /// <summary>The page left Join mode or closed: the rows are dropped; the next showing fetches at once.</summary>
    public void Forget()
    {
        Rows = Array.Empty<LobbyRow>();
        Answered = Failed = false;
        RefreshSoon();
    }

    private async Task Fetch(ILobbyTransport transport)
    {
        try
        {
            using var timeout = new CancellationTokenSource(10_000);
            var body = await transport.FetchListAsync(timeout.Token).ConfigureAwait(false);
            var parsed = body == null ? null : await Task.Run(() => LobbyRows.ParseList(body)).ConfigureAwait(false);
            Failed = parsed == null;
            if (parsed is { } list)
            {
                Rows = list.Rows;
                Answered = true;
            }
        }
        catch (Exception e) when (e is OperationCanceledException or System.Net.Http.HttpRequestException or System.IO.IOException)
        {
            Failed = true;
        }
        catch (Exception e)
        {
            OnlineFaults.Note("lobby list", e);
            Failed = true;
        }
        finally { _busy = false; }
        Changed?.Invoke();
    }
}
