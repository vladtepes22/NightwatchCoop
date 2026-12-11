using System.Net;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace BloodborneLauncher.Core.Online.Friends;

/// <summary>What a friend is doing, as its status says (PROTOCOL 1.7). Offline is not a status: it is a closed socket, an
/// "appear offline" or no status yet.</summary>
public enum FriendState { Offline, Launcher, Alone, Hosting, InParty }

/// <summary>The route a hosted party is reached on: the Internet directly, or the Nightwatch VPN (friends.md "Open" 6: rows
/// of a party on the VPN route say "VPN"; Join connects the VPN first).</summary>
public enum PartyRoute { Direct, Vpn }

/// <summary>
/// A friend status: the plaintext of a kind 5 body (PROTOCOL 1.7), schema v1. A UTF-8 JSON object:
/// <code>
/// {"v":1,"t":ms,"id":"b64u 16 B","seq":n,"state":"launcher|alone|hosting|in_party","name":"...",
///  "area":"...","players":n,"max":n,"ng":n,"build":"...","mods":"...","world":"...","route":"direct|vpn",
///  "code":"...","password":"...","lock":true,"host":"...","hk":"b64u 16 B"}
/// </code>
/// "t", "id", "seq", "state" are always there. Hosting adds area / players / max / ng / build / mods / world / route; a
/// party open to friends (<see cref="Open"/>: always under Online, the switch under VPN / LAN) adds its party code when it
/// has no password, else "lock" (friends type the password through the lobby gate like anyone: user, 10 Dec). The password
/// itself travels only in an invite's party (<see cref="OwnStatus.BuildInvite"/>), which joins without typing it. A
/// randomized party adds its world code. In a party adds "host" (the host's name). "hk" only in a guest's invite
/// (<see cref="GuestInvites"/>): the key id of the party's host, which the invited player's join then expects instead of
/// the inviter's (review S4); "name" is then the host's name. Unknown keys are ignored (a newer launcher may add some);
/// a known key of the wrong type or out of range is dropped, never guessed. The status is never logged or written to disk.
///
/// Freshness (PROTOCOL 1.4, kinds 5 and 6): a receiver keeps a status only when its (seq, t) is newer than the last one it
/// kept from that sender (<see cref="StatusFreshness"/>); neither the 300 s age rule nor the id rule applies, because the
/// Worker hands a cached status to a friend who connects later.
/// </summary>
public sealed record FriendStatus
{
    public const int Version = 1;
    public const int MaxPlayers = 8, MaxNg = 99, MaxCode = 512, MaxPassword = 128, MaxBuild = 96;

    public long T { get; init; }
    public long Seq { get; init; }
    public FriendState State { get; init; } = FriendState.Launcher;
    /// <summary>The friend's own name (cleaned on parse); "" when it sent none.</summary>
    public string Name { get; init; } = "";
    public string Area { get; init; } = "";
    public int Players { get; init; }
    public int Max { get; init; }
    /// <summary>New Game+ cycle (0 = the first journey); -1 unknown.</summary>
    public int Ng { get; init; } = -1;
    /// <summary>The host's party build id or its version prefix ("nightwatch-coop-0.3.4-beta.4-...").</summary>
    public string Build { get; init; } = "";
    /// <summary>The host's mods label (CuratedMods.HostLabel: "nocturne@1.0", a world's label, "mods:" + hash), checked by
    /// <see cref="VpnLobby.ValidModsLabel"/>; "" none.</summary>
    public string Mods { get; init; } = "";
    /// <summary>A randomized party's canonical world code (checked by <see cref="WorldCode.Decode"/>); "" none.</summary>
    public string World { get; init; } = "";
    public PartyRoute Route { get; init; } = PartyRoute.Direct;
    /// <summary>The party code (or the VPN address on the VPN route); "" when the host does not open its party to friends.</summary>
    public string Code { get; init; } = "";
    /// <summary>The password: only in an invite's party ("" in a status).</summary>
    public string Password { get; init; } = "";
    /// <summary>Open to friends with a password: no code; Join asks the password through the host's lobby row.</summary>
    public bool Locked { get; init; }
    /// <summary>In a party: the host's name (cleaned).</summary>
    public string Host { get; init; } = "";
    /// <summary>A guest's invite only: the party host's key id (32 lowercase hex) that the invited join pins; "" in a host's
    /// own invite and in every status.</summary>
    public string HostKey { get; init; } = "";

