using System.IO;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text.Json;

namespace BloodborneLauncher.Core;

/// <summary>What this PC remembers about one network: the last Host check and whether a join failed here without the VPN
/// (set by the failed-join flow, friends.md F). Kept only in the launcher's config dir; never sent anywhere.</summary>
public sealed record NetworkRecord
{
    /// <summary>The last check's <see cref="NatKind"/> name ("" before the first).</summary>
    public string Kind { get; init; } = "";
    /// <summary>The last check's <see cref="UpnpState"/> name ("" when UPnP was not checked).</summary>
    public string Upnp { get; init; } = "";
    public DateTime? Checked { get; init; }
    /// <summary>The hosting game's own measurement here (party_status.json "reach": open / cone / hard / blocked; "" before
    /// the first) and when it was last seen: the check follows it while it is recent (<see cref="HostCheck.Follow"/>).</summary>
    public string Game { get; init; } = "";
    public DateTime? GameAt { get; init; }
    /// <summary>A friend could not reach this PC's party here (or this guest failed with two hosts): the next Host asks.</summary>
    public bool FailedJoin { get; init; }
    public DateTime? FailedAt { get; init; }
    /// <summary>Hosts a join failed with here (salted hashes of their key ids, Online.Move.FailedHosts): a guest marks its own
    /// network only from two hosts on.</summary>
    public Dictionary<string, DateTime>? FailedHosts { get; init; }

    /// <summary>The mark as it stands now: set, and not older than <see cref="Online.Move.NetworkMark.Life"/> (7 days).</summary>
    public bool FailedNow(DateTime now) => Online.Move.NetworkMark.Active(FailedJoin, FailedAt, now);
}

/// <summary>The per-network records (networks.json in the config dir, so a second launcher with BB_LAUNCHER_CONFIG_DIR
/// keeps its own). A network is its default gateway's MAC address, hashed with a random salt made once per config dir:
/// the file holds no MAC, no address and nothing that matches another PC's file.</summary>
public sealed class NetworkBook
{
    public const string FileName = "networks.json";
    private const int MaxNetworks = 64;

    private sealed class Stored
    {
        public string Salt { get; set; } = "";
        public Dictionary<string, NetworkRecord> Networks { get; set; } = new();
    }

    private static readonly JsonSerializerOptions Json = new() { WriteIndented = true, PropertyNamingPolicy = JsonNamingPolicy.CamelCase };
    private readonly string _path;
    private readonly byte[] _salt;
    private readonly Dictionary<string, NetworkRecord> _networks;

    private NetworkBook(string path, byte[] salt, Dictionary<string, NetworkRecord> networks)
    {
        _path = path; _salt = salt; _networks = networks;
    }

    /// <summary>The book of <paramref name="configDir"/>; a missing or damaged file starts a new one (and a new salt, saved
    /// at once so the keys stay the same from now on).</summary>
    public static NetworkBook Load(string configDir)
    {
        var path = Path.Combine(configDir, FileName);
        Stored? stored = null;
        try { if (File.Exists(path)) stored = JsonSerializer.Deserialize<Stored>(File.ReadAllText(path), Json); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException or NotSupportedException) { }
        byte[]? salt = null;
        try { if (stored?.Salt is { Length: > 0 } text) salt = Convert.FromBase64String(text); }
        catch (FormatException) { }
        if (salt is { Length: 32 } && stored != null)
            return new NetworkBook(path, salt, stored.Networks.Where(n => n.Key.Length == 32 && n.Value != null)
                .ToDictionary(n => n.Key, n => n.Value));
        var book = new NetworkBook(path, RandomNumberGenerator.GetBytes(32), new Dictionary<string, NetworkRecord>());
        book.Save();
        return book;
    }

    /// <summary>The network's key: HMAC-SHA256 of the gateway's MAC under this install's salt, 32 hex digits.</summary>
    public string Key(ReadOnlySpan<byte> mac) => Convert.ToHexString(HMACSHA256.HashData(_salt, mac)).ToLowerInvariant()[..32];

