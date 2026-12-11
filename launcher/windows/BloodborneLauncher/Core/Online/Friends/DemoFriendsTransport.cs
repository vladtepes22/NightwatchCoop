using System.Security.Cryptography;
using System.Text;

namespace BloodborneLauncher.Core.Online.Friends;

/// <summary>
/// A friends transport with no server (BB_FRIENDS_DEMO=1, and the renders): a fixed set of invented friends in every state
/// (hosting with area / players / NG, a party on the VPN route, Nocturne, a randomized world, a party not open to friends,
/// another version, in a party, in the launcher, playing alone, offline), a pending incoming request and an outgoing one,
/// and one scripted invite about 10 s after it connects. Names and places are made up; the party codes point at made-up
/// addresses (the demo's Join only says what it would do: see FriendsController).
/// </summary>
public sealed class DemoFriendsTransport : IFriendsTransport
{
    public const string Variable = "BB_FRIENDS_DEMO";

    public static bool Enabled => Environment.GetEnvironmentVariable(Variable) == "1";

    private readonly string _ownBuild;
    private readonly List<FriendIdentity> _friends = new();
    private readonly List<FriendIdentity> _incoming = new();
    private readonly List<FriendIdentity> _outgoing = new();
    private readonly List<string> _blocked = new();
    private readonly Dictionary<string, FriendStatus> _statuses = new(StringComparer.Ordinal);
    private readonly TimeSpan _inviteAfter;
    private CancellationTokenSource? _run;

    public DemoFriendsTransport(string ownBuildPrefix, TimeSpan? inviteAfter = null)
    {
        _ownBuild = ownBuildPrefix + "demo";
        _inviteAfter = inviteAfter ?? TimeSpan.FromSeconds(10);
        var (ownId, ownCode) = Fake("me");
        OwnKeyId = ownId;
        OwnCode = ownCode;
        Seed();
    }

    public string OwnCode { get; }
    public string OwnKeyId { get; }
    public bool Connected { get; private set; }

    public event Action<string, FriendStatus>? StatusReceived;
    public event Action<string>? FriendOffline;
    public event Action<string, Invite>? InviteReceived;
    public event Action? FriendsChanged;
    public event Action<bool>? ConnectionChanged;
    public event Action<int>? SocketsChanged;
    public event Action<int?>? OnlinePlayersChanged;
    /// <summary>The number the demo reports as the players online (tests and renders check it).</summary>
    public const int DemoOnlinePlayers = 42;
    public int? OnlinePlayers { get; private set; }

    private void SetOnline(int? n)
    {
        if (OnlinePlayers == n) return;
        OnlinePlayers = n;
        OnlinePlayersChanged?.Invoke(n);
    }

    /// <summary>A made-up identity: key id and friend code from a hash of the name (no real key behind it).</summary>
    public static (string KeyId, string Code) Fake(string name)
    {
        var pub = new byte[65];
        pub[0] = 4;
        SHA256.HashData(Encoding.UTF8.GetBytes("nightwatch-demo/" + name)).CopyTo(pub, 1);
        return (FriendCrypto.Hex(OnlineCrypto.KeyId(pub)), OnlineCrypto.FriendCode(pub));
    }

    private static FriendIdentity Who(string name)
    {
        var (id, code) = Fake(name);
        return new FriendIdentity(id, code, name);
    }

    /// <summary>A made-up Internet party code (address built from numbers, port 9307 + n).</summary>
    public static string DemoCode(int n, bool password) =>
        GuestCodes.EncodeParty(new PartyCodeInfo(false, password, false, new byte[] { 11, 0, (byte)n, 7 }, 9307 + n,
            password ? new byte[] { 1, 2, 3, (byte)n } : new byte[] { 1, 2, 3, 4, 5, (byte)n }, null));

    /// <summary>Renders only: two friends with names of the full 24 elements.</summary>
    public static bool LongNames { get; set; }

