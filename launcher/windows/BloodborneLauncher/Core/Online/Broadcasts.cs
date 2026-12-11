using System.Globalization;
using System.Text;
using System.Text.Json;
using Org.BouncyCastle.Crypto.Parameters;
using Org.BouncyCastle.Crypto.Signers;

namespace BloodborneLauncher.Core.Online;

public enum BroadcastLevel { Info = 1, Warning = 2 }

/// <summary>An owner broadcast whose signature verified (PROTOCOL.md 12): its 16-byte id, the plain text (shown as text, never
/// interpreted), when it was signed and when it ends (Unix ms), and its level.</summary>
public sealed record Broadcast(byte[] Id, string Text, long IssuedMs, long ExpiresMs, BroadcastLevel Level)
{
    public string IdText => B64u.Encode(Id);
}

/// <summary>
/// Owner broadcasts (PROTOCOL.md 12): a short message the project's owner signs on their own PC with an Ed25519 key whose
/// public half is pinned here, so neither the Worker nor anyone who takes it over can put words in front of the players. The
/// Worker hands the current one over the presence socket ("broadcast" frame); a frame whose signature, text or lifetime is
/// wrong is dropped without a word. The time rules (expired, not older than the last one shown, dismissed) are
/// <see cref="BroadcastBoard"/>'s.
/// </summary>
public static class Broadcasts
{
    /// <summary>The owner's broadcast public key: b64u of the 32-byte Ed25519 key `npm run broadcast-keygen` prints
    /// (tools/online-worker; the private key: the owner's ~/.nightwatch-broadcast-key). A key that does not decode to 32 bytes:
    /// no broadcast is ever shown. The Worker pins the same key (tools/online-worker/src/broadcast.js, BROADCAST_PUB).</summary>
    public const string PinnedPublicKey = "CVfICEHGbEvRwI2SOk4EJYTnKLV9hrj2xkoBe9MmM-8";

    public const int MaxChars = 280, MaxLines = 3, IdLength = 16, SignatureLength = 64, PublicKeyLength = 32;
    public const long MaxLifeMs = 14L * 86_400_000;
    private static readonly byte[] Label = Encoding.ASCII.GetBytes("nw-broadcast-v1");

    /// <summary>Tests only: another key in place of the pinned one.</summary>
    internal static byte[]? KeyOverride { get; set; }

    /// <summary>The pinned key, or null (the placeholder: broadcasts are off).</summary>
    public static byte[]? PinnedKey => KeyOverride ?? B64u.Decode(PinnedPublicKey, PublicKeyLength);

    /// <summary>The text rules, the same as the Worker's: 1-280 code points, at most 3 lines (LF only), no control character
    /// but LF, no format, private-use or line / paragraph separator character, no lone surrogate, and something besides
    /// spaces and line feeds.</summary>
    public static bool TextOk(string? text)
    {
        if (text == null || text.Length > 2 * MaxChars) return false;
        int points = 0, lines = 1;
        var visible = false;
        for (var i = 0; i < text.Length;)
        {
            if (Rune.DecodeFromUtf16(text.AsSpan(i), out var rune, out var used) != System.Buffers.OperationStatus.Done) return false;
            i += used;
            points++;
            if (rune.Value == '\n') { lines++; continue; }
            if (rune.Value != ' ') visible = true;
            switch (Rune.GetUnicodeCategory(rune))
            {
                case UnicodeCategory.Control:
                case UnicodeCategory.Format:
                case UnicodeCategory.PrivateUse:
                case UnicodeCategory.Surrogate:
                case UnicodeCategory.LineSeparator:
                case UnicodeCategory.ParagraphSeparator:
                    return false;
            }
        }
        return visible && points <= MaxChars && lines <= MaxLines;
    }

    /// <summary>"nw-broadcast-v1" || id(16) || u64be(issued_ms) || u64be(expires_ms) || u8(level) || u16be(n) || text (n UTF-8 bytes).</summary>
    public static byte[] SignedBytes(byte[] id, string text, long issuedMs, long expiresMs, BroadcastLevel level)
    {
        var t = Encoding.UTF8.GetBytes(text);
        var output = new byte[Label.Length + IdLength + 8 + 8 + 1 + 2 + t.Length];
        var o = 0;
        Label.CopyTo(output, o); o += Label.Length;
        id.CopyTo(output, o); o += IdLength;
        System.Buffers.Binary.BinaryPrimitives.WriteInt64BigEndian(output.AsSpan(o), issuedMs); o += 8;
        System.Buffers.Binary.BinaryPrimitives.WriteInt64BigEndian(output.AsSpan(o), expiresMs); o += 8;
        output[o++] = (byte)level;
        System.Buffers.Binary.BinaryPrimitives.WriteUInt16BigEndian(output.AsSpan(o), (ushort)t.Length); o += 2;
        t.CopyTo(output, o);
        return output;
    }