    /// <summary>A host's entry in <see cref="NetworkRecord.FailedHosts"/>: its key id under this install's salt (16 hex digits).</summary>
    public string HostKey(ReadOnlySpan<byte> keyId)
    {
        byte[] data = [.. "nw-host"u8, .. keyId];
        return Convert.ToHexString(HMACSHA256.HashData(_salt, data)).ToLowerInvariant()[..16];
    }

    public NetworkRecord? Get(string key) => _networks.GetValueOrDefault(key);

    public void Put(string key, NetworkRecord record)
    {
        _networks[key] = record;
        // Bounded: the networks seen longest ago go first.
        static DateTime Seen(NetworkRecord r) => new[] { r.FailedAt, r.Checked, r.GameAt }.Max() ?? DateTime.MinValue;
        foreach (var old in _networks.OrderByDescending(n => Seen(n.Value))
                     .Skip(MaxNetworks).Select(n => n.Key).ToList())
            _networks.Remove(old);
    }

    public bool Save()
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(_path)!);
            var text = JsonSerializer.Serialize(new Stored { Salt = Convert.ToBase64String(_salt), Networks = _networks }, Json);
            var temp = _path + ".tmp";
            File.WriteAllText(temp, text);
            File.Move(temp, _path, overwrite: true);
            return true;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }
}

/// <summary>The network this PC is on now, and the calls the Host check and the failed-join flow use.</summary>
public static class NetworkMemory
{
    private static readonly object Lock = new();

    /// <summary>The current network's key in the launcher's config dir; null when the gateway's MAC cannot be read (a VPN as
    /// the default route, Wine without ARP, no network): then nothing is remembered.</summary>
    public static string? CurrentKey(NetworkBook book) => GatewayMac() is { } mac ? book.Key(mac) : null;

    /// <summary>Whether the current network can be told apart, and its record (null before its first check).</summary>
    public static (bool Known, NetworkRecord? Record) Current()
    {
        lock (Lock)
        {
            var book = NetworkBook.Load(Paths.ConfigDir);
            return CurrentKey(book) is { } key ? (true, book.Get(key)) : (false, null);
        }
    }

    /// <summary>Stores a check's result for the current network (the failed mark is kept).</summary>
    public static void RememberCheck(NatKind kind, UpnpState? upnp)
    {
        lock (Lock)
        {
            var book = NetworkBook.Load(Paths.ConfigDir);
            if (CurrentKey(book) is not { } key) return;
            var old = book.Get(key) ?? new NetworkRecord();
            book.Put(key, old with { Kind = kind.ToString(), Upnp = upnp?.ToString() ?? old.Upnp, Checked = DateTime.UtcNow });
            book.Save();
        }
    }

    private static (string Word, DateTime At) _gameNoted;

    /// <summary>The game's "reach" as a hosting game's status tells it (a guest's or an empty one tells nothing), or null.</summary>
    public static string? ReachOf(SeamlessSession.Status? status) =>
        status is { role: "host", reach: "open" or "cone" or "hard" or "blocked" } ? status.reach : null;

    /// <summary>Keeps the hosting game's own measurement for the current network. Called every few seconds while the game
    /// hosts: the file is written when the word changes and then every 5 minutes. Off the UI thread (ARP).</summary>
    public static void NoteGame(SeamlessSession.Status? status, DateTime now)
    {
        if (ReachOf(status) is not { } word) return;
        lock (Lock)
        {
            if (_gameNoted.Word == word && now - _gameNoted.At < TimeSpan.FromMinutes(5) && now >= _gameNoted.At) return;
            _gameNoted = (word, now);
            var book = NetworkBook.Load(Paths.ConfigDir);
            if (CurrentKey(book) is not { } key) return;
            book.Put(key, (book.Get(key) ?? new NetworkRecord()) with { Game = word, GameAt = now });
            book.Save();
        }
    }

