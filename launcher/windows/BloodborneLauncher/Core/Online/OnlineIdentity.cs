using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json.Nodes;

namespace BloodborneLauncher.Core.Online;

/// <summary>How the identity came to be at this start, for the UI.</summary>
public enum IdentityLoad
{
    /// <summary>Both copies were good and equal.</summary>
    Loaded,
    /// <summary>One copy was good; the other (missing, damaged or another user's / PC's) was rewritten from it.</summary>
    Repaired,
    /// <summary>No copy existed: a first start.</summary>
    Created,
    /// <summary>Copies existed but none could be read: a new identity replaced them (the UI says friends must add it again).
    /// The unreadable files are kept beside as *.damaged.</summary>
    Recreated,
    /// <summary>The keys could not be protected for this user (no DPAPI): the identity lives for this run only.</summary>
    NotSaved,
}

/// <summary>This PC's online identity (friends.md D "Identity"; friends-security.md 4 D): a P-256 signing pair and an ECDH
/// pair, the ECDH key signed by the signing key. One per PC and launcher config dir, no logins, no export. The private keys
/// are wrapped with <see cref="Secret"/> (DPAPI, this Windows user), so copied files do not open for another user or PC and
/// count as damaged. Two copies, each with a SHA-256 checksum, written atomically: the launcher config dir (which follows
/// BB_LAUNCHER_CONFIG_DIR) and a second one (%LOCALAPPDATA%\nightwatch, or "backup" under BB_LAUNCHER_CONFIG_DIR so two
/// launchers on one PC never repair themselves into one identity). The first good copy wins and the other is repaired.
/// Private keys never leave this object except signed or agreed values; ToString shows the friend code only.</summary>
public sealed class OnlineIdentity
{
    public const string FileName = "online-identity.json";
    private const string Header = "nw-identity-v1 ";
    private const int MaxFile = 16 * 1024;

    private readonly byte[] _signPriv, _dhPriv;

    public byte[] SignPub { get; }
    public byte[] DhPub { get; }
    public byte[] DhSig { get; }
    public byte[] KeyId { get; }
    public string FriendCode { get; }
    public IdentityLoad How { get; private set; }

    private OnlineIdentity(byte[] signPriv, byte[] dhPriv, byte[]? dhSig = null)
    {
        _signPriv = signPriv;
        _dhPriv = dhPriv;
        SignPub = P256.PublicOf(signPriv);
        DhPub = P256.PublicOf(dhPriv);
        DhSig = dhSig ?? OnlineCrypto.SignDh(signPriv, DhPub);
        KeyId = OnlineCrypto.KeyId(SignPub);
        FriendCode = OnlineCrypto.FriendCode(SignPub);
    }

    /// <summary>Tests and vector generation: an identity from known private keys, never saved.</summary>
    internal static OnlineIdentity FromKeys(byte[] signPriv, byte[] dhPriv) => new(signPriv.ToArray(), dhPriv.ToArray()) { How = IdentityLoad.NotSaved };

    internal static OnlineIdentity New()
    {
        var (signPriv, _) = P256.Current.NewKeyPair();
        var (dhPriv, _) = P256.Current.NewKeyPair();
        return new OnlineIdentity(signPriv, dhPriv);
    }

    public override string ToString() => "online identity " + FriendCode;

    // ---------------------------------------------------------------- what the keys do

    public byte[] Sign(ReadOnlySpan<byte> data) => P256.Current.Sign(_signPriv, data);

    /// <summary>The channel key to a friend (PROTOCOL 1.6), or null when the friend's dh_pub is not signed by its sign_pub.</summary>
    public byte[]? FriendKey(byte[] peerSignPub, byte[] peerDhPub, byte[] peerDhSig) =>
        OnlineCrypto.VerifyDh(peerSignPub, peerDhPub, peerDhSig) ? OnlineCrypto.FriendKey(_dhPriv, SignPub, peerDhPub, peerSignPub) : null;

