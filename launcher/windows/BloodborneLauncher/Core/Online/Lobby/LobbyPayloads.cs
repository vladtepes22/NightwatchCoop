using System.Text.Json.Nodes;

namespace BloodborneLauncher.Core.Online.Lobby;

/// <summary>Why a lobby join did not get a code. The first four come from the host (sealed), the rest from the Worker or the
/// guest's own wait.</summary>
public enum LobbyRefusal
{
    /// <summary>The password was wrong; <see cref="LobbyJoinResult.TriesLeft"/> says how many more this guest has.</summary>
    WrongPassword,
    /// <summary>This guest gave 5 wrong passwords in 15 minutes.</summary>
    TooManyTries,
    /// <summary>30 wrong passwords for the party in an hour: the host's gate is closed for 15 minutes.</summary>
    GateClosed,
    Full,
    /// <summary>The host answered too many asks this hour (or this guest asked too often).</summary>
    Busy,
    /// <summary>An invade request: the host does not allow invasions (any more).</summary>
    NoInvasions,
    /// <summary>The row is gone or the host's socket closed: the host is not hosting any more.</summary>
    HostLeft,
    /// <summary>No answer within the ask's 60 s.</summary>
    NoAnswer,
    /// <summary>The Worker's caps (asks or gate messages an hour).</summary>
    Limit,
    /// <summary>The host's answer did not check out, or the network failed.</summary>
    Failed,
}

/// <summary>A code a host released: the party code (decoded and checked), the password to give the game,
/// and the world label of a randomized party, passed through as the host sent it (only its size and characters are checked
/// here; the randomizer's own parser reads it before use, <see cref="CuratedMods.JoinAdvice"/>).</summary>
public sealed record LobbyRelease(string Code, PartyCodeInfo Info, string Password, string? World);

/// <summary>What an ask wants: the party's code (a join), or what an invader dials (an invade request).</summary>
public enum LobbyWant { Code, Invade }

/// <summary>The relay of last resort for one invader (the host's launcher made it): the relay's address as the host's game
/// uses it ("a.b.c.d:port"), a guest token of the host's relay party (b64u, PROTOCOL.md 11) and the one-off secret (64 hex
/// digits) the host's game takes for one relay session (engine party/online_relay.h). Never logged.</summary>
public sealed record LobbyRelayPass(string Addr, string Token, string Key);

/// <summary>A host's answer to an invade request: its party's address ("a.b.c.d:port", public) and maybe a relay pass.
/// Never the party code or the password: nothing a cooperator joins with.</summary>
public sealed record LobbyInvadeGrant(string Address, LobbyRelayPass? Relay);

/// <summary>The outcome of a join through the lobby.</summary>
public sealed record LobbyJoinResult(LobbyRelease? Release, LobbyRefusal? Refusal, int? TriesLeft = null, int? WaitSeconds = null,
    LobbyInvadeGrant? Invade = null)
{
    public static LobbyJoinResult Refused(LobbyRefusal why, int? left = null, int? wait = null) => new(null, why, left, wait);
}

/// <summary>The sealed bodies inside the lobby's ask frames (PROTOCOL 3.4 "suggested use"; launcher to launcher, the Worker
/// never opens them). Every body is a 1.4 plaintext (<c>t</c>, <c>id</c>) sealed with kind 9 (row id, guest key id):
/// <list type="bullet">
/// <item>ask (guest to host, to the row's sess_pub): <c>{"want":"code","reply_pub"}</c></item>
/// <item>invade request (the same, <c>"want":"invade"</c>; launchers before it end the ask) and its answer (host to guest,
/// end): <c>{"invade":"a.b.c.d:port"[,"relay_addr","relay_token","relay_key"]}</c> or a refusal</item>
/// <item>gate (host to guest, to reply_pub): <c>{"gate": nonce(32)}</c></item>
/// <item>answer (guest to host): <c>{"answer": HMAC(32)}</c> (1.12)</item>
/// <item>release (host to guest, end): <c>{"code","pw","world"?}</c></item>
/// <item>refusal (host to guest, end): <c>{"refuse","left"?,"wait"?}</c></item>
/// </list></summary>
public static class LobbyPayloads
{
    public const int MaxBody = 1024, MaxPassword = 64, MaxWorld = PartyDiscovery.MaxModsLabel, MaxBlob = 2048;

    public static JsonObject Ask(byte[] replyPub, LobbyWant want = LobbyWant.Code) =>
        new() { ["want"] = want == LobbyWant.Invade ? "invade" : "code", ["reply_pub"] = B64u.Encode(replyPub) };

    public static JsonObject Invade(string address, LobbyRelayPass? relay)
    {
        var body = new JsonObject { ["invade"] = address };
        if (relay != null)
        {
            body["relay_addr"] = relay.Addr;
            body["relay_token"] = relay.Token;
            body["relay_key"] = relay.Key;
        }
        return body;
    }

