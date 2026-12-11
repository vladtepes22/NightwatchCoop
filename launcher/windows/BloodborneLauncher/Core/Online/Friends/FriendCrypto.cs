using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace BloodborneLauncher.Core.Online.Friends;

/// <summary>A friend's public keys from the Worker, after the checks of PROTOCOL 2.3 (code recomputed, dh_sig verified),
/// with the channel key to it (1.6).</summary>
public sealed record FriendKeys(byte[] KeyId, byte[] SignPub, byte[] DhPub, byte[] ChannelKey)
{
    public string KeyIdHex => FriendCrypto.Hex(KeyId);
    public string Code => OnlineCrypto.FriendCode(SignPub);
}

/// <summary>The friends pieces of PROTOCOL section 1 for the client session's <see cref="IFriendsTransport"/>: key checks,
/// notes (kind 7), statuses (kinds 5 / 6, with the packed wraps of 3.2) and invites (kind 8). Pure: no network, no disk.</summary>
public static class FriendCrypto
{
    public static string Hex(ReadOnlySpan<byte> keyId) => Convert.ToHexString(keyId).ToLowerInvariant();

    /// <summary>A key id from its 32 lowercase hex characters (the game files' form), or null.</summary>
    public static byte[]? KeyIdOf(string? hex)
    {
        if (hex is not { Length: 32 } || hex.Any(c => c is not (>= '0' and <= '9' or >= 'a' and <= 'f'))) return null;
        return Convert.FromHexString(hex);
    }

    /// <summary>A friend's keys as the Worker returned them (b64u), checked: key_id = SHA-256(sign_pub)[0..16], the code
    /// recomputed (and equal to <paramref name="expectedCode"/> when one was pasted), dh_sig verified. Null on any mismatch.</summary>
    public static FriendKeys? Check(OnlineIdentity self, string? keyIdB64, string? signPubB64, string? dhPubB64, string? dhSigB64, string? expectedCode = null)
    {
        var keyId = B64u.Decode(keyIdB64, OnlineCrypto.KeyIdLength);
        var signPub = B64u.Decode(signPubB64, 65);
        var dhPub = B64u.Decode(dhPubB64, 65);
        var dhSig = B64u.Decode(dhSigB64, 64);
        if (keyId == null || signPub == null || dhPub == null || dhSig == null) return null;
        if (!P256.IsValidPublic(signPub) || !OnlineCrypto.Same(OnlineCrypto.KeyId(signPub), keyId)) return null;
        if (expectedCode != null && !OnlineCrypto.FriendCodeMatches(expectedCode, signPub)) return null;
        if (self.FriendKey(signPub, dhPub, dhSig) is not { } channel) return null;
        return new FriendKeys(keyId, signPub, dhPub, channel);
    }

    // ---------------------------------------------------------------- notes (kind 7)

    /// <summary>The note of a request or an accept: my name for the recipient, {"t","id","name"} under k_AB.</summary>
    public static byte[] SealNote(OnlineIdentity self, FriendKeys to, string myName, long nowMs)
    {
        var json = JsonSerializer.SerializeToUtf8Bytes(new JsonObject
        {
            ["t"] = nowMs,
            ["id"] = B64u.Encode(RandomNumberGenerator.GetBytes(OnlineCrypto.IdLength)),
            ["name"] = NameRules.Clean(myName),
        });
        return OnlineCrypto.AeadSeal(to.ChannelKey, AeadKind.FriendNote, self.KeyId, to.KeyId, json);
    }

    /// <summary>The cleaned name in a note from <paramref name="from"/> to me, or null when it does not open. Notes are kept by
    /// the Worker, so the age rule does not apply (the name is all they say).</summary>
    public static string? OpenNote(OnlineIdentity self, FriendKeys from, ReadOnlySpan<byte> note) => OpenNoteDated(self, from, note)?.Name;

    /// <summary>The same with the note's time (the sender's clock, Unix ms; 0 when it carries none): a note sent after a
    /// rename is newer than the name of an older status.</summary>
    public static (string Name, long T)? OpenNoteDated(OnlineIdentity self, FriendKeys from, ReadOnlySpan<byte> note)
    {
        var json = OnlineCrypto.AeadOpen(from.ChannelKey, AeadKind.FriendNote, from.KeyId, self.KeyId, note);
        if (json == null) return null;
        // strict: a note with a key twice or an unreadable string opens as no name (review T4: it broke the friends list)
        if (StrictJson.ParseNode(json, OnlineEnvelope.MaxPlaintext) is not { } o || StrictJson.NodeStr(o["name"]) is not { } name) return null;
        long t = 0;
        try { if (o["t"] is System.Text.Json.Nodes.JsonValue v && v.TryGetValue<long>(out var ms) && ms > 0) t = ms; }
        catch (Exception e) when (e is InvalidOperationException or FormatException) { }
        return (NameRules.Clean(name), t);
    }

    // ---------------------------------------------------------------- status (kinds 5 / 6)

    /// <summary>My status for my friends: the body once and one wrap per friend.</summary>
    public static OnlineCrypto.StatusFrame SealStatus(OnlineIdentity self, FriendStatus status, IEnumerable<FriendKeys> friends) =>
        OnlineCrypto.SealStatus(self.KeyId, status.ToJson(), friends.Select(f => (f.KeyId, f.ChannelKey)));

    /// <summary>The "wraps" strings of the status frames: entries key_id(16) || wrap(60), at most 100 per frame (the first
    /// goes with "status", the rest with "status_more").</summary>
    public static IReadOnlyList<string> PackWraps(OnlineCrypto.StatusFrame frame)
    {
        var entries = frame.Wraps.Select(p => (Id: B64u.Decode(p.Key, OnlineCrypto.KeyIdLength)!, Wrap: p.Value)).ToList();
        var packs = new List<string>();
        for (var i = 0; i < entries.Count; i += FriendLimits.WrapsPerFrame)
        {
            var chunk = entries.Skip(i).Take(FriendLimits.WrapsPerFrame).ToList();
            var bytes = new byte[chunk.Count * 76];
            for (var j = 0; j < chunk.Count; j++)
            {
                chunk[j].Id.CopyTo(bytes, j * 76);
                chunk[j].Wrap.CopyTo(bytes, j * 76 + 16);
            }
            packs.Add(B64u.Encode(bytes));
        }
        return packs;
    }

    /// <summary>A friend's status from a server "status" frame (its body and my wrap), or null.</summary>
    public static FriendStatus? OpenStatus(OnlineIdentity self, FriendKeys from, ReadOnlySpan<byte> wrap, ReadOnlySpan<byte> body) =>
        OnlineCrypto.OpenStatus(from.KeyId, self.KeyId, from.ChannelKey, wrap, body) is { } json ? FriendStatus.Parse(json) : null;

    // ---------------------------------------------------------------- invites (kind 8)

    public static byte[] SealInvite(OnlineIdentity self, FriendKeys to, Invite invite) =>
        OnlineCrypto.AeadSeal(to.ChannelKey, AeadKind.Invite, self.KeyId, to.KeyId, invite.ToJson());

    public static Invite? OpenInvite(OnlineIdentity self, FriendKeys from, ReadOnlySpan<byte> blob) =>
        OnlineCrypto.AeadOpen(from.ChannelKey, AeadKind.Invite, from.KeyId, self.KeyId, blob) is { } json ? Invite.Parse(json) : null;
}