    private void Seed()
    {
        var t = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds();
        void Friend(string name, FriendStatus? status)
        {
            var who = Who(name);
            _friends.Add(who);
            if (status != null) _statuses[who.KeyId] = status with { T = t, Seq = 1, Name = name };
        }
        FriendStatus Hosting(string area, int players, int max, int ng, int n) => new()
        {
            State = FriendState.Hosting, Area = area, Players = players, Max = max, Ng = ng, Build = _ownBuild,
            Code = DemoCode(n, false), Route = PartyRoute.Direct,
        };
        var world = WorldCode.Encode(424242, WorldCode.Defaults()) ?? "";
        Friend("Ashwyn", Hosting("Old Town", 2, 4, 1, 1));
        Friend("Corvane", Hosting("Lower Market", 1, 3, 0, 2) with { Route = PartyRoute.Vpn, Code = TunnelCode(2) });
        Friend("Mireth", Hosting("Harbor Gate", 2, 3, 2, 3) with { Mods = "nocturne@1.2" });
        Friend("Tobin", Hosting("Chapel Ruins", 1, 4, 0, 4) with { World = world });
        Friend("Pell", Hosting("Quiet Hollow", 3, 4, 0, 5) with { Code = "", Password = "" });
        Friend("Varro", Hosting("Bridge Ward", 1, 3, 0, 6) with { Build = "nightwatch-coop-0.0.1-" });
        Friend("Brannoch", new FriendStatus { State = FriendState.InParty, Host = "Ashwyn" });
        Friend("Sefa", new FriendStatus { State = FriendState.Launcher });
        Friend("Odric", new FriendStatus { State = FriendState.Alone, Area = "Old Town" });
        if (LongNames)  // renders: the longest names a row has to fit beside the tag, the markers and the Join button
        {
            Friend("Maximilian the Unbroken VI", Hosting("Cathedral Ward", 2, 4, 1, 7) with { World = world });
            Friend("Ottoline of the Long Name", Hosting("Old Town", 1, 4, 0, 8) with { Mods = "nocturne@1.2" });
        }
        Friend("Wrenna", null);
        Friend("Garrick", null);
        Friend("Linnet", null);
        _incoming.Add(Who("Quillan"));
        _outgoing.Add(Who("Dovemere"));
    }

    /// <summary>A made-up VPN address code (inside the tunnel range, which no one outside the VPN can reach).</summary>
    private static string TunnelCode(int n) => NetworkRoute.HostAddress(NetworkRoute.Text((10u << 24) | (8u << 16) | (1u << 8) | (uint)(10 + n)), 9307);

    /// <summary>The demo's statuses, for the renders (no socket needed).</summary>
    public IReadOnlyDictionary<string, FriendStatus> Statuses => _statuses;

    public void Start()
    {
        if (_run != null) return;
        _run = new CancellationTokenSource();
        var token = _run.Token;
        _ = Task.Run(async () =>
        {
            await Task.Delay(300, token);
            Connected = true;
            ConnectionChanged?.Invoke(true);
            SocketsChanged?.Invoke(1);
            SetOnline(DemoOnlinePlayers);
            await Task.Delay(200, token);
            foreach (var (id, status) in _statuses) StatusReceived?.Invoke(id, status);
            await Task.Delay(_inviteAfter, token);
            var ashwyn = _friends[0];
            if (_statuses.TryGetValue(ashwyn.KeyId, out var party))
                InviteReceived?.Invoke(ashwyn.KeyId, Invite.Create(party, DateTimeOffset.UtcNow.ToUnixTimeMilliseconds()));
        }, token);
    }

    /// <summary>The renders: connected and every status delivered at once, on the calling thread.</summary>
    internal void Replay()
    {
        Connected = true;
        ConnectionChanged?.Invoke(true);
        SetOnline(DemoOnlinePlayers);
        foreach (var (id, status) in _statuses) StatusReceived?.Invoke(id, status);
    }

    /// <summary>The renders: the scripted invite now.</summary>
    internal Invite InviteNow(string name, Func<FriendStatus, FriendStatus>? change = null)
    {
        var who = _friends.First(f => f.Name == name);
        var party = _statuses[who.KeyId];
        var invite = Invite.Create(change?.Invoke(party) ?? party, DateTimeOffset.UtcNow.ToUnixTimeMilliseconds());
        InviteReceived?.Invoke(who.KeyId, invite);
        return invite;
    }

