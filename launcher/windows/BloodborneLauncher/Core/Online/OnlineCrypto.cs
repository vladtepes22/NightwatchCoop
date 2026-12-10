using System.Buffers.Binary;
using System.Security.Cryptography;
using System.Text;
using Org.BouncyCastle.Crypto.Digests;
using Org.BouncyCastle.Crypto.Engines;
using Org.BouncyCastle.Crypto.Generators;
using Org.BouncyCastle.Crypto.Modes;
using Org.BouncyCastle.Crypto.Parameters;

namespace BloodborneLauncher.Core.Online;

/// <summary>AAD kinds of PROTOCOL.md 1.4.</summary>
public enum AeadKind : byte
{
    MailboxOuter = 1,
    GuestCode = 2,
    RelayCandidates = 3,
    PartyMessage = 4,
    StatusBody = 5,
    StatusWrap = 6,
    FriendNote = 7,
    Invite = 8,
    Lobby = 9,
    JoinRequest = 10,
}

/// <summary>The crypto formats of PROTOCOL.md section 1, byte for byte as the Worker and the other launchers use them. P-256
/// goes through <see cref="P256.Current"/> (CNG or BouncyCastle). AES-GCM, HKDF and PBKDF2 come from the .NET class
/// library; under Wine / Proton those map to Wine's bcrypt, which is untested there: when the class library refuses
/// (PlatformNotSupportedException / CryptographicException at first use) the same operation runs in BouncyCastle, which
/// gives identical bytes (the tests check both paths). Every comparison of secret-derived bytes is fixed-time.</summary>
public static class OnlineCrypto
{
    public const int KeyIdLength = 16, NonceLength = 12, TagLength = 16, IdLength = 16;
    public const int Pbkdf2Iterations = 600_000;
    public const int AadLength = 36;

    // ---------------------------------------------------------------- 1.1 keys and ids

    /// <summary>key_id = SHA-256(sign_pub)[0..16].</summary>
    public static byte[] KeyId(ReadOnlySpan<byte> signPub) => SHA256.HashData(signPub)[..KeyIdLength];

    /// <summary>PROTOCOL 1.4: the recipient tag of a guest or member, from its per-join ECDH public key (65 B).</summary>
    public static byte[] Tag(ReadOnlySpan<byte> joinPub)
    {
        var prefix = "nw-tag-v1"u8;
        var all = new byte[prefix.Length + joinPub.Length];
        prefix.CopyTo(all);
        joinPub.CopyTo(all.AsSpan(prefix.Length));
        return SHA256.HashData(all)[..16];
    }

    /// <summary>dh_sig = Sign(sign_priv, "nw-dh-v1" || dh_pub).</summary>
    public static byte[] SignDh(byte[] signPriv, byte[] dhPub) => P256.Current.Sign(signPriv, Concat(Ascii("nw-dh-v1"), dhPub));

    public static bool VerifyDh(byte[] signPub, byte[] dhPub, ReadOnlySpan<byte> dhSig) =>
        P256.IsValidPublic(dhPub) && P256.Current.Verify(signPub, Concat(Ascii("nw-dh-v1"), dhPub), dhSig);

    // ---------------------------------------------------------------- 1.2 friend code

    private const string Alphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

    /// <summary>"NWF-XXXX-XXXX-XXXX-XXXX": the 80 bits SHA-256(sign_pub)[0..10], 5 bits per symbol, most significant first.</summary>
    public static string FriendCode(ReadOnlySpan<byte> signPub)
    {
        var hash = SHA256.HashData(signPub);
        var text = new StringBuilder("NWF");
        for (var i = 0; i < 16; i++)
        {
            if (i % 4 == 0) text.Append('-');
            var value = 0;
            for (var b = 0; b < 5; b++)
            {
                var bit = i * 5 + b;
                value = value << 1 | hash[bit >> 3] >> (7 - (bit & 7)) & 1;
            }
            text.Append(Alphabet[value]);
        }
        return text.ToString();
    }