    /// <summary>The host lets friends join: the status carries a code, or the lock of a passworded party.</summary>
    public bool Open => State == FriendState.Hosting && (Code.Length > 0 || Locked);

    public static string StateName(FriendState state) => state switch
    {
        FriendState.Launcher => "launcher",
        FriendState.Alone => "alone",
        FriendState.Hosting => "hosting",
        FriendState.InParty => "in_party",
        _ => "offline",
    };

    private static FriendState? ParseState(string? text) => text switch
    {
        "launcher" => FriendState.Launcher,
        "alone" => FriendState.Alone,
        "hosting" => FriendState.Hosting,
        "in_party" => FriendState.InParty,
        _ => null,
    };

    /// <summary>The plaintext for a status body: fixed key order, only the keys this state uses, a fresh id.</summary>
    public byte[] ToJson(byte[]? id = null)
    {
        var o = new JsonObject
        {
            ["v"] = Version,
            ["t"] = T,
            ["id"] = B64u.Encode(id ?? RandomNumberGenerator.GetBytes(OnlineCrypto.IdLength)),
            ["seq"] = Seq,
            ["state"] = StateName(State),
        };
        if (Name.Length > 0) o["name"] = Name;
        if (State == FriendState.Hosting)
        {
            if (Area.Length > 0) o["area"] = Area;
            o["players"] = Players;
            o["max"] = Max;
            if (Ng >= 0) o["ng"] = Ng;
            if (Build.Length > 0) o["build"] = Build;
            if (Mods.Length > 0) o["mods"] = Mods;
            if (World.Length > 0) o["world"] = World;
            o["route"] = Route == PartyRoute.Vpn ? "vpn" : "direct";
            if (Code.Length > 0)
            {
                o["code"] = Code;
                if (Password.Length > 0) o["password"] = Password;
                if (HostKey.Length > 0) o["hk"] = B64u.Encode(FriendCrypto.KeyIdOf(HostKey) ?? throw new ArgumentException("not a key id"));
            }
            else if (Locked) o["lock"] = true;
        }
        else if (State == FriendState.Alone && Area.Length > 0) o["area"] = Area;
        else if (State == FriendState.InParty && Host.Length > 0) o["host"] = Host;
        return JsonSerializer.SerializeToUtf8Bytes(o);
    }

    /// <summary>A status from a friend's decrypted body, or null when it is not one (not an object, no t / seq / state, a
    /// version above ours that changed the meaning). Fields are cleaned and range-checked one by one.</summary>
    public static FriendStatus? Parse(ReadOnlySpan<byte> json)
    {
        if (json.Length == 0 || json.Length > 4096) return null;
        // strict: no key twice, no unreadable string (review T4); never throws
        if (StrictJson.ParseNode(json, 4096, 4) is not { } o) return null;
        if (Int(o, "v") is { } v && v != Version) return null;
        if (Int(o, "t") is not { } t || t <= 0) return null;
        if (Int(o, "seq") is not { } seq || seq < 0) return null;
        if (ParseState(Str(o, "state")) is not { } state) return null;
        var hosting = state == FriendState.Hosting;
        var mods = hosting ? Str(o, "mods") ?? "" : "";
        if (mods.Length > 255 || mods.Any(c => c >= 0x80) || (mods.Length > 0 && !VpnLobby.ValidModsLabel(System.Text.Encoding.ASCII.GetBytes(mods)))) mods = "";
        var world = hosting && WorldCode.Decode(Str(o, "world")) is { Kind: WorldCodeKind.Ok, Canonical: { } w } ? w : "";
        var build = hosting ? Str(o, "build") ?? "" : "";
        if (build.Length > MaxBuild || build.Any(c => c is < (char)0x21 or > (char)0x7e)) build = "";
        var code = hosting ? Str(o, "code") ?? "" : "";
        if (code.Length > MaxCode || code.Any(char.IsControl)) code = "";
        var password = code.Length > 0 ? Str(o, "password") ?? "" : "";
        if (password.Length > MaxPassword || password.Any(char.IsControl)) { code = ""; password = ""; }
        // a guest's invite: the host key it names, strictly; a bad one takes the code with it (never the inviter's key instead)
        var hostKey = "";
        if (code.Length > 0 && o.ContainsKey("hk"))
        {
            if (StrictJson.NodeStr(o["hk"]) is { } hk && B64u.Decode(hk, OnlineCrypto.KeyIdLength) is { } key) hostKey = FriendCrypto.Hex(key);
            else { code = ""; password = ""; }
        }
        var max = hosting && Int(o, "max") is { } m and >= 1 and <= MaxPlayers ? (int)m : 0;
        var players = hosting && Int(o, "players") is { } p and >= 0 and <= MaxPlayers ? (int)p : 0;
        if (max > 0 && players > max) players = max;
        return new FriendStatus
        {
            T = t,
            Seq = seq,
            State = state,
            Name = Str(o, "name") is { } name ? NameRules.Clean(name) : "",
            Area = state is FriendState.Hosting or FriendState.Alone ? NameRules.CleanArea(Str(o, "area")) : "",
            Players = players,
            Max = max,
            Ng = hosting && Int(o, "ng") is { } ng and >= 0 and <= MaxNg ? (int)ng : -1,
            Build = build,
            Mods = mods,
            World = world,
            Route = hosting && Str(o, "route") == "vpn" ? PartyRoute.Vpn : PartyRoute.Direct,
            Code = code,
            Password = password,
            Locked = hosting && code.Length == 0 && o["lock"] is JsonValue lv && lv.GetValueKind() == JsonValueKind.True,
            Host = state == FriendState.InParty && Str(o, "host") is { } host ? NameRules.Clean(host) : "",
            HostKey = hostKey,
        };
    }

