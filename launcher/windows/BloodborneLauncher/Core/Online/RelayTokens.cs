using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace BloodborneLauncher.Core.Online;

/// <summary>A token of the relay of last resort (PROTOCOL.md 11) as the Worker grants it: its address list ("name:port"),
/// the token (b64u, 90 bytes) and its expiry. Null from <see cref="Parse"/>: the Worker has no relay ("relay": null) or the
/// answer is malformed.</summary>
public sealed record RelayGrant(IReadOnlyList<string> Addrs, string Token, long ExpMs)
{
    public const int MaxAddrs = 4;

    public static RelayGrant? Parse(StrictJson body)
    {
        if (body.Raw("relay") is not { ValueKind: JsonValueKind.Object } r) return null;
        if (!r.TryGetProperty("addrs", out var addrs) || addrs.ValueKind != JsonValueKind.Array) return null;
        if (!r.TryGetProperty("token", out var token) || token.ValueKind != JsonValueKind.String) return null;
        if (!r.TryGetProperty("exp", out var exp) || exp.ValueKind != JsonValueKind.Number || !exp.TryGetInt64(out var expMs)) return null;
        var list = new List<string>();
        foreach (var a in addrs.EnumerateArray())
        {
            if (a.ValueKind != JsonValueKind.String || SplitAddr(a.GetString()!) == null) return null;
            list.Add(a.GetString()!);
        }
        var t = token.GetString()!;
        if (list.Count == 0 || list.Count > MaxAddrs || B64u.Decode(t, 90) == null) return null;
        return new RelayGrant(list, t, expMs);
    }

    /// <summary>"name:port" -> (name, port); null when malformed (the Worker checks the same).</summary>
    public static (string Host, int Port)? SplitAddr(string text)
    {
        var at = text.LastIndexOf(':');
        if (at <= 0 || at > 253 || !int.TryParse(text[(at + 1)..], System.Globalization.NumberStyles.None,
                System.Globalization.CultureInfo.InvariantCulture, out var port) || port is < 1 or > 65535)
            return null;
        var host = text[..at];
        foreach (var c in host)
            if (!(char.IsAsciiLetterOrDigit(c) || c == '.' || c == '-')) return null;
        return (host, port);
    }
}

/// <summary>The relay of last resort's tokens for one game run (PROTOCOL.md 11): the host's once it hosts an Internet party
/// (its mailbox's owner), a guest's once it joins with an Internet party code, again every <see cref="RefreshMs"/>; each
/// goes to the game as "relay_token" through its command queue, with the relay's address resolved to IPv4 (the game takes
/// no names). Only while the player's relay option is on (<see cref="RelayOption"/>: the run's BB_PARTY_SERVER_RELAY); the
/// Worker answering "no relay" costs one call per <see cref="RefreshMs"/>. Never logs the token.</summary>
public sealed class RelayTokens : IAsyncDisposable
{
    public static int RefreshMs { get; set; } = 8 * 60_000;
    public static int RetryMs { get; set; } = 30_000;
    public static int NotOwnerRetryMs { get; set; } = 10_000;  // the host's hello is not posted yet
    /// <summary>Tests: the relay name's IPv4 address (default: DNS).</summary>
    public static Func<string, CancellationToken, Task<IPAddress?>> Resolve { get; set; } = ResolveDnsAsync;
    /// <summary>One line per change of what this run got ("no relay", "relay token handed to the game", failures).</summary>
    public static event Action<string>? Noted;

    private readonly OnlineClient _client;
    private readonly byte[] _mbox;
    private readonly bool _host;
    private readonly string _userDir;
    private readonly CancellationTokenSource _stop = new();
    private Task? _loop;
    private string _last = "";

    public RelayTokens(OnlineClient client, byte[] mbox, bool host, string userDir)
    {
        _client = client;
        _mbox = mbox.ToArray();
        _host = host;
        _userDir = userDir;
    }

    /// <summary>Tokens handed to the game so far (tests, the log).</summary>
    public int Handed { get; private set; }

    public void Start() => _loop ??= Task.Run(LoopAsync);