    /// <summary>Ed25519 (RFC 8032) through BouncyCastle; false for any malformed input.</summary>
    public static bool Verify(byte[] publicKey, byte[] message, byte[] signature)
    {
        if (publicKey.Length != PublicKeyLength || signature.Length != SignatureLength) return false;
        try
        {
            var verifier = new Ed25519Signer();
            verifier.Init(false, new Ed25519PublicKeyParameters(publicKey, 0));
            verifier.BlockUpdate(message, 0, message.Length);
            return verifier.VerifySignature(signature);
        }
        catch (Exception) { return false; }
    }

    /// <summary>The "msg" object of a frame as a verified broadcast; null when a field is missing or malformed, the text or the
    /// lifetime breaks the rules, there is no key, or the signature does not verify. The clock is not looked at here.</summary>
    public static Broadcast? Open(JsonElement msg, byte[]? key)
    {
        if (key == null || msg.ValueKind != JsonValueKind.Object) return null;
        var m = StrictJson.Parse(msg.GetRawText(), 8192);
        if (m == null) return null;
        var level = m.Str("level") switch { "info" => BroadcastLevel.Info, "warning" => BroadcastLevel.Warning, _ => (BroadcastLevel)0 };
        if (m.Bytes("id", IdLength) is not { } id || m.Str("text") is not { } text || m.Int("issued_ms") is not { } issued ||
            m.Int("expires_ms") is not { } expires || level == 0 || m.Bytes("sig", SignatureLength) is not { } sig)
            return null;
        if (!TextOk(text) || issued <= 0 || expires <= issued || expires - issued > MaxLifeMs) return null;
        return Verify(key, SignedBytes(id, text, issued, expires, level), sig) ? new Broadcast(id, text, issued, expires, level) : null;
    }

    /// <summary>A "broadcast" frame: (true, the broadcast) when it verified, (true, null) when the Worker cleared it, (false,
    /// null) for anything to drop.</summary>
    public static (bool Ok, Broadcast? Value) FromFrame(ServerFrame frame, byte[]? key)
    {
        if (frame.Json.Raw("msg") is not { } msg) return (false, null);
        if (msg.ValueKind == JsonValueKind.Null) return (true, null);
        return Open(msg, key) is { } b ? (true, b) : (false, null);
    }
}

/// <summary>
/// Which broadcast the main window shows (PROTOCOL.md 12, launcher rules): one that has not expired, is not older than the
/// newest one this launcher showed before (settings "broadcast_seen_ms": an old message the Worker hands again is not shown
/// again), was not signed more than a day ahead of this PC's clock (it would hold back every later one), and was not closed
/// by the player (settings "broadcast_dismissed": the id of the last one closed; a newer one shows again). A clear from the
/// Worker hides it; a closed socket does not (it was verified; it goes when it expires); the online features switched off do.
/// </summary>
public sealed class BroadcastBoard
{
    public const string SeenKey = "broadcast_seen_ms", DismissedKey = "broadcast_dismissed";
    public const long MaxAheadMs = 86_400_000;

    private readonly LauncherSettings _settings;
    private readonly Action _save;
    private readonly Func<long> _nowMs;

    public BroadcastBoard(LauncherSettings settings, Action save, Func<long>? nowMs = null)
    {
        _settings = settings;
        _save = save;
        _nowMs = nowMs ?? (() => DateTimeOffset.UtcNow.ToUnixTimeMilliseconds());
    }

    /// <summary>The broadcast on show, or null.</summary>
    public Broadcast? Shown { get; private set; }
    public event Action? Changed;

    private long Seen => long.TryParse(_settings.Str(SeenKey), NumberStyles.None, CultureInfo.InvariantCulture, out var v) ? v : 0;

    /// <summary>A verified broadcast from the Worker (null: cleared). True when it is on show now.</summary>
    public bool Offer(Broadcast? b)
    {
        if (b == null)
        {
            Set(null);
            return false;
        }
        var now = _nowMs();
        if (b.ExpiresMs <= now || b.IssuedMs > now + MaxAheadMs || b.IssuedMs < Seen) return false;
        if (b.IssuedMs > Seen)
        {
            _settings.Set(SeenKey, b.IssuedMs.ToString(CultureInfo.InvariantCulture));
            _save();
        }
        if (_settings.Str(DismissedKey) == b.IdText)
        {
            if (Shown != null && Shown.IdText == b.IdText) Set(null);
            return false;
        }
        Set(b);
        return true;
    }

    /// <summary>The player closed it: that id stays hidden.</summary>
    public void Dismiss()
    {
        if (Shown is not { } b) return;
        _settings.Set(DismissedKey, b.IdText);
        _save();
        Set(null);
    }

    /// <summary>Hides one that expired meanwhile (the window calls it once a second).</summary>
    public void Tick()
    {
        if (Shown is { } b && b.ExpiresMs <= _nowMs()) Set(null);
    }

    /// <summary>The online features are off.</summary>
    public void Off() => Set(null);

    private void Set(Broadcast? b)
    {
        if (ReferenceEquals(Shown, b)) return;
        Shown = b;
        Changed?.Invoke();
    }
}