    /// <summary>A typed or pasted friend code, case-insensitive, spaces and dashes ignored: the canonical form, or null.
    /// "NWF" first, then exactly 16 symbols of the alphabet and nothing else.</summary>
    public static string? ParseFriendCode(string? text)
    {
        if (text == null || text.Length > 64) return null;
        var symbols = new StringBuilder();
        foreach (var c in text)
        {
            if (c is ' ' or '-') continue;
            if (c > 0x7f) return null;
            symbols.Append(char.ToUpperInvariant(c));
        }
        if (symbols.Length != 19 || symbols[0] != 'N' || symbols[1] != 'W' || symbols[2] != 'F') return null;
        var canonical = new StringBuilder("NWF");
        for (var i = 3; i < 19; i++)
        {
            if (Alphabet.IndexOf(symbols[i]) < 0) return null;
            if ((i - 3) % 4 == 0) canonical.Append('-');
            canonical.Append(symbols[i]);
        }
        return canonical.ToString();
    }

    /// <summary>True when <paramref name="signPub"/> is the key the code was made from (self-certifying codes).</summary>
    public static bool FriendCodeMatches(string? code, ReadOnlySpan<byte> signPub) =>
        ParseFriendCode(code) is { } canonical &&
        CryptographicOperations.FixedTimeEquals(Encoding.ASCII.GetBytes(canonical), Encoding.ASCII.GetBytes(FriendCode(signPub)));

    // ---------------------------------------------------------------- 1.3 KDFs

    /// <summary>Tests only: run the symmetric primitives in BouncyCastle instead of the class library.</summary>
    internal static bool ForceManagedSymmetric;
    private static bool _bclAesBroken, _bclHkdfBroken, _bclPbkdf2Broken;

    /// <summary>HKDF-SHA256 (RFC 5869).</summary>
    public static byte[] Hkdf(ReadOnlySpan<byte> ikm, ReadOnlySpan<byte> salt, ReadOnlySpan<byte> info, int length)
    {
        if (!ForceManagedSymmetric && !_bclHkdfBroken)
        {
            try
            {
                var okm = new byte[length];
                HKDF.DeriveKey(HashAlgorithmName.SHA256, ikm, okm, salt, info);
                return okm;
            }
            catch (Exception e) when (e is PlatformNotSupportedException or CryptographicException) { _bclHkdfBroken = true; }
        }
        var generator = new HkdfBytesGenerator(new Sha256Digest());
        generator.Init(new HkdfParameters(ikm.ToArray(), salt.ToArray(), info.ToArray()));
        var result = new byte[length];
        generator.GenerateBytes(result, 0, length);
        return result;
    }

    /// <summary>HKDF-Expand with <paramref name="prk"/> taken as the pseudo-random key directly.</summary>
    public static byte[] HkdfExpand(ReadOnlySpan<byte> prk, ReadOnlySpan<byte> info, int length)
    {
        if (!ForceManagedSymmetric && !_bclHkdfBroken)
        {
            try
            {
                var okm = new byte[length];
                HKDF.Expand(HashAlgorithmName.SHA256, prk, okm, info);
                return okm;
            }
            catch (Exception e) when (e is PlatformNotSupportedException or CryptographicException) { _bclHkdfBroken = true; }
        }
        var generator = new HkdfBytesGenerator(new Sha256Digest());
        generator.Init(HkdfParameters.SkipExtractParameters(prk.ToArray(), info.ToArray()));
        var result = new byte[length];
        generator.GenerateBytes(result, 0, length);
        return result;
    }

    /// <summary>PBKDF2-HMAC-SHA256.</summary>
    public static byte[] Pbkdf2(ReadOnlySpan<byte> password, ReadOnlySpan<byte> salt, int iterations, int length)
    {
        if (!ForceManagedSymmetric && !_bclPbkdf2Broken)
        {
            try { return Rfc2898DeriveBytes.Pbkdf2(password, salt, iterations, HashAlgorithmName.SHA256, length); }
            catch (Exception e) when (e is PlatformNotSupportedException or CryptographicException) { _bclPbkdf2Broken = true; }
        }
        var generator = new Pkcs5S2ParametersGenerator(new Sha256Digest());
        generator.Init(password.ToArray(), salt.ToArray(), iterations);
        return ((KeyParameter)generator.GenerateDerivedMacParameters(length * 8)).GetKey();
    }