    private async Task LoopAsync()
    {
        while (!_stop.IsCancellationRequested)
        {
            int wait;
            try { wait = await OnceAsync(_stop.Token).ConfigureAwait(false); }
            catch (OperationCanceledException) when (_stop.IsCancellationRequested) { return; }
            catch (Exception e)
            {
                OnlineFaults.Note("relay token", e);
                wait = RetryMs;
            }
            try { await Task.Delay(wait, _stop.Token).ConfigureAwait(false); }
            catch (OperationCanceledException) { return; }
        }
    }

    /// <summary>One request; returns the wait before the next.</summary>
    public async Task<int> OnceAsync(CancellationToken cancel)
    {
        var answer = _host
            ? await _client.OwnerAsync("/v1/relay/host", _mbox, null, cancel).ConfigureAwait(false)
            : await _client.PostAsync("/v1/relay/guest", new JsonObject { ["mbox"] = B64u.Encode(_mbox) }, cancel).ConfigureAwait(false);
        if (!answer.Ok)
        {
            Note($"relay token: not granted ({answer.Error ?? answer.Status.ToString(System.Globalization.CultureInfo.InvariantCulture)})");
            return answer.Error == "not_owner" ? NotOwnerRetryMs : RetryMs;
        }
        if (RelayGrant.Parse(answer.Body!) is not { } grant)
        {
            Note("relay token: the server has no relay of last resort now");
            return RefreshMs;
        }
        foreach (var a in grant.Addrs)
        {
            if (RelayGrant.SplitAddr(a) is not { } hp) continue;
            if (await Resolve(hp.Host, cancel).ConfigureAwait(false) is not { } ip) continue;
            GameCommandQueue.For(_userDir).Enqueue(Command(grant.Token, $"{ip}:{hp.Port}"), this);
            Handed++;
            Note("relay token: handed to the game");
            return RefreshMs;
        }
        Note("relay token: the relay's name did not resolve");
        return RetryMs;
    }

    private void Note(string line)
    {
        if (line == _last) return;
        _last = line;
        Noted?.Invoke((_host ? "host " : "guest ") + line);
    }

    /// <summary>{"action":"relay_token","token","addr"} (the game: seamless_launcher.cpp, party/online_relay.h).</summary>
    public static byte[] Command(string token, string addr) =>
        Encoding.UTF8.GetBytes(new JsonObject { ["action"] = "relay_token", ["token"] = token, ["addr"] = addr }.ToJsonString());

    private static async Task<IPAddress?> ResolveDnsAsync(string host, CancellationToken cancel)
    {
        if (IPAddress.TryParse(host, out var literal)) return literal.AddressFamily == AddressFamily.InterNetwork ? literal : null;
        try
        {
            var all = await Dns.GetHostAddressesAsync(host, AddressFamily.InterNetwork, cancel).ConfigureAwait(false);
            return all.FirstOrDefault();
        }
        catch (SocketException) { return null; }
    }

    public async ValueTask DisposeAsync()
    {
        _stop.Cancel();
        if (_loop != null)
        {
            try { await _loop.ConfigureAwait(false); }
            catch (OperationCanceledException) { }
        }
        _stop.Dispose();
    }
}

/// <summary>What the relay of last resort does for the running game, from its party_status.json (path, relay, relay_guests),
/// in one plain line for the launcher's log: a guest connected through it or failed with it; a host with guests through it
/// or not on it. Null: nothing worth a line (not tried, not needed, off).</summary>
public sealed record RelayLine(string Kind, int Guests = 0)
{
    public const string GuestRelayed = "guest_relayed", GuestFailed = "guest_failed", HostGuests = "host_guests", HostFailed = "host_failed";

    public static RelayLine? From(SeamlessSession.Status s) => s.role switch
    {
        "guest" when s.path == "relay" => new(GuestRelayed),
        "guest" when s.relay == "failed" => new(GuestFailed),
        "host" when s.relay_guests > 0 => new(HostGuests, s.relay_guests),
        "host" when s.relay == "failed" => new(HostFailed),
        _ => null,
    };
}