    /// <summary>For the failed-join flow (friends.md F): a friend could not reach this PC's party on the current network
    /// (or, on a guest, it failed with two or more hosts). The next Host here asks the remembered question
    /// (<see cref="HostCheck.Question"/>). False when the network cannot be told apart. Call off the UI thread (ARP).</summary>
    public static bool MarkFailedHere() => SetFailed(true);

    /// <summary>The network worked without the VPN after all (a direct join here: friends-review T5): the mark goes, and so do
    /// the hosts a guest failed with here. False when nothing was set or the network cannot be told apart. Off the UI thread.</summary>
    public static bool ClearFailedHere()
    {
        lock (Lock)
        {
            var book = NetworkBook.Load(Paths.ConfigDir);
            if (CurrentKey(book) is not { } key || book.Get(key) is not { } old || (!old.FailedJoin && old.FailedHosts is not { Count: > 0 })) return false;
            book.Put(key, old with { FailedJoin = false, FailedAt = null, FailedHosts = null });
            return book.Save();
        }
    }

    /// <summary>A guest's join with this host failed here (friends.md F): remembered for this network, and the network is marked
    /// from the second host on (one host's failure is that host's network). True when it is marked now. Off the UI thread.</summary>
    public static bool NoteFailedHost(byte[] hostKeyId)
    {
        lock (Lock)
        {
            var book = NetworkBook.Load(Paths.ConfigDir);
            if (CurrentKey(book) is not { } key) return false;
            var old = book.Get(key) ?? new NetworkRecord();
            var hosts = Online.Move.FailedHosts.Add(old.FailedHosts, book.HostKey(hostKeyId), DateTime.UtcNow);
            var mark = Online.Move.FailedHosts.ShouldMark(hosts);
            var now = DateTime.UtcNow;
            var still = old.FailedNow(now);
            book.Put(key, old with { FailedHosts = hosts, FailedJoin = still || mark, FailedAt = mark ? now : still ? old.FailedAt : null });
            return book.Save() && mark;
        }
    }

    private static bool SetFailed(bool failed)
    {
        lock (Lock)
        {
            var book = NetworkBook.Load(Paths.ConfigDir);
            if (CurrentKey(book) is not { } key) return false;
            var old = book.Get(key) ?? new NetworkRecord();
            book.Put(key, old with { FailedJoin = failed, FailedAt = failed ? DateTime.UtcNow : null });
            return book.Save();
        }
    }

    [DllImport("iphlpapi.dll", ExactSpelling = true)]
    private static extern int SendARP(uint destination, uint source, byte[] mac, ref uint length);

    [DllImport("iphlpapi.dll", ExactSpelling = true)]
    private static extern int GetBestInterface(uint destination, out uint index);

    /// <summary>The MAC address of the default route's gateway (ARP, from the cache in practice). Null when there is none.</summary>
    public static byte[]? GatewayMac()
    {
        try
        {
            if (GetBestInterface(0, out var index) != 0) return null;
            var gateway = NetworkInterface.GetAllNetworkInterfaces()
                .Where(n => n.OperationalStatus == OperationalStatus.Up && n.NetworkInterfaceType != NetworkInterfaceType.Loopback)
                .Select(n => (Nic: n, Props: n.GetIPProperties()))
                .Where(n => n.Props.GetIPv4Properties()?.Index == (int)index)
                .SelectMany(n => n.Props.GatewayAddresses.Select(g => g.Address))
                .FirstOrDefault(a => a.AddressFamily == AddressFamily.InterNetwork && !a.Equals(IPAddress.Any));
            if (gateway == null) return null;
            var mac = new byte[8];
            uint length = (uint)mac.Length;
            if (SendARP(BitConverter.ToUInt32(gateway.GetAddressBytes(), 0), 0, mac, ref length) != 0 || length != 6) return null;
            var six = mac[..6];
            return six.All(b => b == 0) || six.All(b => b == 0xFF) ? null : six;
        }
        catch (Exception e) when (e is DllNotFoundException or EntryPointNotFoundException or NetworkInformationException
                                      or InvalidOperationException or PlatformNotSupportedException) { return null; }
    }
}
