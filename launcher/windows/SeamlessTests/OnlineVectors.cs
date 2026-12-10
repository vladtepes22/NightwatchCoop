using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core.Online;

/// <summary>The shared crypto vectors of PROTOCOL.md section 1 (schema: tools/online-worker/test/vectors/README.md). The
/// launcher writes cs.json from fixed keys and nonces (signatures with RFC 6979 nonces, so the file is the same every run);
/// the Worker writes js.json. Each side verifies both files: deterministic values by recomputing them, signatures by
/// verifying them.</summary>
internal static class OnlineVectors
{
    internal const string CsFile = "tools/online-worker/test/vectors/cs.json";
    internal const string JsFile = "tools/online-worker/test/vectors/js.json";

    private static string E(byte[] b) => B64u.Encode(b);
    private static byte[] D(JsonNode? node) => B64u.Decode(node!.GetValue<string>()) ?? throw new InvalidDataException("not b64u: " + node);

    /// <summary>A fixed test key: SHA-256("nw-vector-key-" + n), a valid scalar for every n used here.</summary>
    internal static byte[] Key(int n) => SHA256.HashData(Encoding.ASCII.GetBytes("nw-vector-key-" + n));

    /// <summary>Fixed filler bytes: SHA-256(label) repeated to the length.</summary>
    internal static byte[] Bytes(string label, int length)
    {
        var result = new byte[length];
        var block = SHA256.HashData(Encoding.ASCII.GetBytes(label));
        for (var i = 0; i < length; i++) result[i] = block[i % 32];
        return result;
    }

    private static JsonObject Entry(string kind, string name, JsonObject input, JsonObject output) =>
        new() { ["kind"] = kind, ["name"] = name, ["in"] = input, ["out"] = output };

    /// <summary>The cs.json document. Uses BouncyCastle (deterministic signatures).</summary>
    internal static string Generate()
    {
        var saved = P256.Override;
        P256.Override = P256.Bc;
        try { return GenerateWith(); }
        finally { P256.Override = saved; }
    }