    // ---------------------------------------------------------------- 1.4 AEAD

    /// <summary>aad = "nw" || u8(1) || u8(kind) || context(16) || recipient(16); null context / recipient = 16 zero bytes.</summary>
    public static byte[] Aad(AeadKind kind, ReadOnlySpan<byte> context, ReadOnlySpan<byte> recipient)
    {
        if (context.Length is not (0 or 16) || recipient.Length is not (0 or 16)) throw new ArgumentException("AAD ids are 16 bytes");
        var aad = new byte[AadLength];
        aad[0] = (byte)'n';
        aad[1] = (byte)'w';
        aad[2] = 1;
        aad[3] = (byte)kind;
        context.CopyTo(aad.AsSpan(4));
        recipient.CopyTo(aad.AsSpan(20));
        return aad;
    }

    /// <summary>AES-256-GCM with a fresh random nonce: nonce(12) || ciphertext || tag(16).</summary>
    public static byte[] AeadSeal(ReadOnlySpan<byte> key, ReadOnlySpan<byte> aad, ReadOnlySpan<byte> plaintext) =>
        AeadSeal(key, aad, plaintext, RandomNumberGenerator.GetBytes(NonceLength));

    /// <summary>The same with a given nonce: the vectors only. Never reuse a nonce under one key.</summary>
    internal static byte[] AeadSeal(ReadOnlySpan<byte> key, ReadOnlySpan<byte> aad, ReadOnlySpan<byte> plaintext, ReadOnlySpan<byte> nonce)
    {
        if (key.Length != 32 || nonce.Length != NonceLength) throw new ArgumentException("AES-256-GCM needs a 32-byte key and a 12-byte nonce");
        var sealed_ = new byte[NonceLength + plaintext.Length + TagLength];
        nonce.CopyTo(sealed_);
        if (!ForceManagedSymmetric && !_bclAesBroken && AesGcm.IsSupported)
        {
            try
            {
                using var aes = new AesGcm(key, TagLength);
                aes.Encrypt(nonce, plaintext, sealed_.AsSpan(NonceLength, plaintext.Length), sealed_.AsSpan(NonceLength + plaintext.Length), aad);
                return sealed_;
            }
            catch (Exception e) when (e is PlatformNotSupportedException or CryptographicException) { _bclAesBroken = true; }
        }
        var gcm = new GcmBlockCipher(new AesEngine());
        gcm.Init(true, new AeadParameters(new KeyParameter(key.ToArray()), TagLength * 8, nonce.ToArray(), aad.ToArray()));
        var output = new byte[gcm.GetOutputSize(plaintext.Length)];
        var n = gcm.ProcessBytes(plaintext.ToArray(), 0, plaintext.Length, output, 0);
        gcm.DoFinal(output, n);
        output.CopyTo(sealed_, NonceLength);
        return sealed_;
    }

    /// <summary>The plaintext of nonce || ciphertext || tag, or null when it does not authenticate (wrong key, kind, ids or a
    /// changed byte) or is shorter than nonce + tag.</summary>
    public static byte[]? AeadOpen(ReadOnlySpan<byte> key, ReadOnlySpan<byte> aad, ReadOnlySpan<byte> sealed_)
    {
        if (key.Length != 32 || sealed_.Length < NonceLength + TagLength) return null;
        var length = sealed_.Length - NonceLength - TagLength;
        var nonce = sealed_[..NonceLength];
        var cipher = sealed_.Slice(NonceLength, length);
        var tag = sealed_[(NonceLength + length)..];
        if (!ForceManagedSymmetric && !_bclAesBroken && AesGcm.IsSupported)
        {
            try
            {
                var plain = new byte[length];
                using var aes = new AesGcm(key, TagLength);
                aes.Decrypt(nonce, cipher, tag, plain, aad);
                return plain;
            }
            catch (AuthenticationTagMismatchException) { return null; }
            catch (Exception e) when (e is PlatformNotSupportedException or CryptographicException) { _bclAesBroken = true; }
        }
        try
        {
            var gcm = new GcmBlockCipher(new AesEngine());
            gcm.Init(false, new AeadParameters(new KeyParameter(key.ToArray()), TagLength * 8, nonce.ToArray(), aad.ToArray()));
            var input = sealed_[NonceLength..].ToArray();
            var output = new byte[gcm.GetOutputSize(input.Length)];
            var n = gcm.ProcessBytes(input, 0, input.Length, output, 0);
            gcm.DoFinal(output, n);
            return output;
        }
        catch (Org.BouncyCastle.Crypto.InvalidCipherTextException) { return null; }
    }

