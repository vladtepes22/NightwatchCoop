using System.Buffers.Binary;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core.Online.Friends;

namespace BloodborneLauncher.Core.Online.Move;

/// <summary>A host-signed party message (kind 4): "come_along" (the host joins another party: its status with the code),
/// "no_room" (that party has no seat for this member).</summary>
public enum PartyMessageType { ComeAlong, NoRoom }

/// <param name="TargetKey">come_along: the key id (16 bytes) of the party's host as this host knows it (its friend): the member's
/// join expects that launcher to answer the party's mailbox (review S4), the way a join from the friends list does.</param>
public sealed record PartyMessage(PartyMessageType Type, byte[] Ref, string Host = "", string Target = "", FriendStatus? Party = null,
    byte[]? TargetKey = null)
{
    public string RefKey => B64u.Encode(Ref);
}

/// <summary>Why a party message was dropped (counted, never logged with content).</summary>
public enum PartyRefusal { Outer, NotSealedToUs, Json, Signature, Replay, Content }

/// <summary>
/// The blobs of "come along" (friends.md D; PROTOCOL.md 10) inside a party's mailbox, beside the guest codes of
/// <see cref="MailboxCrypto"/>: from the host (kind 4), Seal(J, 4, mbox, tag, {"t","id","msg","sig"}) where "msg" is b64u
/// of a JSON message ({"type":"come_along","ref","host","target","party":{status}[,"target_key"]},
/// {"type":"no_room","ref","host","target"}) and sig = ECDSA(host sign_priv, "nw-pmsg-v1" || mbox || tag || u64be(t) || id
/// || msg). The receiver checks the signature against the host key it pinned at the join (the hello it trusted), whatever
/// the seal says (friends-security.md 4 F), and drops anything else unseen. A come-along party must be a hosting status
/// with a code. Names are cleaned (<see cref="NameRules"/>).
/// </summary>
public static class PartyMessages
{
    /// <summary>The signed message's cap: the whole blob stays under the mailbox's 2048 bytes.</summary>
    public const int MaxMessageBytes = 1100;
    public static string TypeName(PartyMessageType type) => type switch
    {
        PartyMessageType.ComeAlong => "come_along",
        _ => "no_room",
    };

    public static byte[] SignedBytes(ReadOnlySpan<byte> mbox, ReadOnlySpan<byte> tag, long t, ReadOnlySpan<byte> id, ReadOnlySpan<byte> msg)
    {
        if (mbox.Length != 16 || tag.Length != 16 || id.Length != 16) throw new ArgumentException("party message fields have the wrong length");
        var prefix = Encoding.ASCII.GetBytes("nw-pmsg-v1");
        var all = new byte[prefix.Length + 16 + 16 + 8 + 16 + msg.Length];
        var span = all.AsSpan();
        prefix.CopyTo(span);
        mbox.CopyTo(span[prefix.Length..]);
        tag.CopyTo(span[(prefix.Length + 16)..]);
        BinaryPrimitives.WriteInt64BigEndian(span[(prefix.Length + 32)..], t);
        id.CopyTo(span[(prefix.Length + 40)..]);
        msg.CopyTo(span[(prefix.Length + 56)..]);
        return all;
    }

    /// <summary>The message's JSON (fixed key order, only the keys its type uses).</summary>
    public static byte[] MessageJson(PartyMessage m)
    {
        if (m.Ref.Length != 16) throw new ArgumentException("a reference is 16 bytes");
        var o = new JsonObject { ["type"] = TypeName(m.Type), ["ref"] = B64u.Encode(m.Ref) };
        switch (m.Type)
        {
            case PartyMessageType.ComeAlong:
                o["host"] = NameRules.Clean(m.Host);
                o["target"] = NameRules.Clean(m.Target);
                o["party"] = JsonNode.Parse((m.Party ?? throw new ArgumentException("come along carries the party")).ToJson());
                if (m.TargetKey != null)
                    o["target_key"] = m.TargetKey.Length == OnlineCrypto.KeyIdLength ? B64u.Encode(m.TargetKey) : throw new ArgumentException("a key id is 16 bytes");
                break;
            case PartyMessageType.NoRoom:
                o["host"] = NameRules.Clean(m.Host);
                o["target"] = NameRules.Clean(m.Target);
                break;
        }
        var bytes = JsonSerializer.SerializeToUtf8Bytes(o);
        if (bytes.Length > MaxMessageBytes) throw new ArgumentException("the party message is too long for the mailbox");
        return bytes;
    }