    public void Stop()
    {
        _run?.Cancel();
        _run = null;
        SetOnline(null);
        if (Connected) { Connected = false; ConnectionChanged?.Invoke(false); }
    }

    public void Dispose() => Stop();

    public Task RegisterAsync(CancellationToken ct = default) => Task.CompletedTask;

    public Task<FriendIdentity> LookupAsync(string friendCode, CancellationToken ct = default)
    {
        if (OnlineCrypto.ParseFriendCode(friendCode) is not { } code) throw new FriendsException("bad_code");
        var (id, _) = Fake(code);
        // Any well-formed code "exists" in the demo, under a made-up key: shown as a new pending request.
        return Task.FromResult(new FriendIdentity(id, code, ""));
    }

    public Task<FriendListSnapshot> ListAsync(CancellationToken ct = default) =>
        Task.FromResult(new FriendListSnapshot(_friends.ToList(), _incoming.ToList(), _outgoing.ToList(), _blocked.ToList()));

    public Task<bool> RequestAsync(FriendIdentity to, string myName, CancellationToken ct = default)
    {
        if (to.KeyId == OwnKeyId) throw new FriendsException("self");
        if (_blocked.Contains(to.KeyId)) throw new FriendsException("you_blocked");
        if (_friends.Count >= FriendLimits.MaxFriends) throw new FriendsException("friend_cap");
        if (!_outgoing.Any(o => o.KeyId == to.KeyId)) _outgoing.Add(to);
        return Task.FromResult(false);
    }

    public Task AcceptAsync(FriendIdentity from, string myName, CancellationToken ct = default)
    {
        if (_incoming.RemoveAll(r => r.KeyId == from.KeyId) == 0) throw new FriendsException("no_request");
        if (_friends.Count >= FriendLimits.MaxFriends) throw new FriendsException("friend_cap");
        _friends.Add(from);
        var status = new FriendStatus { State = FriendState.Launcher, Name = from.Name, T = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds(), Seq = 1 };
        _statuses[from.KeyId] = status;
        _ = Task.Run(async () => { await Task.Delay(400); StatusReceived?.Invoke(from.KeyId, status); });
        return Task.CompletedTask;
    }

    public Task<IReadOnlyList<string>> SendNotesAsync(IReadOnlyList<string> keyIds, string myName, CancellationToken ct = default) =>
        Task.FromResult(keyIds);

    public Task DeclineAsync(string keyId, CancellationToken ct = default)
    {
        _incoming.RemoveAll(r => r.KeyId == keyId);
        return Task.CompletedTask;
    }

    public Task RemoveAsync(string keyId, CancellationToken ct = default)
    {
        _friends.RemoveAll(f => f.KeyId == keyId);
        _statuses.Remove(keyId);
        // As the Worker does: the removed pair goes offline for each other and both lists changed.
        FriendOffline?.Invoke(keyId);
        FriendsChanged?.Invoke();
        return Task.CompletedTask;
    }

    public Task BlockAsync(string keyId, CancellationToken ct = default)
    {
        _friends.RemoveAll(f => f.KeyId == keyId);
        _incoming.RemoveAll(r => r.KeyId == keyId);
        _outgoing.RemoveAll(r => r.KeyId == keyId);
        _statuses.Remove(keyId);
        if (!_blocked.Contains(keyId)) _blocked.Add(keyId);
        return Task.CompletedTask;
    }

    public Task UnblockAsync(string keyId, CancellationToken ct = default)
    {
        _blocked.Remove(keyId);
        return Task.CompletedTask;
    }

    public Task PublishStatusAsync(FriendStatus status, CancellationToken ct = default) => Task.CompletedTask;
    public Task PublishHiddenAsync(CancellationToken ct = default) => Task.CompletedTask;
    public Task SendInviteAsync(string keyId, Invite invite, CancellationToken ct = default) => Task.CompletedTask;
}