    public static byte[] AeadSeal(ReadOnlySpan<byte> key, AeadKind kind, ReadOnlySpan<byte> context, ReadOnlySpan<byte> recipient,
        ReadOnlySpan<byte> plaintext) => AeadSeal(key, Aad(kind, context, recipient), plaintext);

    public static byte[]? AeadOpen(ReadOnlySpan<byte> key, AeadKind kind, ReadOnlySpan<byte> context, ReadOnlySpan<byte> recipient,
        ReadOnlySpan<byte> sealed_) => AeadOpen(key, Aad(kind, context, recipient), sealed_);

    // ---------------------------------------------------------------- 1.5 seal to a public ECDH key

    /// <summary>e_pub(65) || AEAD(HKDF(ECDH(e, R), e_pub || R_pub, "nw-seal-v1", 32), aad, plaintext) with a fresh ephemeral e.</summary>
    public static byte[] Seal(byte[] recipientPub, AeadKind kind, ReadOnlySpan<byte> context, ReadOnlySpan<byte> recipient,
        ReadOnlySpan<byte> plaintext)
    {
        var (ePriv, _) = P256.Current.NewKeyPair();
        try { return Seal(recipientPub, kind, context, recipient, plaintext, ePriv, RandomNumberGenerator.GetBytes(NonceLength)); }
        finally { CryptographicOperations.ZeroMemory(ePriv); }
    }

    /// <summary>The vectors only: a given ephemeral key and nonce.</summary>
    internal static byte[] Seal(byte[] recipientPub, AeadKind kind, ReadOnlySpan<byte> context, ReadOnlySpan<byte> recipient,
        ReadOnlySpan<byte> plaintext, byte[] ephemeralPriv, ReadOnlySpan<byte> nonce)
    {
        if (!P256.IsValidPublic(recipientPub)) throw new CryptographicException("not a P-256 public key");
        var ePub = P256.PublicOf(ephemeralPriv);
        var key = SealKey(P256.Current.Agree(ephemeralPriv, recipientPub), ePub, recipientPub);
        try { return Concat(ePub, AeadSeal(key, Aad(kind, context, recipient), plaintext, nonce)); }
        finally { CryptographicOperations.ZeroMemory(key); }
    }

    /// <summary>The plaintext, or null: too short, an e_pub that is not a curve point, or no authentication.</summary>
    public static byte[]? Open(byte[] recipientPriv, AeadKind kind, ReadOnlySpan<byte> context, ReadOnlySpan<byte> recipient,
        ReadOnlySpan<byte> sealed_)
    {
        if (sealed_.Length < P256.PublicLength + NonceLength + TagLength) return null;
        var ePub = sealed_[..P256.PublicLength].ToArray();
        if (!P256.IsValidPublic(ePub)) return null;
        var key = SealKey(P256.Current.Agree(recipientPriv, ePub), ePub, P256.PublicOf(recipientPriv));
        try { return AeadOpen(key, Aad(kind, context, recipient), sealed_[P256.PublicLength..]); }
        finally { CryptographicOperations.ZeroMemory(key); }
    }

    private static byte[] SealKey(byte[] shared, byte[] ePub, byte[] recipientPub)
    {
        try { return Hkdf(shared, Concat(ePub, recipientPub), Ascii("nw-seal-v1"), 32); }
        finally { CryptographicOperations.ZeroMemory(shared); }
    }

    // ---------------------------------------------------------------- 1.6 friend channel key

