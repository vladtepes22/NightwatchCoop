using System.Buffers.Binary;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core.Online.Friends;

namespace BloodborneLauncher.Core.Online.Move;

/// <summary>What a guest or member tells the host (kind 10): a failed guest's join request, or a member's answer to a move.</summary>
/// <summary>Kind 10 to the host: a join request (Name = the guest), a member's follow / stay, or a member's report that it
/// can't reach another member of the party (F2 row 10; Name = that member, asked about as a join request).</summary>
public enum ToHostType { Join, Follow, Stay, Lost }

/// <summary>A kind-10 message the host opened: its type, the reference (a join request's random id, or the move id a member
/// answers), the sender's cleaned name, its per-join key J and the tag J gives (the address of the host's answers).</summary>
public sealed record ToHostMessage(ToHostType Type, byte[] Ref, string Name, byte[] JoinPub, byte[] Tag)
{
    public string RefKey => B64u.Encode(Ref);
    public string TagKey => B64u.Encode(Tag);
}

/// <summary>A host-signed party message (kind 4): "move" (the party moves to the Nightwatch VPN; to a waiting guest it means
/// the host said yes), "code" (the host's VPN party code), "stay" (Keep playing, or the host's move failed), "come_along"
/// (the host joins another party: its status with the code), "no_room" (that party has no seat for this member).</summary>
public enum PartyMessageType { Move, Code, Stay, ComeAlong, NoRoom }

/// <param name="TargetKey">come_along: the key id (16 bytes) of the party's host as this host knows it (its friend): the member's
/// join expects that launcher to answer the party's mailbox (review S4), the way a join from the friends list does.</param>
public sealed record PartyMessage(PartyMessageType Type, byte[] Ref, string Host = "", string Code = "", string Target = "", FriendStatus? Party = null,
    byte[]? TargetKey = null)
{
    public string RefKey => B64u.Encode(Ref);
}

/// <summary>Why a party message was dropped (counted, never logged with content).</summary>
public enum PartyRefusal { Outer, NotSealedToUs, Json, Signature, Replay, Content }

/// <summary>
/// The blobs of piece F (friends.md F, D "come along"; PROTOCOL.md 10) inside a party's mailbox, beside the guest codes of
/// <see cref="MailboxCrypto"/>:
/// <list type="bullet">
/// <item>to the host (kind 10): Seal(hello.sess_pub, 10, mbox, zeros, {"t","id","type":"join|follow|stay","ref","name","j"});
/// "ref" is 16 random bytes for a join request, the move's id for a member's answer; "j" the sender's per-join key J, so the
/// host can answer its tag. Anyone holding the party code can send one: the host rate-limits them.</item>
/// <item>from the host (kind 4): Seal(J, 4, mbox, tag, {"t","id","msg","sig"}) where "msg" is b64u of a JSON message
/// ({"type":"move","ref","host"}, {"type":"code","ref","code"}, {"type":"stay","ref"},
/// {"type":"come_along","ref","host","target","party":{status}[,"target_key"]}, {"type":"no_room","ref","host","target"}) and
/// sig = ECDSA(host sign_priv, "nw-pmsg-v1" || mbox || tag || u64be(t) || id || msg). The receiver checks the signature
/// against the host key it pinned at the join (the hello it trusted), whatever the seal says (friends-security.md 4 F),
/// and drops anything else unseen.</item>
/// </list>
/// Codes in a "code" message must be VPN codes pointing into the tunnel /22 (<see cref="FriendStatus.AcceptJoinCode"/> with
/// the VPN route); a come-along party must be a hosting status with a code. Names are cleaned (<see cref="NameRules"/>).
/// </summary>
public static class PartyMessages
{
    /// <summary>The signed message's cap: the whole blob stays under the mailbox's 2048 bytes.</summary>
    public const int MaxMessageBytes = 1100;
    private static readonly byte[] Zeros = new byte[16];

    public static string TypeName(ToHostType type) => type switch
    {
        ToHostType.Join => "join", ToHostType.Follow => "follow", ToHostType.Lost => "lost", _ => "stay",
    };