    /// <summary>"a.b.c.d:port" of a public IPv4 address and an allowed port (<see cref="EndpointRules.Allowed"/>), in that one
    /// spelling; null for anything else (a name, IPv6, a private address).</summary>
    public static string? PublicEndpoint(string? text)
    {
        if (text is not { Length: >= 9 and <= 21 } || text.Split(':') is not { Length: 2 } parts) return null;
        if (!System.Net.IPAddress.TryParse(parts[0], out var address) || address.AddressFamily != System.Net.Sockets.AddressFamily.InterNetwork) return null;
        if (!int.TryParse(parts[1], System.Globalization.NumberStyles.None, System.Globalization.CultureInfo.InvariantCulture, out var port)) return null;
        if (!EndpointRules.Allowed(address, port)) return null;
        var canonical = address + ":" + port.ToString(System.Globalization.CultureInfo.InvariantCulture);
        return canonical == text ? canonical : null;
    }

    /// <summary>The relay's address as a game takes it: "a.b.c.d:port" in one spelling (it is compared with the relay this
    /// launcher knows from the Worker before any use).</summary>
    public static bool ValidRelayAddr(string? text)
    {
        if (text is not { Length: >= 9 and <= 21 } || text.Split(':') is not { Length: 2 } parts) return false;
        return System.Net.IPAddress.TryParse(parts[0], out var address) && address.AddressFamily == System.Net.Sockets.AddressFamily.InterNetwork &&
               int.TryParse(parts[1], System.Globalization.NumberStyles.None, System.Globalization.CultureInfo.InvariantCulture, out var port) &&
               port is > 0 and < 65536 && address + ":" + port.ToString(System.Globalization.CultureInfo.InvariantCulture) == text;
    }

    /// <summary>An invade answer, strictly: the address, and all three relay fields or none (a 90-byte token, 64 hex digits).</summary>
    public static LobbyInvadeGrant? ReadInvade(StrictJson body)
    {
        var withRelay = body.Has("relay_addr");
        if (!(withRelay ? body.HasExactly("t", "id", "invade", "relay_addr", "relay_token", "relay_key") : body.HasExactly("t", "id", "invade"))) return null;
        if (PublicEndpoint(body.Str("invade")) is not { } address) return null;
        if (!withRelay) return new LobbyInvadeGrant(address, null);
        if (body.Str("relay_addr") is not { } addr || !ValidRelayAddr(addr) || body.Str("relay_token") is not { } token ||
            body.Bytes("relay_token", RelayGrant.TokenLength) == null || body.Str("relay_key") is not { Length: 64 } key || !key.All(Uri.IsHexDigit))
            return null;
        return new LobbyInvadeGrant(address, new LobbyRelayPass(addr, token, key));
    }
    public static JsonObject Gate(byte[] nonce) => new() { ["gate"] = B64u.Encode(nonce) };
    public static JsonObject Answer(byte[] answer) => new() { ["answer"] = B64u.Encode(answer) };

    public static JsonObject Release(string code, string password, string? world)
    {
        var body = new JsonObject { ["code"] = code, ["pw"] = password };
        if (world != null) body["world"] = world;
        return body;
    }

    public static JsonObject Refuse(LobbyRefusal why, int? left = null, int? wait = null)
    {
        var body = new JsonObject { ["refuse"] = RefusalName(why) };
        if (left != null) body["left"] = left.Value;
        if (wait != null) body["wait"] = wait.Value;
        return body;
    }

    private static string RefusalName(LobbyRefusal why) => why switch
    {
        LobbyRefusal.WrongPassword => "wrong_password",
        LobbyRefusal.TooManyTries => "tries",
        LobbyRefusal.GateClosed => "gate_closed",
        LobbyRefusal.Full => "full",
        LobbyRefusal.Busy => "busy",
        LobbyRefusal.NoInvasions => "no_invasions",
        LobbyRefusal.HostLeft => "not_hosting",
        _ => "failed",
    };

    private static LobbyRefusal? RefusalOf(string? name) => name switch
    {
        "wrong_password" => LobbyRefusal.WrongPassword,
        "tries" => LobbyRefusal.TooManyTries,
        "gate_closed" => LobbyRefusal.GateClosed,
        "full" => LobbyRefusal.Full,
        "busy" => LobbyRefusal.Busy,
        "no_invasions" => LobbyRefusal.NoInvasions,
        "not_hosting" => LobbyRefusal.HostLeft,
        "failed" => LobbyRefusal.Failed,
        _ => null,
    };