    /// <summary>k_AB = HKDF(ECDH(A.dh_priv, B.dh_pub), SHA-256(lo || hi of the two sign_pubs), "nightwatch/friend/v1", 32).
    /// The caller has checked B's dh_sig against B's sign_pub.</summary>
    public static byte[] FriendKey(byte[] ownDhPriv, byte[] ownSignPub, byte[] peerDhPub, byte[] peerSignPub)
    {
        var lowFirst = ownSignPub.AsSpan().SequenceCompareTo(peerSignPub) <= 0;
        var salt = SHA256.HashData(lowFirst ? Concat(ownSignPub, peerSignPub) : Concat(peerSignPub, ownSignPub));
        var shared = P256.Current.Agree(ownDhPriv, peerDhPub);
        try { return Hkdf(shared, salt, Ascii("nightwatch/friend/v1"), 32); }
        finally { CryptographicOperations.ZeroMemory(shared); }
    }

    // ---------------------------------------------------------------- 1.7 friend status

    /// <summary>A status frame's parts: the body once, and one 60-byte wrap of the content key per friend key_id.</summary>
    public sealed record StatusFrame(byte[] Body, IReadOnlyDictionary<string, byte[]> Wraps);

    /// <summary>body = AEAD(ck, aad(5, sender, 0), json); wrap_F = AEAD(k_AF, aad(6, sender, F.key_id), ck). Wraps are keyed
    /// by the friend's key_id in b64u.</summary>
    public static StatusFrame SealStatus(byte[] senderKeyId, ReadOnlySpan<byte> statusJson,
        IEnumerable<(byte[] FriendKeyId, byte[] ChannelKey)> friends)
    {
        var ck = RandomNumberGenerator.GetBytes(32);
        try
        {
            var body = AeadSeal(ck, AeadKind.StatusBody, senderKeyId, default, statusJson);
            var wraps = new Dictionary<string, byte[]>(StringComparer.Ordinal);
            foreach (var (friendKeyId, channelKey) in friends)
                wraps[B64u.Encode(friendKeyId)] = AeadSeal(channelKey, AeadKind.StatusWrap, senderKeyId, friendKeyId, ck);
            return new StatusFrame(body, wraps);
        }
        finally { CryptographicOperations.ZeroMemory(ck); }
    }

    /// <summary>The status JSON a friend sent us, or null: the wrap is ours (our key_id), opened with our channel key to the
    /// sender, then the body with the content key.</summary>
    public static byte[]? OpenStatus(byte[] senderKeyId, byte[] ownKeyId, byte[] channelKey, ReadOnlySpan<byte> wrap, ReadOnlySpan<byte> body)
    {
        if (wrap.Length != NonceLength + 32 + TagLength) return null;
        var ck = AeadOpen(channelKey, AeadKind.StatusWrap, senderKeyId, ownKeyId, wrap);
        if (ck == null) return null;
        try { return AeadOpen(ck, AeadKind.StatusBody, senderKeyId, default, body); }
        finally { CryptographicOperations.ZeroMemory(ck); }
    }

    // ---------------------------------------------------------------- 1.8 mailbox id and key

    /// <summary>The mailbox of a party code: Id (16 bytes, what the Worker sees) and Key (32 bytes, the outer layer, never sent).
    /// <paramref name="secret"/> is the code's secret (6 bytes, or 4 with a password); the password is NFC-normalised here.
    /// Costs one PBKDF2 at 600,000 iterations: call it off the UI thread.</summary>
    public static (byte[] Id, byte[] Key) Mailbox(ReadOnlySpan<byte> secret, int port, string? password)
    {
        var master = MailboxMaster(secret, port, password);
        try { return (HkdfExpand(master, Ascii("id"), 16), HkdfExpand(master, Ascii("aead"), 32)); }
        finally { CryptographicOperations.ZeroMemory(master); }
    }

    internal static byte[] MailboxMaster(ReadOnlySpan<byte> secret, int port, string? password, int iterations = Pbkdf2Iterations)
    {
        var input = MailboxInput(secret, port, password);
        try { return Pbkdf2(input, Ascii("nightwatch/mailbox/v1"), iterations, 32); }
        finally { CryptographicOperations.ZeroMemory(input); }
    }