    /// <summary>A message for one member (its J), signed by the host's identity and sealed to J.</summary>
    public static byte[] PartyBlob(MailboxKeys box, OnlineIdentity host, byte[] joinPub, PartyMessage message, long nowMs) =>
        PartyBlob(box, data => host.Sign(data), joinPub, message, nowMs);

    /// <summary>The same with any signer (tests forge with another key).</summary>
    public static byte[] PartyBlob(MailboxKeys box, Func<byte[], byte[]> sign, byte[] joinPub, PartyMessage message, long nowMs, bool signIt = true)
    {
        var tag = OnlineCrypto.Tag(joinPub);
        var msg = MessageJson(message);
        var id = System.Security.Cryptography.RandomNumberGenerator.GetBytes(OnlineCrypto.IdLength);
        var o = new JsonObject { ["t"] = nowMs, ["id"] = B64u.Encode(id), ["msg"] = B64u.Encode(msg) };
        if (signIt) o["sig"] = B64u.Encode(sign(SignedBytes(box.Id, tag, nowMs, id, msg)));
        var plain = Encoding.UTF8.GetBytes(o.ToJsonString());
        return MailboxCrypto.Outer(box, OnlineCrypto.Seal(joinPub, AeadKind.PartyMessage, box.Id, tag, plain));
    }

    /// <summary>A host-signed message for our tag, verified against <paramref name="hostSignPub"/> (the pinned host's key);
    /// null with the reason for anything else.</summary>
    public static PartyMessage? OpenParty(MailboxKeys box, byte[] joinPriv, byte[] hostSignPub, byte[] blob, ReplayGuard guard, long nowMs,
        out PartyRefusal why)
    {
        why = PartyRefusal.Outer;
        if (MailboxCrypto.OpenOuter(box, blob) is not { } inner) return null;
        why = PartyRefusal.NotSealedToUs;
        var tag = OnlineCrypto.Tag(P256.PublicOf(joinPriv));
        if (OnlineCrypto.Open(joinPriv, AeadKind.PartyMessage, box.Id, tag, inner) is not { } plain) return null;
        why = PartyRefusal.Json;
        var json = StrictJson.Parse(plain, 4096);
        if (json == null || !json.HasExactly("t", "id", "msg", "sig") || json.Int("t") is not { } t || json.Bytes("id", OnlineCrypto.IdLength) is not { } id ||
            json.Bytes("msg") is not { Length: > 0 and <= MaxMessageBytes } msg)
            return null;
        why = PartyRefusal.Signature;
        if (json.Bytes("sig", P256.SignatureLength) is not { } sig || !P256.Current.Verify(hostSignPub, SignedBytes(box.Id, tag, t, id, msg), sig)) return null;
        why = PartyRefusal.Content;
        if (ReadMessage(msg) is not { } message) return null;
        why = PartyRefusal.Replay;
        if (!guard.Accept(json, nowMs)) return null;
        return message;
    }

    /// <summary>The signed message's JSON, strictly: exactly its type's keys, a 16-byte ref, a hosting party.</summary>
    public static PartyMessage? ReadMessage(ReadOnlySpan<byte> msg)
    {
        var json = StrictJson.Parse(msg, MaxMessageBytes);
        if (json == null || json.Bytes("ref", 16) is not { } reference) return null;
        switch (json.Str("type"))
        {
            case "come_along" when (json.HasExactly("type", "ref", "host", "target", "party") || json.HasExactly("type", "ref", "host", "target", "party", "target_key")) &&
                                   json.Str("host") is { } host && json.Str("target") is { } target && json.Raw("party") is { ValueKind: JsonValueKind.Object } raw:
                var party = FriendStatus.Parse(Encoding.UTF8.GetBytes(raw.GetRawText()));
                if (party is not { State: FriendState.Hosting } || FriendStatus.AcceptJoinCode(party.Code) == null) return null;
                byte[]? targetKey = null;
                if (json.Has("target_key") && (targetKey = json.Bytes("target_key", OnlineCrypto.KeyIdLength)) == null) return null;
                return new PartyMessage(PartyMessageType.ComeAlong, reference, NameRules.Clean(host), Target: NameRules.Clean(target), Party: party,
                    TargetKey: targetKey);
            case "no_room" when json.HasExactly("type", "ref", "host", "target") && json.Str("host") is { } host && json.Str("target") is { } target:
                return new PartyMessage(PartyMessageType.NoRoom, reference, NameRules.Clean(host), Target: NameRules.Clean(target));
            default:
                return null;
        }
    }
}