    /// <summary>Opens a blob sealed to our dh_pub (PROTOCOL 1.5); null when it does not open.</summary>
    public byte[]? Open(AeadKind kind, ReadOnlySpan<byte> context, ReadOnlySpan<byte> recipient, ReadOnlySpan<byte> sealed_) =>
        OnlineCrypto.Open(_dhPriv, kind, context, recipient, sealed_);

    /// <summary>The NW-Sig header for a signed call (PROTOCOL 1.10).</summary>
    public string HttpSignature(string method, string path, long ts, ReadOnlySpan<byte> body) =>
        OnlineCrypto.HttpSignature(_signPriv, KeyId, method, path, ts, body);

    /// <summary>The auth frame for the server's challenge frame (PROTOCOL 1.11), or null for a malformed challenge.</summary>
    public string? AnswerChallenge(string challengeFrame) => OnlineCrypto.AnswerChallenge(challengeFrame, _signPriv, KeyId);

    /// <summary>The slot owner's signature on a hello post (PROTOCOL 1.9).</summary>
    public byte[] SignMailboxOwner(byte[] mbox, long ts, byte[] nonce) => Sign(OnlineCrypto.MailboxOwnerSignedBytes(mbox, ts, nonce));

    // ---------------------------------------------------------------- where it lives

    /// <summary>The two copies: (config dir, second copy). With BB_LAUNCHER_CONFIG_DIR set both sit under that folder.</summary>
    public static (string Primary, string Backup) Locations(string configDir, bool configDirFromEnvironment, string localAppData) =>
        (Path.Combine(configDir, FileName),
         configDirFromEnvironment ? Path.Combine(configDir, "backup", FileName) : Path.Combine(localAppData, "nightwatch", FileName));