    private static string GenerateWith()
    {
        var entries = new JsonArray();
        var a = OnlineIdentityFor(1, 2);
        var b = OnlineIdentityFor(3, 4);

        foreach (var (who, id) in new[] { ("a", a), ("b", b) })
        {
            entries.Add(Entry("key_id", "identity " + who, new JsonObject { ["sign_pub"] = E(id.SignPub) }, new JsonObject { ["key_id"] = E(id.KeyId) }));
            entries.Add(Entry("friend_code", "identity " + who, new JsonObject { ["sign_pub"] = E(id.SignPub) }, new JsonObject { ["code"] = id.FriendCode }));
            entries.Add(Entry("dh_sig", "identity " + who, new JsonObject { ["sign_priv"] = E(Key(who == "a" ? 1 : 3)), ["sign_pub"] = E(id.SignPub), ["dh_pub"] = E(id.DhPub) },
                new JsonObject { ["sig"] = E(id.DhSig) }));
        }

        // 1.3 HKDF: RFC 5869 test case 1, and the protocol's expand-only use
        var ikm = Enumerable.Repeat((byte)0x0b, 22).ToArray();
        var salt = Enumerable.Range(0, 13).Select(i => (byte)i).ToArray();
        var info = Enumerable.Range(0xf0, 10).Select(i => (byte)i).ToArray();
        entries.Add(Entry("hkdf", "RFC 5869 case 1", new JsonObject { ["ikm"] = E(ikm), ["salt"] = E(salt), ["info"] = E(info), ["length"] = 42 },
            new JsonObject { ["okm"] = E(OnlineCrypto.Hkdf(ikm, salt, info, 42)) }));
        var prk = Bytes("hkdf-prk", 32);
        entries.Add(Entry("hkdf", "expand only", new JsonObject { ["prk"] = E(prk), ["info"] = E(Encoding.ASCII.GetBytes("aead")), ["length"] = 32, ["expand_only"] = true },
            new JsonObject { ["okm"] = E(OnlineCrypto.HkdfExpand(prk, Encoding.ASCII.GetBytes("aead"), 32)) }));

        // 1.4 AEAD
        foreach (var (kind, label, pt) in new[] { (AeadKind.MailboxOuter, "kind 1", "{\"t\":1,\"id\":\"x\"}"), (AeadKind.FriendNote, "kind 7", "") })
        {
            var key = Bytes("aes-key " + label, 32);
            var nonce = Bytes("aes-nonce " + label, 12);
            var context = Bytes("ctx " + label, 16);
            var recipient = kind == AeadKind.MailboxOuter ? new byte[16] : Bytes("rcp " + label, 16);
            var plain = Encoding.UTF8.GetBytes(pt);
            entries.Add(Entry("aesgcm", label, new JsonObject
            {
                ["key"] = E(key), ["nonce"] = E(nonce), ["kind"] = (int)kind, ["context"] = E(context), ["recipient"] = E(recipient), ["plaintext"] = E(plain),
            }, new JsonObject
            {
                ["aad"] = E(OnlineCrypto.Aad(kind, context, recipient)),
                ["sealed"] = E(OnlineCrypto.AeadSeal(key, OnlineCrypto.Aad(kind, context, recipient), plain, nonce)),
            }));
        }

        // 1.5 seal to a's dh key
        {
            var ePriv = Key(5);
            var nonce = Bytes("seal-nonce", 12);
            var mbox = Bytes("seal-mbox", 16);
            var plain = Encoding.UTF8.GetBytes("{\"t\":1765400000000,\"id\":\"AAAAAAAAAAAAAAAAAAAAAA\",\"code\":\"BBG1-1HHK-CGA2-8PRH\"}");
            entries.Add(Entry("seal", "guest code to a host session key", new JsonObject
            {
                ["r_priv"] = E(Key(2)), ["r_pub"] = E(a.DhPub), ["kind"] = (int)AeadKind.GuestCode, ["context"] = E(mbox), ["recipient"] = E(new byte[16]),
                ["plaintext"] = E(plain), ["e_priv"] = E(ePriv), ["nonce"] = E(nonce),
            }, new JsonObject { ["sealed"] = E(OnlineCrypto.Seal(a.DhPub, AeadKind.GuestCode, mbox, default, plain, ePriv, nonce)) }));
        }

        // 1.6 friend key
        var kab = OnlineCrypto.FriendKey(Key(2), a.SignPub, b.DhPub, b.SignPub);
        entries.Add(Entry("friend_key", "a and b", new JsonObject
        {
            ["a_sign_pub"] = E(a.SignPub), ["a_dh_priv"] = E(Key(2)), ["a_dh_pub"] = E(a.DhPub),
            ["b_sign_pub"] = E(b.SignPub), ["b_dh_priv"] = E(Key(4)), ["b_dh_pub"] = E(b.DhPub),
        }, new JsonObject { ["key"] = E(kab) }));

        // 1.7 status from a to b
        {
            var ck = Bytes("status-ck", 32);
            var bodyNonce = Bytes("status-body-nonce", 12);
            var wrapNonce = Bytes("status-wrap-nonce", 12);
            var status = Encoding.UTF8.GetBytes("{\"t\":1765400000000,\"id\":\"AAAAAAAAAAAAAAAAAAAAAA\",\"state\":\"hosting\"}");
            var body = OnlineCrypto.AeadSeal(ck, OnlineCrypto.Aad(AeadKind.StatusBody, a.KeyId, default), status, bodyNonce);
            var wrap = OnlineCrypto.AeadSeal(kab, OnlineCrypto.Aad(AeadKind.StatusWrap, a.KeyId, b.KeyId), ck, wrapNonce);
            entries.Add(Entry("status", "a to b", new JsonObject
            {
                ["sender_key_id"] = E(a.KeyId), ["ck"] = E(ck), ["body_nonce"] = E(bodyNonce), ["status"] = E(status),
                ["friends"] = new JsonArray(new JsonObject { ["key_id"] = E(b.KeyId), ["channel_key"] = E(kab), ["nonce"] = E(wrapNonce) }),
            }, new JsonObject { ["body"] = E(body), ["wraps"] = new JsonObject { [E(b.KeyId)] = E(wrap) } }));
        }

        // 1.8 mailbox: no password (6-byte secret); a password with a decomposed accent (NFC makes it composed)
        foreach (var (label, secret, port, password) in new[]
                 {
                     ("no password", new byte[] { 0x01, 0x23, 0x45, 0x67, 0x89, 0xAB }, 9307, ""),
                     ("password, NFC", new byte[] { 0xDE, 0xAD, 0xBE, 0xEF }, 9400, "Café été"),
                 })
        {
            var master = OnlineCrypto.MailboxMaster(secret, port, password);
            var (mid, mkey) = OnlineCrypto.Mailbox(secret, port, password);
            entries.Add(Entry("mailbox", label, new JsonObject { ["secret"] = E(secret), ["port"] = port, ["password"] = password },
                new JsonObject { ["master"] = E(master), ["id"] = E(mid), ["key"] = E(mkey) }));
        }

        // 1.9 hello signature and the slot owner's proof
        {
            var mbox = Bytes("hello-mbox", 16);
            var sessPub = P256.PublicOf(Key(6));
            const long t = 1765400000000;
            var ownerNonce = Bytes("owner-nonce", 16);
            entries.Add(Entry("hello", "a hosts", new JsonObject
            {
                ["sign_priv"] = E(Key(1)), ["sign_pub"] = E(a.SignPub), ["dh_pub"] = E(a.DhPub), ["dh_sig"] = E(a.DhSig), ["mbox"] = E(mbox),
                ["sess_pub"] = E(sessPub), ["t"] = t, ["owner_ts"] = t + 5, ["owner_nonce"] = E(ownerNonce),
            }, new JsonObject
            {
                ["sig"] = E(a.Sign(OnlineCrypto.HelloSignedBytes(mbox, sessPub, t))),
                ["owner_sig"] = E(a.SignMailboxOwner(mbox, t + 5, ownerNonce)),
            }));
        }

        // 1.10 signed HTTP calls: a body and an empty one
        foreach (var (method, path, body) in new[] { ("POST", "/v1/friends/request", "{\"to\":\"x\"}"), ("GET", "/v1/friends", "") })
        {
            const long ts = 1765400000123;
            var nonce = Bytes("http-nonce " + path, 16);
            var bodyBytes = Encoding.UTF8.GetBytes(body);
            var header = OnlineCrypto.HttpSignature(Key(1), a.KeyId, method, path, ts, bodyBytes, nonce);
            entries.Add(Entry("http_sig", method + " " + path, new JsonObject
            {
                ["sign_priv"] = E(Key(1)), ["sign_pub"] = E(a.SignPub), ["method"] = method, ["path"] = path, ["ts"] = ts, ["nonce"] = E(nonce), ["body"] = E(bodyBytes),
            }, new JsonObject
            {
                ["key_id"] = E(a.KeyId),
                ["signed"] = E(OnlineCrypto.HttpSignedBytes(method, path, ts, E(nonce), bodyBytes, E(a.KeyId))),
                ["header"] = header,
            }));
        }

        // 1.11 WebSocket challenge
        {
            var nonce = Bytes("ws-nonce", 32);
            entries.Add(Entry("ws_sig", "b answers", new JsonObject { ["sign_priv"] = E(Key(3)), ["sign_pub"] = E(b.SignPub), ["nonce"] = E(nonce), ["key_id"] = E(b.KeyId) },
                new JsonObject { ["sig"] = E(b.Sign(OnlineCrypto.WsSignedBytes(nonce, b.KeyId))) }));
        }

        // 1.12 password gate
        {
            const string password = "hunter's night Å";
            var rowSalt = Bytes("gate-row-salt", 16);
            var nonce = Bytes("gate-nonce", 32);
            var rowId = Bytes("gate-row-id", 16);
            var kpw = OnlineCrypto.GateKey(password, rowSalt);
            entries.Add(Entry("gate", "b answers a's row", new JsonObject
            {
                ["password"] = password, ["row_salt"] = E(rowSalt), ["nonce"] = E(nonce), ["guest_key_id"] = E(b.KeyId), ["row_id"] = E(rowId),
            }, new JsonObject { ["k_pw"] = E(kpw), ["answer"] = E(OnlineCrypto.GateAnswer(kpw, nonce, b.KeyId, rowId)) }));
        }

        var document = new JsonObject { ["schema"] = "nw-vectors-1", ["generator"] = "cs", ["entries"] = entries };
        return document.ToJsonString(new JsonSerializerOptions { WriteIndented = true, Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping })
            .Replace("\r\n", "\n") + "\n";
    }

