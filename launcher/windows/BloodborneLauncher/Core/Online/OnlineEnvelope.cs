using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace BloodborneLauncher.Core.Online;

/// <summary>A JSON object read strictly: UTF-8 without a byte-order mark, an object at the top, no property twice at any
/// depth, every string and property name valid UTF-16 (no lone surrogate escape such as "\ud800"), a size cap, shallow
/// nesting. Parsing never throws: anything else is null. Fields are read with typed getters that return null for a missing
/// field or a wrong type, and never throw (review T4: one hostile message must not stop a loop). An element taken with
/// <see cref="Raw"/> is checked the same way, so reading its strings and properties does not throw either.</summary>
public sealed class StrictJson
{
    private readonly Dictionary<string, JsonElement> _fields;

    private StrictJson(Dictionary<string, JsonElement> fields) => _fields = fields;

    public int Count => _fields.Count;
    public IEnumerable<string> Names => _fields.Keys;
    public bool Has(string name) => _fields.ContainsKey(name);

    public static StrictJson? Parse(string text, int maxBytes)
    {
        if (text == null || text.Length > maxBytes) return null;
        byte[] bytes;
        try { bytes = new UTF8Encoding(false, true).GetBytes(text); }  // a lone surrogate in the text itself
        catch (Exception) { return null; }
        return Parse(bytes, maxBytes);
    }

    public static StrictJson? Parse(ReadOnlySpan<byte> utf8, int maxBytes, int maxDepth = 8)
    {
        if (utf8.Length == 0 || utf8.Length > maxBytes) return null;
        if (utf8.Length >= 3 && utf8[0] == 0xEF && utf8[1] == 0xBB && utf8[2] == 0xBF) return null;
        try
        {
            new UTF8Encoding(false, true).GetCharCount(utf8);  // invalid UTF-8 refused
            using var document = JsonDocument.Parse(utf8.ToArray(), new JsonDocumentOptions { MaxDepth = maxDepth });
            if (document.RootElement.ValueKind != JsonValueKind.Object || !Valid(document.RootElement)) return null;
            var fields = new Dictionary<string, JsonElement>(StringComparer.Ordinal);
            foreach (var property in document.RootElement.EnumerateObject())
                if (!fields.TryAdd(property.Name, property.Value.Clone())) return null;
            return new StrictJson(fields);
        }
        catch (Exception) { return null; }  // never a throw for any input
    }

    /// <summary>The value has no property twice in any object and every string and name reads as UTF-16. May throw on
    /// what it refuses; the caller catches.</summary>
    private static bool Valid(JsonElement e)
    {
        switch (e.ValueKind)
        {
            case JsonValueKind.Object:
                var names = new HashSet<string>(StringComparer.Ordinal);
                foreach (var p in e.EnumerateObject())
                    if (!names.Add(p.Name) || !Valid(p.Value)) return false;
                return true;
            case JsonValueKind.Array:
                foreach (var item in e.EnumerateArray())
                    if (!Valid(item)) return false;
                return true;
            case JsonValueKind.String:
                return e.GetString() != null;
            default:
                return true;
        }
    }

    /// <summary>The object in <paramref name="utf8"/> as a <see cref="JsonObject"/> after the same checks as
    /// <see cref="Parse(ReadOnlySpan{byte}, int, int)"/> (so reading it does not throw); null for anything else.</summary>
    public static JsonObject? ParseNode(ReadOnlySpan<byte> utf8, int maxBytes, int maxDepth = 8)
    {
        if (Parse(utf8, maxBytes, maxDepth) == null) return null;
        try { return JsonNode.Parse(utf8.ToArray(), documentOptions: new JsonDocumentOptions { MaxDepth = maxDepth }) as JsonObject; }
        catch (Exception) { return null; }
    }

    /// <summary>A string node's value, or null (another kind, or a value that does not read).</summary>
    public static string? NodeStr(JsonNode? node)
    {
        try { return node is JsonValue v && v.GetValueKind() == JsonValueKind.String ? v.GetValue<string>() : null; }
        catch (Exception) { return null; }
    }

    /// <summary>A string element's value, or null (another kind, or a value that does not read).</summary>
    public static string? ElementStr(JsonElement e)
    {
        try { return e.ValueKind == JsonValueKind.String ? e.GetString() : null; }
        catch (Exception) { return null; }
    }

    public string? Str(string name) => _fields.TryGetValue(name, out var v) ? ElementStr(v) : null;

    /// <summary>An integer that JSON writes without a fraction or exponent, in the long range.</summary>
    public long? Int(string name)
    {
        if (!_fields.TryGetValue(name, out var v) || v.ValueKind != JsonValueKind.Number) return null;
        var raw = v.GetRawText();
        if (raw.Contains('.') || raw.Contains('e') || raw.Contains('E')) return null;
        return v.TryGetInt64(out var n) ? n : null;
    }