    /// <summary>P = u8(len(secret)) || secret || u16be(port) || u16be(len(pw)) || pw, pw = UTF-8 of NFC(password).</summary>
    internal static byte[] MailboxInput(ReadOnlySpan<byte> secret, int port, string? password)
    {
        if (secret.Length is not (4 or 6)) throw new ArgumentException("a party code's secret is 4 or 6 bytes");
        if (port is < 1 or > 65535) throw new ArgumentException("port out of range");
        var pw = PasswordBytes(password);
        if (pw.Length > 0xffff) throw new ArgumentException("password too long");
        var input = new byte[1 + secret.Length + 2 + 2 + pw.Length];
        input[0] = (byte)secret.Length;
        secret.CopyTo(input.AsSpan(1));
        BinaryPrimitives.WriteUInt16BigEndian(input.AsSpan(1 + secret.Length), (ushort)port);
        BinaryPrimitives.WriteUInt16BigEndian(input.AsSpan(3 + secret.Length), (ushort)pw.Length);
        pw.CopyTo(input, 5 + secret.Length);
        CryptographicOperations.ZeroMemory(pw);
        return input;
    }

    /// <summary>UTF-8 of NFC(password); "" for none. A password with a lone surrogate cannot be normalised: refused.</summary>
    public static byte[] PasswordBytes(string? password)
    {
        if (string.IsNullOrEmpty(password)) return Array.Empty<byte>();
        return new UTF8Encoding(false, true).GetBytes(password.Normalize(NormalizationForm.FormC));
    }

    // ---------------------------------------------------------------- 1.9 host hello

    /// <summary>sig = Sign(sign_priv, "nw-hello-v1" || mbox || sess_pub || u64be(t)).</summary>
    public static byte[] HelloSignedBytes(ReadOnlySpan<byte> mbox, ReadOnlySpan<byte> sessPub, long t)
    {
        if (mbox.Length != 16 || sessPub.Length != P256.PublicLength) throw new ArgumentException("hello fields have the wrong length");
        return Concat(Ascii("nw-hello-v1"), mbox.ToArray(), sessPub.ToArray(), U64(t));
    }

    /// <summary>The slot owner's proof on the hello post and on take: "nw-mbox-own-v1" || mbox || u64be(ts) || nonce. Section 1
    /// leaves the nonce's size open; the Worker's routes take 16 bytes (its schema b16), so 16 it is.</summary>
    public static byte[] MailboxOwnerSignedBytes(ReadOnlySpan<byte> mbox, long ts, ReadOnlySpan<byte> nonce)
    {
        if (mbox.Length != 16 || nonce.Length != 16) throw new ArgumentException("owner proof fields have the wrong length");
        return Concat(Ascii("nw-mbox-own-v1"), mbox.ToArray(), U64(ts), nonce.ToArray());
    }

    /// <summary>The lobby row's session key signature (the Worker's lobby, PROTOCOL section 5 as its nwcrypto.js has it; not
    /// in section 1): "nw-lobby-v1" || row_id(16) || sess_pub(65).</summary>
    public static byte[] LobbySessionSignedBytes(ReadOnlySpan<byte> rowId, ReadOnlySpan<byte> sessPub)
    {
        if (rowId.Length != 16 || sessPub.Length != P256.PublicLength) throw new ArgumentException("lobby fields have the wrong length");
        return Concat(Ascii("nw-lobby-v1"), rowId.ToArray(), sessPub.ToArray());
    }

    // ---------------------------------------------------------------- 1.10 signed HTTP calls

