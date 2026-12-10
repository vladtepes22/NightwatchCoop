using System.Net;
using System.Security.Cryptography;
using System.Text.Json.Nodes;

namespace BloodborneLauncher.Core.Online.Lobby;

/// <summary>An in-memory stand-in for the Worker's lobby (PROTOCOL.md 3.4 and its caps), for the demo and the tests: rows
/// live while their socket is connected (1 per identity, 2 per address, 500 in all), asks and gate messages are forwarded
/// between sockets with the Worker's caps (asks 10 / h per guest, 20 / h per address, 60 / h per host; gate messages 10 / h per
/// guest per party, friends-security.md 4 G; 60 s per ask). It never opens a blob. Frames are delivered synchronously.</summary>
public sealed class LobbyHub
{
    public const int RowsPerAddress = 2, MaxRowsTotal = 500, AsksPerGuest = 10, AsksPerAddress = 20, AsksPerHost = 60,
        GatePerGuestAndParty = 10, AskLifeMs = 60_000;

    private readonly LobbyClock _clock;
    private readonly object _lock = new();
    private readonly Dictionary<Socket, (JsonObject Row, string RowId, long Since)> _rows = new();
    private readonly Dictionary<string, (Socket Guest, Socket Host, long Since)> _asks = new(StringComparer.Ordinal);
    private readonly Dictionary<string, Queue<long>> _counts = new(StringComparer.Ordinal);

    public int ListReads { get; private set; }

    public LobbyHub(LobbyClock? clock = null) => _clock = clock ?? LobbyClock.Real;

    public Socket Connect(OnlineIdentity identity, string address) => new(this, identity, address);

    public sealed class Socket : ILobbyTransport
    {
        private readonly LobbyHub _hub;
        internal readonly OnlineIdentity Identity;
        internal readonly string Address;
        public bool Connected { get; private set; } = true;
        public event Action? Ready;
        public event Action<string>? FrameReceived;

        internal Socket(LobbyHub hub, OnlineIdentity identity, string address)
        {
            _hub = hub;
            Identity = identity;
            Address = address;
        }

        public Task<string?> FetchListAsync(CancellationToken cancel) => Task.FromResult<string?>(Connected ? _hub.List() : null);

        public Task<bool> SendAsync(string frame, CancellationToken cancel)
        {
            if (!Connected) return Task.FromResult(false);
            _hub.Handle(this, frame);
            return Task.FromResult(true);
        }

        internal void Deliver(string frame) => FrameReceived?.Invoke(frame);

        /// <summary>The socket closes: its row goes, its asks end ("gone" to the other side).</summary>
        public void Close()
        {
            Connected = false;
            _hub.Closed(this);
        }

        /// <summary>The Worker restarted: rows and asks are gone, every socket hears <c>resync</c>.</summary>
        public void Resync() => Ready?.Invoke();
    }

    private bool Count(string key, int cap, long now)
    {
        if (!_counts.TryGetValue(key, out var queue)) _counts[key] = queue = new Queue<long>();
        while (queue.Count > 0 && queue.Peek() <= now - 3_600_000) queue.Dequeue();
        if (queue.Count >= cap) return false;
        queue.Enqueue(now);
        return true;
    }

    private string List()
    {
        lock (_lock)
        {
            ListReads++;
            var rows = new JsonArray(_rows.Values.OrderBy(r => r.Since).Select(r => (JsonNode)r.Row.DeepClone()).ToArray());
            return new JsonObject { ["rows"] = rows, ["server_ms"] = _clock.NowMs }.ToJsonString();
        }
    }

    private static string Frame(params (string Key, JsonNode? Value)[] fields)
    {
        var frame = new JsonObject();
        foreach (var (key, value) in fields) frame[key] = value;
        return frame.ToJsonString();
    }