    public bool? Bool(string name) =>
        _fields.TryGetValue(name, out var v) && v.ValueKind is JsonValueKind.True or JsonValueKind.False ? v.GetBoolean() : null;

    /// <summary>A b64u string field of exactly <paramref name="length"/> bytes (-1: any).</summary>
    public byte[]? Bytes(string name, int length = -1) => B64u.Decode(Str(name), length);

    public JsonElement? Raw(string name) => _fields.TryGetValue(name, out var v) ? v : null;

    /// <summary>True when the object has exactly these fields (no more, no fewer).</summary>
    public bool HasExactly(params string[] names) => _fields.Count == names.Length && names.All(_fields.ContainsKey);
}

/// <summary>Faults the online pieces caught instead of stopping (review T4): a background loop pass, a socket event handler or
/// one message that threw. Counted and raised as <see cref="Faulted"/> (the launcher log): where it happened and the
/// exception's type only, never its message or the data (no keys, codes or addresses reach a log).</summary>
public static class OnlineFaults
{
    private static int _count;
    private static readonly Dictionary<string, long> LastRaised = new(StringComparer.Ordinal);

    public static int Count => Volatile.Read(ref _count);
    /// <summary>(where, exception type name), raised on the thread that caught it, at most once a minute per place (a fault
    /// that repeats does not fill the log).</summary>
    public static event Action<string, string>? Faulted;

    public static void Note(string where, Exception e)
    {
        Interlocked.Increment(ref _count);
        var now = Environment.TickCount64;
        lock (LastRaised)
        {
            if (LastRaised.TryGetValue(where, out var last) && now - last < 60_000) return;
            if (LastRaised.Count > 256) LastRaised.Clear();
            LastRaised[where] = now;
        }
        try { Faulted?.Invoke(where, e.GetType().Name); }
        catch (Exception) { }  // reporting a fault never throws
    }

    /// <summary>Runs <paramref name="action"/>; a throw is noted, not passed on.</summary>
    public static void Guard(string where, Action action)
    {
        try { action(); }
        catch (Exception e) { Note(where, e); }
    }

    /// <summary>Raises an event one handler at a time: a handler that throws is noted and the others still run.</summary>
    public static void Raise<T>(string where, Action<T>? handlers, T arg)
    {
        if (handlers == null) return;
        foreach (var handler in handlers.GetInvocationList())
        {
            try { ((Action<T>)handler)(arg); }
            catch (Exception e) { Note(where, e); }
        }
    }

    /// <summary>A pause after a faulted loop pass (1 s, doubling to 30 s while passes keep faulting) so a fault that repeats
    /// does not spin.</summary>
    public static TimeSpan Backoff(int faultsInARow) => TimeSpan.FromSeconds(Math.Min(30, 1 << Math.Clamp(faultsInARow - 1, 0, 5)));
}

/// <summary>PROTOCOL.md 1.4's plaintext rule: every encrypted plaintext is a UTF-8 JSON object with "t" (creation time, Unix
/// ms) and "id" (b64u of 16 random bytes); a receiver drops one older than 300 s, newer than now + 120 s, or whose id it saw
/// in the last 600 s.</summary>
public static class OnlineEnvelope
{
    public const int MaxPlaintext = 16 * 1024;

    public static long NowMs() => DateTimeOffset.UtcNow.ToUnixTimeMilliseconds();

    /// <summary>The fields plus "t" and "id", as UTF-8 JSON. The fields must not already hold "t" or "id".</summary>
    public static byte[] Wrap(JsonObject fields, long nowMs)
    {
        if (fields.ContainsKey("t") || fields.ContainsKey("id")) throw new ArgumentException("t and id are the envelope's");
        var all = new JsonObject { ["t"] = nowMs, ["id"] = B64u.Encode(System.Security.Cryptography.RandomNumberGenerator.GetBytes(OnlineCrypto.IdLength)) };
        foreach (var (name, value) in fields) all[name] = value?.DeepClone();
        return Encoding.UTF8.GetBytes(all.ToJsonString());
    }

    /// <summary>The plaintext as a strict object when it is fresh and new to <paramref name="guard"/>; null otherwise.</summary>
    public static StrictJson? Read(ReadOnlySpan<byte> plaintext, ReplayGuard guard, long nowMs, int maxBytes = MaxPlaintext)
    {
        var json = StrictJson.Parse(plaintext, maxBytes);
        return json != null && guard.Accept(json, nowMs) ? json : null;
    }
}