    public static (string Primary, string Backup) DefaultLocations() =>
        Locations(Paths.ConfigDir, Environment.GetEnvironmentVariable("BB_LAUNCHER_CONFIG_DIR") is { Length: > 0 },
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData));

    public static OnlineIdentity LoadOrCreate()
    {
        var (primary, backup) = DefaultLocations();
        return LoadOrCreate(primary, backup);
    }

    /// <summary>Reads the identity from the first good copy and repairs the other; makes a new one when neither is good.
    /// Serialised across launchers on the same files by a named mutex.</summary>
    public static OnlineIdentity LoadOrCreate(string primaryFile, string backupFile)
    {
        var name = @"Local\NightwatchOnlineIdentity-" +
                   Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(Path.GetFullPath(primaryFile).ToUpperInvariant())))[..32];
        using var turn = new Mutex(false, name);
        var held = false;
        try
        {
            try { held = turn.WaitOne(TimeSpan.FromSeconds(10)); }
            catch (AbandonedMutexException) { held = true; }
            return LoadLocked(primaryFile, backupFile);
        }
        finally { if (held) turn.ReleaseMutex(); }
    }

    private static OnlineIdentity LoadLocked(string primaryFile, string backupFile)
    {
        var (primaryText, primary) = Read(primaryFile);
        var (backupText, backup) = Read(backupFile);
        if (primary != null)
        {
            primary.How = IdentityLoad.Loaded;
            if (backup == null || backupText != primaryText)
            {
                Replace(backupFile, primaryText!, backupText != null);
                primary.How = IdentityLoad.Repaired;
            }
            return primary;
        }
        if (backup != null)
        {
            Replace(primaryFile, backupText!, primaryText != null);
            backup.How = IdentityLoad.Repaired;
            return backup;
        }
        var fresh = New();
        var text = fresh.Serialize();
        if (text == null)
        {
            fresh.How = IdentityLoad.NotSaved;
            return fresh;
        }
        var saved = Replace(primaryFile, text, primaryText != null) | Replace(backupFile, text, backupText != null);
        fresh.How = !saved ? IdentityLoad.NotSaved : primaryText != null || backupText != null ? IdentityLoad.Recreated : IdentityLoad.Created;
        return fresh;
    }

    /// <summary>The file's text (null when missing or unreadable as a file) and the identity in it (null when damaged, not ours,
    /// or another user's / PC's).</summary>
    private static (string? Text, OnlineIdentity? Identity) Read(string file)
    {
        string text;
        try
        {
            if (!File.Exists(file)) return (null, null);
            if (new FileInfo(file).Length > MaxFile) return ("", null);
            text = File.ReadAllText(file, new UTF8Encoding(false, true));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or DecoderFallbackException) { return ("", null); }
        return (text, Parse(text));
    }

    internal static OnlineIdentity? Parse(string text)
    {
        var lines = text.Split('\n');
        if (lines.Length is not (2 or 3) || lines.Length == 3 && lines[2].Length != 0) return null;
        if (!lines[0].StartsWith(Header, StringComparison.Ordinal) || lines[0].Length != Header.Length + 64) return null;
        byte[] sum;
        try { sum = Convert.FromHexString(lines[0][Header.Length..]); }
        catch (FormatException) { return null; }
        if (!OnlineCrypto.Same(sum, SHA256.HashData(Encoding.UTF8.GetBytes(lines[1])))) return null;
        var json = StrictJson.Parse(lines[1], MaxFile);
        if (json == null || !json.HasExactly("sign_pub", "dh_pub", "dh_sig", "sign_priv", "dh_priv")) return null;
        if (json.Bytes("sign_pub", P256.PublicLength) is not { } signPub || json.Bytes("dh_pub", P256.PublicLength) is not { } dhPub ||
            json.Bytes("dh_sig", P256.SignatureLength) is not { } dhSig) return null;
        var signPriv = Unwrap(json.Str("sign_priv"));
        var dhPriv = Unwrap(json.Str("dh_priv"));
        if (signPriv == null || dhPriv == null) return null;
        try
        {
            if (!OnlineCrypto.Same(P256.PublicOf(signPriv), signPub) || !OnlineCrypto.Same(P256.PublicOf(dhPriv), dhPub)) return null;
            if (!OnlineCrypto.VerifyDh(signPub, dhPub, dhSig)) return null;
            return new OnlineIdentity(signPriv, dhPriv, dhSig);
        }
        catch (CryptographicException) { return null; }
    }

    /// <summary>A Secret-wrapped private key: null unless it is wrapped and opens to 32 bytes for this user.</summary>
    private static byte[]? Unwrap(string? stored)
    {
        if (stored == null || !Secret.IsProtected(stored)) return null;  // never a plain key
        return B64u.Decode(Secret.Unprotect(stored), P256.PrivateLength);
    }

    /// <summary>The file text: the checksum line and the JSON line. Null when the keys cannot be wrapped for this user.</summary>
    internal string? Serialize()
    {
        var signPriv = Secret.Protect(B64u.Encode(_signPriv));
        var dhPriv = Secret.Protect(B64u.Encode(_dhPriv));
        if (!Secret.IsProtected(signPriv) || !Secret.IsProtected(dhPriv)) return null;
        var body = new JsonObject
        {
            ["sign_pub"] = B64u.Encode(SignPub),
            ["dh_pub"] = B64u.Encode(DhPub),
            ["dh_sig"] = B64u.Encode(DhSig),
            ["sign_priv"] = signPriv,
            ["dh_priv"] = dhPriv,
        }.ToJsonString();
        return Header + Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(body))).ToLowerInvariant() + "\n" + body + "\n";
    }

    /// <summary>Writes <paramref name="text"/> to <paramref name="file"/> atomically (temp file, flushed, then renamed over it).
    /// A file that was there but unreadable is kept as file.damaged first. False when it could not be written.</summary>
    private static bool Replace(string file, string text, bool keepOld)
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(file)!);
            if (keepOld && File.Exists(file)) File.Copy(file, file + ".damaged", true);
            var temp = file + ".tmp";
            using (var stream = new FileStream(temp, FileMode.Create, FileAccess.Write, FileShare.None, 4096, FileOptions.WriteThrough))
            {
                stream.Write(Encoding.UTF8.GetBytes(text));
                stream.Flush(true);
            }
            File.Move(temp, file, true);
            return true;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }
}