    internal static OnlineIdentity OnlineIdentityFor(int signKey, int dhKey) => OnlineIdentity.FromKeys(Key(signKey), Key(dhKey));

    /// <summary>Checks every entry of a vector file with the current backend; returns the number checked. Throws with the
    /// entry's name on the first mismatch. Unknown kinds fail too (a new kind needs a check here).</summary>
    internal static int Verify(string json, string source)
    {
        var document = JsonNode.Parse(json)!.AsObject();
        if (document["schema"]?.GetValue<string>() != "nw-vectors-1") throw new InvalidDataException(source + ": unknown schema");
        var count = 0;
        foreach (var node in document["entries"]!.AsArray())
        {
            var entry = node!.AsObject();
            var kind = entry["kind"]!.GetValue<string>();
            var what = source + " " + kind + " '" + entry["name"]?.GetValue<string>() + "'";
            var i = entry["in"]!.AsObject();
            var o = entry["out"]!.AsObject();
            void Check(bool ok, string message)
            {
                if (!ok) throw new InvalidOperationException(what + ": " + message);
            }
            bool Same(byte[] x, byte[] y) => x.AsSpan().SequenceEqual(y);
            switch (kind)
            {
                case "key_id":
                    Check(Same(OnlineCrypto.KeyId(D(i["sign_pub"])), D(o["key_id"])), "key_id differs");
                    break;
                case "friend_code":
                    Check(OnlineCrypto.FriendCode(D(i["sign_pub"])) == o["code"]!.GetValue<string>(), "friend code differs");
                    Check(OnlineCrypto.FriendCodeMatches(o["code"]!.GetValue<string>(), D(i["sign_pub"])), "friend code does not match its key");
                    break;
                case "dh_sig":
                    Check(OnlineCrypto.VerifyDh(D(i["sign_pub"]), D(i["dh_pub"]), D(o["sig"])), "dh_sig does not verify");
                    break;
                case "hkdf":
                {
                    var length = i["length"]!.GetValue<int>();
                    var okm = i["expand_only"]?.GetValue<bool>() == true
                        ? OnlineCrypto.HkdfExpand(D(i["prk"]), D(i["info"]), length)
                        : OnlineCrypto.Hkdf(D(i["ikm"]), D(i["salt"]), D(i["info"]), length);
                    Check(Same(okm, D(o["okm"])), "okm differs");
                    break;
                }
                case "aesgcm":
                {
                    var aad = OnlineCrypto.Aad((AeadKind)i["kind"]!.GetValue<int>(), D(i["context"]), D(i["recipient"]));
                    Check(Same(aad, D(o["aad"])), "aad differs");
                    Check(Same(OnlineCrypto.AeadSeal(D(i["key"]), aad, D(i["plaintext"]), D(i["nonce"])), D(o["sealed"])), "sealed differs");
                    Check(OnlineCrypto.AeadOpen(D(i["key"]), aad, D(o["sealed"])) is { } plain && Same(plain, D(i["plaintext"])), "does not open");
                    break;
                }
                case "seal":
                {
                    var k = (AeadKind)i["kind"]!.GetValue<int>();
                    if (i["e_priv"] != null)
                        Check(Same(OnlineCrypto.Seal(D(i["r_pub"]), k, D(i["context"]), D(i["recipient"]), D(i["plaintext"]), D(i["e_priv"]), D(i["nonce"])),
                            D(o["sealed"])), "sealed differs");
                    Check(OnlineCrypto.Open(D(i["r_priv"]), k, D(i["context"]), D(i["recipient"]), D(o["sealed"])) is { } plain && Same(plain, D(i["plaintext"])),
                        "does not open");
                    break;
                }
                case "friend_key":
                {
                    var ab = OnlineCrypto.FriendKey(D(i["a_dh_priv"]), D(i["a_sign_pub"]), D(i["b_dh_pub"]), D(i["b_sign_pub"]));
                    var ba = OnlineCrypto.FriendKey(D(i["b_dh_priv"]), D(i["b_sign_pub"]), D(i["a_dh_pub"]), D(i["a_sign_pub"]));
                    Check(Same(ab, D(o["key"])) && Same(ba, D(o["key"])), "friend key differs");
                    break;
                }
                case "status":
                {
                    var sender = D(i["sender_key_id"]);
                    var ck = D(i["ck"]);
                    Check(Same(OnlineCrypto.AeadSeal(ck, OnlineCrypto.Aad(AeadKind.StatusBody, sender, default), D(i["status"]), D(i["body_nonce"])), D(o["body"])),
                        "body differs");
                    foreach (var f in i["friends"]!.AsArray())
                    {
                        var friend = f!.AsObject();
                        var keyId = D(friend["key_id"]);
                        var wrap = D(o["wraps"]![friend["key_id"]!.GetValue<string>()]);
                        Check(wrap.Length == 60, "a wrap is not 60 bytes");
                        Check(Same(OnlineCrypto.AeadSeal(D(friend["channel_key"]), OnlineCrypto.Aad(AeadKind.StatusWrap, sender, keyId), ck, D(friend["nonce"])), wrap),
                            "wrap differs");
                        Check(OnlineCrypto.OpenStatus(sender, keyId, D(friend["channel_key"]), wrap, D(o["body"])) is { } s && Same(s, D(i["status"])),
                            "status does not open");
                    }
                    break;
                }
                case "mailbox":
                {
                    var secret = D(i["secret"]);
                    var port = i["port"]!.GetValue<int>();
                    var password = i["password"]!.GetValue<string>();
                    Check(Same(OnlineCrypto.MailboxMaster(secret, port, password), D(o["master"])), "master differs");
                    var (mid, mkey) = OnlineCrypto.Mailbox(secret, port, password);
                    Check(Same(mid, D(o["id"])) && Same(mkey, D(o["key"])), "id or key differs");
                    break;
                }
                case "hello":
                {
                    var signPub = D(i["sign_pub"]);
                    Check(P256.Current.Verify(signPub, OnlineCrypto.HelloSignedBytes(D(i["mbox"]), D(i["sess_pub"]), i["t"]!.GetValue<long>()), D(o["sig"])),
                        "hello sig does not verify");
                    if (i["dh_sig"] != null) Check(OnlineCrypto.VerifyDh(signPub, D(i["dh_pub"]), D(i["dh_sig"])), "hello dh_sig does not verify");
                    if (o["owner_sig"] != null)
                        Check(P256.Current.Verify(signPub, OnlineCrypto.MailboxOwnerSignedBytes(D(i["mbox"]), i["owner_ts"]!.GetValue<long>(), D(i["owner_nonce"])),
                            D(o["owner_sig"])), "owner sig does not verify");
                    break;
                }
                case "http_sig":
                {
                    var signPub = D(i["sign_pub"]);
                    var method = i["method"]!.GetValue<string>();
                    var path = i["path"]!.GetValue<string>();
                    var body = D(i["body"]);
                    var keyId = OnlineCrypto.KeyId(signPub);
                    Check(Same(keyId, D(o["key_id"])), "key_id differs");
                    Check(Same(OnlineCrypto.HttpSignedBytes(method, path, i["ts"]!.GetValue<long>(), E(D(i["nonce"])), body, E(keyId)), D(o["signed"])),
                        "signing string differs");
                    var header = o["header"]!.GetValue<string>();
                    Check(header.StartsWith("1." + E(keyId) + "." + i["ts"]!.GetValue<long>() + "." + E(D(i["nonce"])) + ".", StringComparison.Ordinal), "header form differs");
                    Check(OnlineCrypto.VerifyHttpSignature(header, signPub, method, path, body), "header does not verify");
                    break;
                }
                case "ws_sig":
                    Check(P256.Current.Verify(D(i["sign_pub"]), OnlineCrypto.WsSignedBytes(D(i["nonce"]), D(i["key_id"])), D(o["sig"])), "ws sig does not verify");
                    break;
                case "gate":
                {
                    var kpw = OnlineCrypto.GateKey(i["password"]!.GetValue<string>(), D(i["row_salt"]));
                    Check(Same(kpw, D(o["k_pw"])), "k_pw differs");
                    Check(OnlineCrypto.GateAnswerMatches(kpw, D(i["nonce"]), D(i["guest_key_id"]), D(i["row_id"]), D(o["answer"])), "answer differs");
                    break;
                }
                default:
                    throw new InvalidOperationException(what + ": unknown kind");
            }
            count++;
        }
        return count;
    }
}