/// <summary>The receiver's memory of plaintext ids (PROTOCOL.md 1.4). Fails closed: when full of live ids it refuses new ones
/// rather than forgetting one that could then be replayed.</summary>
public sealed class ReplayGuard
{
    private readonly long _maxAgeMs, _maxAheadMs, _memoryMs;
    private readonly int _capacity;
    private readonly Dictionary<string, long> _seen = new(StringComparer.Ordinal);
    private readonly Queue<(string Id, long Until)> _order = new();
    private readonly object _lock = new();

    public ReplayGuard(long maxAgeMs = 300_000, long maxAheadMs = 120_000, long memoryMs = 600_000, int capacity = 16384)
    {
        _maxAgeMs = maxAgeMs;
        _maxAheadMs = maxAheadMs;
        _memoryMs = memoryMs;
        _capacity = capacity;
    }

    public int Count { get { lock (_lock) return _seen.Count; } }

    /// <summary>True (and the id remembered) when "t" is within the window and "id" is 16 b64u bytes not seen in the memory span.</summary>
    public bool Accept(StrictJson plaintext, long nowMs)
    {
        if (plaintext.Int("t") is not { } t || plaintext.Str("id") is not { } id || B64u.Decode(id, OnlineCrypto.IdLength) == null) return false;
        if (t < nowMs - _maxAgeMs || t > nowMs + _maxAheadMs) return false;
        lock (_lock)
        {
            while (_order.Count > 0 && _order.Peek().Until <= nowMs)
            {
                var (old, until) = _order.Dequeue();
                if (_seen.TryGetValue(old, out var u) && u == until) _seen.Remove(old);
            }
            if (_seen.ContainsKey(id) || _seen.Count >= _capacity) return false;
            var keep = nowMs + _memoryMs;
            _seen[id] = keep;
            _order.Enqueue((id, keep));
            return true;
        }
    }
}

/// <summary>The host hello of PROTOCOL.md 1.9 (the inner JSON, before the mailbox's outer layer).</summary>
public sealed record HostHello(long T, byte[] SignPub, byte[] DhPub, byte[] DhSig, byte[] SessPub, byte[] Sig)
{
    public byte[] KeyId => OnlineCrypto.KeyId(SignPub);

    /// <summary>The hello for this mailbox and hosting session key, signed by <paramref name="identity"/>.</summary>
    public static byte[] Build(OnlineIdentity identity, byte[] mbox, byte[] sessPub, long nowMs)
    {
        var sig = identity.Sign(OnlineCrypto.HelloSignedBytes(mbox, sessPub, nowMs));
        return Envelope(identity.SignPub, identity.DhPub, identity.DhSig, sessPub, sig, nowMs);
    }

    internal static byte[] Envelope(byte[] signPub, byte[] dhPub, byte[] dhSig, byte[] sessPub, byte[] sig, long t)
    {
        var all = new JsonObject
        {
            ["t"] = t,
            ["id"] = B64u.Encode(System.Security.Cryptography.RandomNumberGenerator.GetBytes(OnlineCrypto.IdLength)),
            ["sign_pub"] = B64u.Encode(signPub),
            ["dh_pub"] = B64u.Encode(dhPub),
            ["dh_sig"] = B64u.Encode(dhSig),
            ["sess_pub"] = B64u.Encode(sessPub),
            ["sig"] = B64u.Encode(sig),
        };
        return Encoding.UTF8.GetBytes(all.ToJsonString());
    }

    /// <summary>A hello for <paramref name="mbox"/>: exactly its seven fields, every key a curve point, dh_sig and sig valid,
    /// fresh and not replayed. Null for anything else.</summary>
    public static HostHello? Read(ReadOnlySpan<byte> plaintext, byte[] mbox, ReplayGuard guard, long nowMs)
    {
        var json = StrictJson.Parse(plaintext, 2048);
        if (json == null || !json.HasExactly("t", "id", "sign_pub", "dh_pub", "dh_sig", "sess_pub", "sig")) return null;
        if (json.Bytes("sign_pub", P256.PublicLength) is not { } signPub || json.Bytes("dh_pub", P256.PublicLength) is not { } dhPub ||
            json.Bytes("dh_sig", P256.SignatureLength) is not { } dhSig || json.Bytes("sess_pub", P256.PublicLength) is not { } sessPub ||
            json.Bytes("sig", P256.SignatureLength) is not { } sig || json.Int("t") is not { } t) return null;
        if (!P256.IsValidPublic(signPub) || !P256.IsValidPublic(sessPub) || !OnlineCrypto.VerifyDh(signPub, dhPub, dhSig)) return null;
        if (!P256.Current.Verify(signPub, OnlineCrypto.HelloSignedBytes(mbox, sessPub, t), sig)) return null;
        // the replay check last, so a forged hello cannot fill the guard's memory
        return guard.Accept(json, nowMs) ? new HostHello(t, signPub, dhPub, dhSig, sessPub, sig) : null;
    }
}