    public static string TypeName(PartyMessageType type) => type switch
    {
        PartyMessageType.Move => "move",
        PartyMessageType.Code => "code",
        PartyMessageType.Stay => "stay",
        PartyMessageType.ComeAlong => "come_along",
        _ => "no_room",
    };

    // ---------------------------------------------------------------- to the host (kind 10)

    public static byte[] ToHostBlob(MailboxKeys box, byte[] sessPub, ToHostType type, byte[] reference, string name, byte[] joinPub, long nowMs)
    {
        if (reference.Length != 16) throw new ArgumentException("a reference is 16 bytes");
        var fields = new JsonObject
        {
            ["type"] = TypeName(type), ["ref"] = B64u.Encode(reference), ["name"] = NameRules.Clean(name), ["j"] = B64u.Encode(joinPub),
        };
        return MailboxCrypto.Outer(box, OnlineCrypto.Seal(sessPub, AeadKind.JoinRequest, box.Id, Zeros, OnlineEnvelope.Wrap(fields, nowMs)));
    }

    /// <summary>A kind-10 message sealed to this hosting session's key; null for anything else (a guest code, another session).</summary>
    public static ToHostMessage? OpenToHost(MailboxKeys box, byte[] sessPriv, byte[] blob, ReplayGuard guard, long nowMs)
    {
        if (MailboxCrypto.OpenOuter(box, blob) is not { } inner) return null;
        if (OnlineCrypto.Open(sessPriv, AeadKind.JoinRequest, box.Id, Zeros, inner) is not { } plain) return null;
        var json = StrictJson.Parse(plain, 1024);
        if (json == null || !json.HasExactly("t", "id", "type", "ref", "name", "j")) return null;
        ToHostType? type = json.Str("type") switch { "join" => ToHostType.Join, "follow" => ToHostType.Follow, "stay" => ToHostType.Stay, "lost" => ToHostType.Lost, _ => null };
        if (type == null || json.Bytes("ref", 16) is not { } reference || json.Str("name") is not { } name) return null;
        if (json.Bytes("j", P256.PublicLength) is not { } joinPub || !P256.IsValidPublic(joinPub)) return null;
        if (!guard.Accept(json, nowMs)) return null;
        return new ToHostMessage(type.Value, reference, NameRules.Clean(name), joinPub, OnlineCrypto.Tag(joinPub));
    }

    // ---------------------------------------------------------------- from the host (kind 4)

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
            case PartyMessageType.Move:
                o["host"] = NameRules.Clean(m.Host);
                break;
            case PartyMessageType.Code:
                o["code"] = m.Code;
                break;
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

    /// <summary>The signed message's JSON, strictly: exactly its type's keys, a 16-byte ref, a tunnel code, a hosting party.</summary>
    public static PartyMessage? ReadMessage(ReadOnlySpan<byte> msg)
    {
        var json = StrictJson.Parse(msg, MaxMessageBytes);
        if (json == null || json.Bytes("ref", 16) is not { } reference) return null;
        switch (json.Str("type"))
        {
            case "move" when json.HasExactly("type", "ref", "host") && json.Str("host") is { } host:
                return new PartyMessage(PartyMessageType.Move, reference, NameRules.Clean(host));
            case "code" when json.HasExactly("type", "ref", "code"):
                return FriendStatus.AcceptJoinCode(json.Str("code"), PartyRoute.Vpn) is { } code
                    ? new PartyMessage(PartyMessageType.Code, reference, Code: code) : null;
            case "stay" when json.HasExactly("type", "ref"):
                return new PartyMessage(PartyMessageType.Stay, reference);
            case "come_along" when (json.HasExactly("type", "ref", "host", "target", "party") || json.HasExactly("type", "ref", "host", "target", "party", "target_key")) &&
                                   json.Str("host") is { } host && json.Str("target") is { } target && json.Raw("party") is { ValueKind: JsonValueKind.Object } raw:
                var party = FriendStatus.Parse(Encoding.UTF8.GetBytes(raw.GetRawText()));
                if (party is not { State: FriendState.Hosting } || FriendStatus.AcceptJoinCode(party.Code, party.Route) == null) return null;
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