    private static string? Str(JsonObject o, string key) => StrictJson.NodeStr(o[key]);

    private static long? Int(JsonObject o, string key)
    {
        if (o[key] is not JsonValue v || v.GetValueKind() != JsonValueKind.Number) return null;
        if (!v.TryGetValue<long>(out var n)) return null;
        return n is >= 0 and <= (1L << 53) - 1 ? n : null;
    }

    /// <summary>The join code a status carries, checked as a code from the network (friends-security.md 4 A / D): a strict
    /// BBP3 party code whose address suits the route, or on the VPN route a tunnel address "10.8.x.y:port". The canonical
    /// text, or null.</summary>
    public static string? AcceptJoinCode(string? code, PartyRoute route)
    {
        var scope = route == PartyRoute.Vpn ? EndpointScope.Vpn : EndpointScope.Internet;
        if (EndpointRules.AcceptPartyCode(code, scope) is { } party) return party.Code;
        if (route != PartyRoute.Vpn || code is not { Length: > 0 and <= 21 }) return null;
        var colon = code.IndexOf(':');
        if (colon <= 0 || !IPAddress.TryParse(code[..colon], out var address) || !int.TryParse(code[(colon + 1)..], out var port)) return null;
        if (address.ToString() != code[..colon] || !EndpointRules.Allowed(EndpointScope.Vpn, address, port)) return null;
        return NetworkRoute.HostAddress(address.ToString(), port);
    }
}

/// <summary>PROTOCOL 1.4 for statuses: per sender, keep a status only when (seq, t) is newer than the last kept one (seq
/// first, then t). Equal is not newer (a repeat of the cached copy changes nothing).</summary>
public sealed class StatusFreshness
{
    private readonly Dictionary<string, (long Seq, long T)> _last = new(StringComparer.Ordinal);

    public static bool Newer((long Seq, long T) candidate, (long Seq, long T) last) =>
        candidate.Seq > last.Seq || (candidate.Seq == last.Seq && candidate.T > last.T);

    /// <summary>True (and remembered) when this status is newer than the last one kept from <paramref name="sender"/>.</summary>
    public bool Accept(string sender, long seq, long t)
    {
        if (_last.TryGetValue(sender, out var last) && !Newer((seq, t), last)) return false;
        _last[sender] = (seq, t);
        return true;
    }

    /// <summary>The friendship ended: a new friendship with the same key starts over.</summary>
    public void Forget(string sender) => _last.Remove(sender);

    /// <summary>The socket closed: every sender starts over.</summary>
    public void Clear() => _last.Clear();
}

/// <summary>Our own status's seq: it must grow across launcher restarts too (a friend compares seq first), so it is the
/// creation time in ms, one more than the last when the clock has not moved on (or went back).</summary>
public sealed class StatusSequencer
{
    private long _last;

    public long Next(long nowMs)
    {
        _last = Math.Max(_last + 1, nowMs);
        return _last;
    }
}