    private void Handle(Socket from, string text)
    {
        var out_ = new List<(Socket To, string Frame)>();
        lock (_lock)
        {
            var now = _clock.NowMs;
            foreach (var (id, ask) in _asks.Where(a => a.Value.Since + AskLifeMs < now).ToList())
            {
                _asks.Remove(id);
                out_.Add((ask.Guest, Frame(("type", "ask_end"), ("ask", id), ("code", "expired"))));
                out_.Add((ask.Host, Frame(("type", "ask_end"), ("ask", id), ("code", "expired"))));
            }
            if (StrictJson.Parse(text, 16384) is not { } frame) return;
            var type = frame.Str("type") ?? "";
            string Error(string code) => Frame(("type", "error"), ("code", code), ("ref", type));
            var askId = frame.Str("ask");
            switch (type)
            {
                case "lobby_set":
                {
                    if (frame.Raw("row") is not { ValueKind: System.Text.Json.JsonValueKind.Object } raw || JsonNode.Parse(raw.GetRawText()) is not JsonObject row)
                    {
                        out_.Add((from, Error("bad_field")));
                        break;
                    }
                    var since = _rows.TryGetValue(from, out var old) ? old.Since : now;
                    var pub = (JsonObject)row.DeepClone();
                    pub["host"] = B64u.Encode(from.Identity.KeyId);
                    pub["sign_pub"] = B64u.Encode(from.Identity.SignPub);
                    pub["tail"] = from.Identity.FriendCode[^4..];
                    pub["since"] = since;
                    if (StrictJson.Parse(pub.ToJsonString(), LobbyRows.MaxRowBytes) is not { } check || LobbyRows.ParsePublic(check) is not { } parsed)
                    {
                        out_.Add((from, Error("bad_field")));
                        break;
                    }
                    if (_rows.Any(r => r.Key != from && r.Value.RowId == parsed.Key)) { out_.Add((from, Error("row_taken"))); break; }
                    if (!_rows.ContainsKey(from))
                    {
                        if (_rows.Keys.Count(s => s.Address == from.Address) >= RowsPerAddress) { out_.Add((from, Error("lobby_ip_limit"))); break; }
                        if (_rows.Count >= MaxRowsTotal) { out_.Add((from, Error("lobby_full"))); break; }
                    }
                    // one row per identity: another socket of the same identity loses its row
                    foreach (var other in _rows.Keys.Where(s => s != from && OnlineCrypto.Same(s.Identity.KeyId, from.Identity.KeyId)).ToList()) _rows.Remove(other);
                    pub["mods"] = NameRules.CleanLabel(row["mods"]?.GetValue<string>());
                    _rows[from] = (pub, parsed.Key, since);
                    out_.Add((from, Frame(("type", "lobby_ok"), ("row_id", parsed.Key))));
                    break;
                }
                case "lobby_clear":
                    _rows.Remove(from);
                    out_.Add((from, Frame(("type", "lobby_ok"), ("row_id", null))));
                    break;
                case "ask":
                {
                    if (askId == null || B64u.Decode(askId, 16) == null || frame.Str("row") is not { } rowId || frame.Str("blob") is not { } blob) break;
                    var host = _rows.FirstOrDefault(r => r.Value.RowId == rowId).Key;
                    string? end = host == null ? "no_row" : host == from || OnlineCrypto.Same(host.Identity.KeyId, from.Identity.KeyId) ? "own_row"
                        : _asks.ContainsKey(askId) ? "ask_taken"
                        : !Count("g:" + B64u.Encode(from.Identity.KeyId), AsksPerGuest, now) || !Count("a:" + from.Address, AsksPerAddress, now) ||
                          !Count("h:" + B64u.Encode(host.Identity.KeyId), AsksPerHost, now) ? "ask_limit" : null;
                    if (end != null) { out_.Add((from, Frame(("type", "ask_end"), ("ask", askId), ("code", end)))); break; }
                    _asks[askId] = (from, host!, now);
                    out_.Add((host!, Frame(("type", "ask"), ("ask", askId), ("row", rowId), ("from", B64u.Encode(from.Identity.KeyId)),
                        ("sign_pub", B64u.Encode(from.Identity.SignPub)), ("blob", blob))));
                    break;
                }
                case "ask_msg":
                {
                    if (askId == null || !_asks.TryGetValue(askId, out var ask) || ask.Guest != from || frame.Str("blob") is not { } blob)
                    {
                        if (askId != null) out_.Add((from, Frame(("type", "ask_end"), ("ask", askId), ("code", "no_ask"))));
                        break;
                    }
                    if (!Count("m:" + B64u.Encode(from.Identity.KeyId) + "." + B64u.Encode(ask.Host.Identity.KeyId), GatePerGuestAndParty, now))
                    {
                        _asks.Remove(askId);
                        out_.Add((from, Frame(("type", "ask_end"), ("ask", askId), ("code", "gate_limit"))));
                        out_.Add((ask.Host, Frame(("type", "ask_end"), ("ask", askId), ("code", "gate_limit"))));
                        break;
                    }
                    out_.Add((ask.Host, Frame(("type", "ask_msg"), ("ask", askId), ("blob", blob))));
                    break;
                }
                case "ask_reply":
                {
                    if (askId == null || !_asks.TryGetValue(askId, out var ask) || ask.Host != from || frame.Str("blob") is not { } blob) break;
                    var end = frame.Bool("end") == true;
                    if (end) _asks.Remove(askId);
                    out_.Add((ask.Guest, Frame(("type", "ask_reply"), ("ask", askId), ("blob", blob), ("end", end))));  // as the Worker: end always
                    break;
                }
                case "ask_end":
                {
                    if (askId == null || !_asks.TryGetValue(askId, out var ask) || (ask.Guest != from && ask.Host != from)) break;
                    _asks.Remove(askId);
                    out_.Add((ask.Guest == from ? ask.Host : ask.Guest, Frame(("type", "ask_end"), ("ask", askId), ("code", "closed"))));
                    break;
                }
            }
        }
        foreach (var (to, frame) in out_) to.Deliver(frame);
    }