    /// <summary>A world label as it may travel in a release: 1-255 of the lobby label's characters, otherwise untouched.</summary>
    public static bool ValidWorld(string? world) =>
        world is { Length: >= 1 and <= MaxWorld } && world.All(c => c < 0x80) &&
        PartyDiscovery.ValidModsLabel(System.Text.Encoding.ASCII.GetBytes(world));

    /// <summary>A password as it may travel: at most 64 characters, no control characters.</summary>
    public static bool ValidPassword(string? password) =>
        password is { Length: <= MaxPassword } && !password.Any(char.IsControl);

    /// <summary>The guest's ask: what it wants and its reply key, or null.</summary>
    public static (LobbyWant Want, byte[] ReplyPub)? ReadAsk(StrictJson body)
    {
        if (!body.HasExactly("t", "id", "want", "reply_pub") || body.Str("want") is not ("code" or "invade") ||
            body.Bytes("reply_pub", P256.PublicLength) is not { } pub || !P256.IsValidPublic(pub)) return null;
        return (body.Str("want") == "invade" ? LobbyWant.Invade : LobbyWant.Code, pub);
    }

    public static byte[]? ReadGate(StrictJson body) => body.HasExactly("t", "id", "gate") ? body.Bytes("gate", 32) : null;

    public static byte[]? ReadAnswer(StrictJson body) => body.HasExactly("t", "id", "answer") ? body.Bytes("answer", 32) : null;

    /// <summary>A release: a strict BBP3 code with a public address (<see cref="EndpointRules.AcceptPartyCode"/>), a valid
    /// password and world label. Null for anything else.</summary>
    public static LobbyRelease? ReadRelease(StrictJson body)
    {
        var keys = body.Has("world") ? new[] { "t", "id", "code", "pw", "world" } : new[] { "t", "id", "code", "pw" };
        if (!body.HasExactly(keys) || body.Str("code") is not { } code || body.Str("pw") is not { } password || !ValidPassword(password)) return null;
        string? world = null;
        if (body.Has("world"))
        {
            world = body.Str("world");
            if (!ValidWorld(world)) return null;
        }
        if (EndpointRules.AcceptPartyCode(code) is not { } info) return null;
        return new LobbyRelease(info.Code, info, password, world);
    }

    /// <summary>A refusal (why, tries left, seconds to wait), or null.</summary>
    public static (LobbyRefusal Why, int? Left, int? Wait)? ReadRefusal(StrictJson body)
    {
        if (!body.Has("t") || !body.Has("id") || !body.Has("refuse") || body.Names.Any(n => n is not ("t" or "id" or "refuse" or "left" or "wait")))
            return null;
        if (RefusalOf(body.Str("refuse")) is not { } why) return null;
        int? left = null, wait = null;
        if (body.Has("left"))
        {
            if (body.Int("left") is not { } l || l is < 0 or > 30) return null;
            left = (int)l;
        }
        if (body.Has("wait"))
        {
            if (body.Int("wait") is not { } w || w is < 0 or > 3600) return null;
            wait = (int)w;
        }
        return (why, left, wait);
    }

    // ---------------------------------------------------------------- frames (PROTOCOL 3.2 / 3.4)

    public static string LobbySet(JsonObject row) => new JsonObject { ["type"] = "lobby_set", ["row"] = row }.ToJsonString();
    public static string LobbyClear() => """{"type":"lobby_clear"}""";

    public static string AskFrame(byte[] ask, byte[] row, byte[] blob) =>
        new JsonObject { ["type"] = "ask", ["ask"] = B64u.Encode(ask), ["row"] = B64u.Encode(row), ["blob"] = B64u.Encode(blob) }.ToJsonString();

    public static string AskMsg(byte[] ask, byte[] blob) =>
        new JsonObject { ["type"] = "ask_msg", ["ask"] = B64u.Encode(ask), ["blob"] = B64u.Encode(blob) }.ToJsonString();

    public static string AskReply(byte[] ask, byte[] blob, bool end)
    {
        var frame = new JsonObject { ["type"] = "ask_reply", ["ask"] = B64u.Encode(ask), ["blob"] = B64u.Encode(blob) };
        if (end) frame["end"] = true;
        return frame.ToJsonString();
    }

    public static string AskEnd(byte[] ask) => new JsonObject { ["type"] = "ask_end", ["ask"] = B64u.Encode(ask) }.ToJsonString();

    /// <summary>A server frame of the lobby, strictly: its type and fields, or null. Ask ids and row ids are 16 bytes, blobs at
    /// most 2048.</summary>
    public static StrictJson? ReadFrame(string text) => StrictJson.Parse(text, 16384);

    public static byte[]? Blob(StrictJson frame) =>
        frame.Bytes("blob") is { Length: > 0 and <= MaxBlob } blob ? blob : null;
}