    /// <summary>"nw-http-v1\n" method "\n" path "\n" ts "\n" nonce_b64u "\n" hex(SHA-256(body)) "\n" key_id_b64u, as UTF-8.
    /// Method and path are used exactly as given (the Worker defines their form).</summary>
    public static byte[] HttpSignedBytes(string method, string path, long ts, string nonceB64u, ReadOnlySpan<byte> body, string keyIdB64u)
    {
        if (method.Contains('\n') || path.Contains('\n')) throw new ArgumentException("method or path holds a line break");
        var text = "nw-http-v1\n" + method + "\n" + path + "\n" + ts.ToString(System.Globalization.CultureInfo.InvariantCulture) + "\n" +
                   nonceB64u + "\n" + Convert.ToHexString(SHA256.HashData(body)).ToLowerInvariant() + "\n" + keyIdB64u;
        return Encoding.UTF8.GetBytes(text);
    }

    /// <summary>The NW-Sig header value "1.&lt;key_id&gt;.&lt;ts&gt;.&lt;nonce&gt;.&lt;sig&gt;" for a call (fresh 16-byte nonce).</summary>
    public static string HttpSignature(byte[] signPriv, byte[] keyId, string method, string path, long ts, ReadOnlySpan<byte> body) =>
        HttpSignature(signPriv, keyId, method, path, ts, body, RandomNumberGenerator.GetBytes(16));

    internal static string HttpSignature(byte[] signPriv, byte[] keyId, string method, string path, long ts, ReadOnlySpan<byte> body,
        byte[] nonce)
    {
        var keyIdText = B64u.Encode(keyId);
        var nonceText = B64u.Encode(nonce);
        var sig = P256.Current.Sign(signPriv, HttpSignedBytes(method, path, ts, nonceText, body, keyIdText));
        return "1." + keyIdText + "." + ts.ToString(System.Globalization.CultureInfo.InvariantCulture) + "." + nonceText + "." + B64u.Encode(sig);
    }

    /// <summary>Verifies an NW-Sig header against the signer's sign_pub (whose key_id must be the header's). Timing windows and
    /// nonce memory are the server's; this checks the form and the signature only.</summary>
    public static bool VerifyHttpSignature(string header, byte[] signPub, string method, string path, ReadOnlySpan<byte> body)
    {
        var parts = header.Split('.');
        if (parts.Length != 5 || parts[0] != "1") return false;
        if (B64u.Decode(parts[1], KeyIdLength) is not { } keyId || !CryptographicOperations.FixedTimeEquals(keyId, KeyId(signPub))) return false;
        if (parts[2].Length is 0 or > 19 || parts[2].Any(c => c is < '0' or > '9') || (parts[2].Length > 1 && parts[2][0] == '0') ||
            !long.TryParse(parts[2], System.Globalization.NumberStyles.None, System.Globalization.CultureInfo.InvariantCulture, out var ts)) return false;
        if (B64u.Decode(parts[3], 16) == null || B64u.Decode(parts[4], P256.SignatureLength) is not { } sig) return false;
        return P256.Current.Verify(signPub, HttpSignedBytes(method, path, ts, parts[3], body, parts[1]), sig);
    }

    // ---------------------------------------------------------------- 1.11 WebSocket challenge

    /// <summary>sig = Sign(sign_priv, "nw-ws-v1" || nonce(32) || key_id).</summary>
    public static byte[] WsSignedBytes(ReadOnlySpan<byte> nonce, ReadOnlySpan<byte> keyId)
    {
        if (nonce.Length != 32 || keyId.Length != KeyIdLength) throw new ArgumentException("challenge fields have the wrong length");
        return Concat(Ascii("nw-ws-v1"), nonce.ToArray(), keyId.ToArray());
    }

    /// <summary>The answer frame {"type":"auth","key_id","sig"} to a challenge frame, or null when the frame is not exactly a
    /// challenge with a 32-byte nonce.</summary>
    public static string? AnswerChallenge(string challengeFrame, byte[] signPriv, byte[] keyId)
    {
        if (StrictJson.Parse(challengeFrame, 512) is not { } frame || frame.Count != 2 ||
            frame.Str("type") != "challenge" || frame.Bytes("nonce", 32) is not { } nonce) return null;
        var sig = P256.Current.Sign(signPriv, WsSignedBytes(nonce, keyId));
        return System.Text.Json.JsonSerializer.Serialize(new { type = "auth", key_id = B64u.Encode(keyId), sig = B64u.Encode(sig) });
    }

    // ---------------------------------------------------------------- 1.12 password gate