    private void Closed(Socket socket)
    {
        var out_ = new List<(Socket, string)>();
        lock (_lock)
        {
            _rows.Remove(socket);
            foreach (var (id, ask) in _asks.Where(a => a.Value.Guest == socket || a.Value.Host == socket).ToList())
            {
                _asks.Remove(id);
                out_.Add((ask.Guest == socket ? ask.Host : ask.Guest, Frame(("type", "ask_end"), ("ask", id), ("code", "gone"))));
            }
        }
        foreach (var (to, frame) in out_) to.Deliver(frame);
    }
}

/// <summary><c>BB_LOBBY_DEMO=1</c>: the Join page's public list filled with twelve invented parties that cover every kind of
/// row (Internet / VPN, password, full, randomized, Nocturne, other mods, another version, NG levels), each answered by a real
/// <see cref="LobbyHost"/> on an in-memory <see cref="LobbyHub"/>, so Join, the password gate and its refusals work end to
/// end. Every passworded demo party's password is "demo". Codes carry made-up addresses (random public ones for Internet
/// rows, tunnel ones for VPN rows); the page never starts a game from a demo row.</summary>
public sealed class DemoLobbyTransport : ILobbyTransport
{
    public const string Password = "demo";
    private readonly LobbyHub.Socket _socket;
    public LobbyHub Hub { get; }
    public OnlineIdentity Guest { get; }
    public IReadOnlyList<LobbyHost> Hosts { get; }

    private DemoLobbyTransport(LobbyHub hub, LobbyHub.Socket socket, OnlineIdentity guest, IReadOnlyList<LobbyHost> hosts)
    {
        Hub = hub;
        _socket = socket;
        Guest = guest;
        Hosts = hosts;
    }

    public bool Connected => _socket.Connected;
    public event Action? Ready { add => _socket.Ready += value; remove => _socket.Ready -= value; }
    public event Action<string>? FrameReceived { add => _socket.FrameReceived += value; remove => _socket.FrameReceived -= value; }
    public Task<string?> FetchListAsync(CancellationToken cancel) => _socket.FetchListAsync(cancel);
    public Task<bool> SendAsync(string frame, CancellationToken cancel) => _socket.SendAsync(frame, cancel);

    /// <summary>Invented area names for the demo rows (the launcher has none of its own).</summary>
    public static readonly IReadOnlyDictionary<uint, string> Areas = new Dictionary<uint, string>
    {
        [0x0101] = "Old Town", [0x0102] = "Lantern Square", [0x0103] = "Upper Cathedral Steps", [0x0104] = "Forbidden Grove",
        [0x0105] = "Moonlit Lake", [0x0106] = "Clocktower Ward",
    };

