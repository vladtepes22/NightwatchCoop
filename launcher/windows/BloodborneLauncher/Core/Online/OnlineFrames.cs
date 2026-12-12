using System.Text.Json;
using System.Text.RegularExpressions;

namespace BloodborneLauncher.Core.Online;

/// <summary>A frame from the Worker (PROTOCOL.md 3), already checked: <see cref="Type"/> is the "type" field and, for every
/// frame type the launcher knows, the fields it uses are present with the right JSON type and exact b64u length. Unknown
/// fields are ignored and unknown types arrive with <see cref="Known"/> false (PROTOCOL.md 2.1, 3.1: launchers ignore
/// both).</summary>
public sealed record ServerFrame(string Type, bool Known, StrictJson Json)
{
    public string? Str(string name) => Json.Str(name);
    public byte[]? Bytes(string name, int length = -1) => Json.Bytes(name, length);
}

/// <summary>One stored mailbox blob as the Worker hands it over: its id and the outer layer.</summary>
public sealed record MailboxBlob(byte[] Id, byte[] Blob);

/// <summary>Strict reading of everything the Worker sends: frames on the sockets and answers to calls.</summary>
public static partial class ServerFrames
{
    public const int MaxFrame = 16384;
    public const int BlobMin = 28, BlobMax = 2048;
    public const int MaxBlobsPerAnswer = 32;

    [GeneratedRegex("^[a-z_]{1,32}$")]
    private static partial Regex TypeName();

    /// <summary>The frame, or null when it is not one: over 16 KiB, not a UTF-8 JSON object, nested too deep, a property
    /// twice, no "type", or a known type whose fields are missing or malformed.</summary>
    public static ServerFrame? Parse(string text)
    {
        if (text.Length > MaxFrame) return null;
        var json = StrictJson.Parse(text, MaxFrame);
        if (json == null || json.Str("type") is not { } type || !TypeName().IsMatch(type)) return null;
        if (!Depth(json, 4)) return null;
        return Check(type, json) switch
        {
            true => new ServerFrame(type, true, json),
            false => null,
            null => new ServerFrame(type, false, json),
        };
    }

    /// <summary>True when no value is nested deeper than <paramref name="max"/> (the object itself is depth 1).</summary>
    internal static bool Depth(StrictJson json, int max)
    {
        foreach (var name in json.Names)
            if (json.Raw(name) is { } v && !Depth(v, 2, max)) return false;
        return true;
    }

    private static bool Depth(JsonElement e, int level, int max)
    {
        if (e.ValueKind is not (JsonValueKind.Object or JsonValueKind.Array)) return true;
        if (level > max) return false;
        if (e.ValueKind == JsonValueKind.Object)
        {
            foreach (var p in e.EnumerateObject())
                if (!Depth(p.Value, level + 1, max)) return false;
        }
        else
        {
            foreach (var item in e.EnumerateArray())
                if (!Depth(item, level + 1, max)) return false;
        }
        return true;
    }

    private static bool IsBlob(byte[]? b) => b is { Length: >= BlobMin and <= BlobMax };
    private static bool Blob(StrictJson f, string name) => IsBlob(f.Bytes(name));
    private static bool Id(StrictJson f, string name) => f.Bytes(name, 16) != null;
    private static bool Code(StrictJson f, string name) => f.Str(name) is { Length: >= 1 and <= 32 } c && TypeName().IsMatch(c);

    /// <summary>true: a known type with good fields; false: a known type with bad fields; null: an unknown type.</summary>
    private static bool? Check(string type, StrictJson f) => type switch
    {
        "challenge" => f.Bytes("nonce", 32) != null,
        // presence: sockets; mailbox: owner
        "ready" => f.Int("server_ms") is >= 0 && (!f.Has("owner") || f.Bool("owner") != null) &&
                   (!f.Has("sockets") || f.Int("sockets") is >= 1 and <= 16),
        "hello" => f.Bytes("owner_pub", P256.PublicLength) != null && Blob(f, "blob"),
        "blob" => Id(f, "id") && (f.Str("to") == "host" || Id(f, "to")) && Blob(f, "blob"),
        "hello_ok" or "resync" or "pong" or "friends_changed" => true,
        "put_ok" => Id(f, "id"),
        "take_ok" => f.Raw("blobs") is { } list && BlobList(list) != null,
        "error" => Code(f, "code") && (!f.Has("ref") || f.Str("ref") is { Length: <= 32 }) &&
                   (!f.Has("field") || f.Str("field") is { Length: <= 64 }),
        "status" => Id(f, "from") && f.Bytes("body") is { Length: >= BlobMin and <= 2048 } && f.Bytes("wrap", 60) != null,
        "offline" => Id(f, "from"),
        // 3.2: the players online now (PROTOCOL.md; a launcher before this frame ignored it as an unknown type)
        "online" => f.Int("n") is >= 0 and <= 1_000_000,
        // 12: the owner's broadcast ("msg": the signed object, checked by Broadcasts.Open) or null (cleared)
        "broadcast" => f.Raw("msg") is { ValueKind: JsonValueKind.Null or JsonValueKind.Object },
        "invite" => Id(f, "from") && Blob(f, "blob"),
        // 3.2: whether your invite was handed on (12 Dec 2026; a launcher before it ignored it as an unknown type)
        "invite_ack" => f.Bool("delivered") != null,
        "lobby_ok" => f.Raw("row_id") is { ValueKind: JsonValueKind.Null } || Id(f, "row_id"),
        "ask" => Id(f, "ask") && Id(f, "row") && Id(f, "from") && f.Bytes("sign_pub", P256.PublicLength) != null && Blob(f, "blob"),
        "ask_reply" => Id(f, "ask") && Blob(f, "blob") && (!f.Has("end") || f.Bool("end") != null),
        "ask_msg" => Id(f, "ask") && Blob(f, "blob"),
        "ask_end" => Id(f, "ask") && Code(f, "code"),
        _ => null,
    };