    /// <summary>K_pw = PBKDF2(UTF-8 NFC(password), "nightwatch/gate/v1" || row_salt(16), 600000, 32). Slow: off the UI thread.</summary>
    public static byte[] GateKey(string password, ReadOnlySpan<byte> rowSalt)
    {
        if (rowSalt.Length != 16) throw new ArgumentException("row salt is 16 bytes");
        return Pbkdf2(PasswordBytes(password), Concat(Ascii("nightwatch/gate/v1"), rowSalt.ToArray()), Pbkdf2Iterations, 32);
    }

    /// <summary>answer = HMAC-SHA256(K_pw, "nw-gate-v1" || nonce(32) || guest key_id || row_id(16)).</summary>
    public static byte[] GateAnswer(ReadOnlySpan<byte> gateKey, ReadOnlySpan<byte> nonce, ReadOnlySpan<byte> guestKeyId, ReadOnlySpan<byte> rowId)
    {
        if (nonce.Length != 32 || guestKeyId.Length != KeyIdLength || rowId.Length != 16) throw new ArgumentException("gate fields have the wrong length");
        return HMACSHA256.HashData(gateKey, Concat(Ascii("nw-gate-v1"), nonce.ToArray(), guestKeyId.ToArray(), rowId.ToArray()));
    }

    /// <summary>The host's check of a guest's answer, in fixed time.</summary>
    public static bool GateAnswerMatches(ReadOnlySpan<byte> gateKey, ReadOnlySpan<byte> nonce, ReadOnlySpan<byte> guestKeyId,
        ReadOnlySpan<byte> rowId, ReadOnlySpan<byte> answer) =>
        answer.Length == 32 && CryptographicOperations.FixedTimeEquals(GateAnswer(gateKey, nonce, guestKeyId, rowId), answer);

    // ---------------------------------------------------------------- helpers

    internal static byte[] Ascii(string text) => Encoding.ASCII.GetBytes(text);

    internal static byte[] U64(long value)
    {
        var bytes = new byte[8];
        BinaryPrimitives.WriteUInt64BigEndian(bytes, (ulong)value);
        return bytes;
    }

    internal static byte[] Concat(params byte[][] parts)
    {
        var result = new byte[parts.Sum(p => p.Length)];
        var at = 0;
        foreach (var part in parts)
        {
            part.CopyTo(result, at);
            at += part.Length;
        }
        return result;
    }

    /// <summary>Fixed-time equality of two byte strings (length is not secret).</summary>
    public static bool Same(ReadOnlySpan<byte> a, ReadOnlySpan<byte> b) => CryptographicOperations.FixedTimeEquals(a, b);
}

/// <summary>Strict base64url without padding (RFC 4648 section 5): only A-Z a-z 0-9 - _, no '=', no white space, canonical
/// (unused trailing bits zero), and, where a length is named, exactly that many bytes.</summary>
public static class B64u
{
    public static string Encode(ReadOnlySpan<byte> data) =>
        Convert.ToBase64String(data).TrimEnd('=').Replace('+', '-').Replace('/', '_');

    /// <summary>The bytes, or null for anything that is not strict b64u of exactly <paramref name="length"/> bytes
    /// (-1: any length).</summary>
    public static byte[]? Decode(string? text, int length = -1)
    {
        if (text == null || text.Length % 4 == 1) return null;
        if (length >= 0 && text.Length != (length * 4 + 2) / 3) return null;
        if (text.Length > 1 << 20) return null;
        foreach (var c in text)
            if (!(c is >= 'A' and <= 'Z' or >= 'a' and <= 'z' or >= '0' and <= '9' or '-' or '_')) return null;
        var padded = text.Replace('-', '+').Replace('_', '/') + (text.Length % 4) switch { 2 => "==", 3 => "=", _ => "" };
        byte[] bytes;
        try { bytes = Convert.FromBase64String(padded); }
        catch (FormatException) { return null; }
        if (length >= 0 && bytes.Length != length) return null;
        return Encode(bytes) == text ? bytes : null;  // canonical: no stray bits in the last symbol
    }
}