    public static DemoLobbyTransport Create(string? prefix = null)
    {
        var hub = new LobbyHub();
        var build = (prefix ?? PartyDiscovery.BuildPrefix(Updater.ReleaseVersion())) + "demo";
        const string Old = "nightwatch-coop-0.2.9-demo";
        var world = "rando1:demo+w:0a1b2c3d";
        var rows = new (string Name, LobbyRoute Route, bool Pw, int Players, int Max, string Build, string Mods, string? World, int[] Rules, uint Area, int Phase, int Ng)[]
        {
            ("Ashen_Hunter", LobbyRoute.Internet, false, 1, 4, build, "", null, new[] { 1, 2, 3, 5 }, 0x0101, 1, 0),
            ("Moonside", LobbyRoute.Internet, true, 2, 4, build, "", null, new[] { 1, 3 }, 0x0102, 3, 1),
            ("Grove_Watch", LobbyRoute.Vpn, false, 1, 3, build, "", null, new[] { 1, 2, 3, 4, 5 }, 0x0104, 2, 0),
            ("Lamplighter", LobbyRoute.Vpn, true, 3, 4, build, "nocturne@1.3", null, new[] { 1, 5, 6 }, 0x0103, 3, 2),
            ("FullHouse", LobbyRoute.Internet, false, 4, 4, build, "", null, new[] { 1, 2 }, 0x0106, 1, 0),
            ("Rando_Run", LobbyRoute.Internet, false, 1, 3, build, "", world, new[] { 1, 2, 3, 5 }, 0, 0, 0),
            ("Nocturne_Night", LobbyRoute.Internet, false, 2, 6, build, "nocturne@1.3", null, new[] { 1, 3, 5 }, 0x0105, 4, 3),
            ("ModdedPals", LobbyRoute.Internet, false, 1, 4, build, "mods:3f9a12c0", null, new[] { 1 }, 0, 0, 0),
            ("OldTimer", LobbyRoute.Internet, false, 1, 4, Old, "", null, new[] { 1, 2, 3, 5 }, 0x0101, 1, 0),
            ("Deep_NG7", LobbyRoute.Internet, true, 1, 2, build, "", null, new[] { 1, 2, 3, 5, 7 }, 0x0103, 3, 7),
            ("RandoLocked", LobbyRoute.Vpn, true, 2, 4, build, "nocturne@1.3", "nocturne@1.3+" + world, new[] { 1, 3, 5 }, 0, 0, 1),
            ("NG_Plus_Two", LobbyRoute.Internet, false, 2, 3, build, "", null, new[] { 1, 2, 3, 5 }, 0x0105, 2, 2),
        };
        var hosts = new List<LobbyHost>();
        var addresses = 0;
        foreach (var row in rows)
        {
            var identity = OnlineIdentity.New();
            var socket = hub.Connect(identity, "demo-address-" + addresses++ / 2);  // two hosts per address, as the cap allows
            var host = new LobbyHost(socket, identity);
            var code = row.Route == LobbyRoute.Vpn
                ? PartyCodes.Encode(false, row.Pw, new byte[] { 10, 8, 0, (byte)(2 + hosts.Count) }, GuestCodes.DefaultPort, RandomNumberGenerator.GetBytes(6))
                : PartyCodes.Encode(false, row.Pw, RandomPublic(), GuestCodes.DefaultPort, RandomNumberGenerator.GetBytes(6));
            var offer = new LobbyOffer(row.Route, code, row.Pw ? Password : "", row.World, row.Players, row.Max, row.Build, row.Mods, row.Name,
                row.Rules, row.Area, row.Phase, row.Ng);
            // off the UI thread: the passworded rows derive their gate key, and nothing may wait on the UI's context
            Task.Run(() => host.UpdateAsync(offer)).GetAwaiter().GetResult();
            hosts.Add(host);
        }
        LobbyText.AreaNames = Areas;
        var guest = OnlineIdentity.New();
        return new DemoLobbyTransport(hub, hub.Connect(guest, "demo-guest"), guest, hosts);
    }

    /// <summary>A random address the Internet rules accept (no fixed address anywhere in the demo).</summary>
    internal static byte[] RandomPublic()
    {
        while (true)
        {
            var bytes = RandomNumberGenerator.GetBytes(4);
            if (EndpointRules.IsPublicUnicast(new IPAddress(bytes))) return bytes;
        }
    }
}