    /// <summary>[{"id","blob"}] with at most 32 entries, each id 16 bytes and each blob 28-2048 bytes; null otherwise.</summary>
    public static List<MailboxBlob>? BlobList(JsonElement list)
    {
        if (list.ValueKind != JsonValueKind.Array || list.GetArrayLength() > MaxBlobsPerAnswer) return null;
        var blobs = new List<MailboxBlob>();
        foreach (var item in list.EnumerateArray())
        {
            if (item.ValueKind != JsonValueKind.Object) return null;
            byte[]? id = null, blob = null;
            foreach (var p in item.EnumerateObject())
            {
                if (p.Value.ValueKind != JsonValueKind.String) continue;
                if (p.Name == "id") id = B64u.Decode(StrictJson.ElementStr(p.Value), 16);
                else if (p.Name == "blob") blob = B64u.Decode(StrictJson.ElementStr(p.Value));
            }
            if (id == null || !IsBlob(blob)) return null;
            blobs.Add(new MailboxBlob(id, blob!));
        }
        return blobs;
    }

    /// <summary>The answer to mbox/fetch: the live hello (owner key and outer blob) or none, and the blobs for the tag.</summary>
    public static (byte[] OwnerPub, byte[] Blob)? FetchHello(StrictJson answer, out List<MailboxBlob>? blobs, out bool ok)
    {
        blobs = answer.Raw("blobs") is { } list ? BlobList(list) : null;
        ok = blobs != null;
        if (answer.Raw("hello") is not { } h || h.ValueKind == JsonValueKind.Null) return null;
        if (h.ValueKind != JsonValueKind.Object) { ok = false; return null; }
        byte[]? owner = null, blob = null;
        foreach (var p in h.EnumerateObject())
        {
            if (p.Value.ValueKind != JsonValueKind.String) continue;
            if (p.Name == "owner_pub") owner = B64u.Decode(StrictJson.ElementStr(p.Value), P256.PublicLength);
            else if (p.Name == "blob") blob = B64u.Decode(StrictJson.ElementStr(p.Value));
        }
        if (owner == null || !IsBlob(blob)) { ok = false; return null; }
        return (owner, blob!);
    }
}

/// <summary>Reconnect delays (PROTOCOL.md 3.1): 1, 2, 4 ... 60 s, each +-50 %, so a deploy does not bring every launcher
/// back in one second. After close 1008 (rate, frame too big, banned) 10 minutes; after 4000 (a newer socket of this
/// identity took the place) no reconnect at all.</summary>
public static class Backoff
{
    public static readonly TimeSpan Banned = TimeSpan.FromMinutes(10);
    public const int PolicyClose = 1008, Replaced = 4000, AuthFailed = 4001, AuthTimeout = 4002, NotRegistered = 4003;

    /// <summary>The delay before connect attempt <paramref name="attempt"/> (0 = the first retry), with
    /// <paramref name="random01"/> in [0, 1) picking the jitter.</summary>
    public static TimeSpan Delay(int attempt, double random01)
    {
        var seconds = Math.Min(60.0, Math.Pow(2, Math.Clamp(attempt, 0, 16)));
        return TimeSpan.FromSeconds(seconds * (0.5 + Math.Clamp(random01, 0, 1)));
    }

    /// <summary>The wait after a socket ended with <paramref name="closeCode"/> (null: the connection broke without a
    /// close frame); null means do not reconnect on your own.</summary>
    public static TimeSpan? AfterClose(int? closeCode, int attempt, double random01) => closeCode switch
    {
        Replaced => null,
        PolicyClose => Banned,
        _ => Delay(attempt, random01),
    };
}
