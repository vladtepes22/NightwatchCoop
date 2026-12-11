using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core.Online;

/// <summary>The shared crypto vectors of PROTOCOL.md section 1, in the Worker's file format (schema 1, defined by
/// tools/online-worker/test/vectors/check.js and its README in the Worker's tree): {"schema":1, "producer", "keys",
/// "vectors": [{"name", "op", "in", "out"}]}, binary values as lowercase hex, text as JSON strings. The launcher writes cs.json
/// from fixed keys and nonces (signatures with RFC 6979 nonces, so the file is the same every run); the Worker writes js.json.
/// Each side checks both files: deterministic values by recomputing them, signatures by verifying them ("valid"), the signed
/// message bytes by equality ("message").</summary>
internal static class OnlineVectors
{
    internal const string CsFile = "tools/online-worker/test/vectors/cs.json";
    internal const string JsFile = "tools/online-worker/test/vectors/js.json";

    /// <summary>Every op the Worker's checker requires (check.js REQUIRED_OPS).</summary>
    internal static readonly string[] RequiredOps =
    {
        "key_id", "friend_code", "friend_code_parse", "dh_sig", "http_sig", "ws_sig", "high_s", "hello_sig", "mbox_own_sig",
        "lobby_sess_sig", "hkdf", "hkdf_expand", "pbkdf2", "aad", "aead", "ecdh", "seal", "friend_key", "status", "mailbox", "gate", "work",
        "broadcast_sig", "broadcast_text",
    };

    private static string X(ReadOnlySpan<byte> b) => Convert.ToHexString(b).ToLowerInvariant();
    private static byte[] H(JsonNode? node) => Convert.FromHexString(node!.GetValue<string>());
    private static byte[] U(string text) => Encoding.UTF8.GetBytes(text);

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

    internal static OnlineIdentity OnlineIdentityFor(int signKey, int dhKey) => OnlineIdentity.FromKeys(Key(signKey), Key(dhKey));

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
        // A, B: friends; H: a host; R: a seal recipient; E: an ephemeral key; S: a hosting session key
        var keyNumbers = new (string Name, int N)[] { ("A_sign", 1), ("A_dh", 2), ("B_sign", 3), ("B_dh", 4), ("H_sign", 7), ("R_dh", 8), ("E_dh", 5), ("S_dh", 6) };
        var keys = new JsonObject();
        foreach (var (name, n) in keyNumbers) keys[name] = new JsonObject { ["d"] = X(Key(n)), ["pub"] = X(P256.PublicOf(Key(n))) };
        byte[] Priv(string name) => Key(keyNumbers.First(k => k.Name == name).N);
        byte[] Pub(string name) => P256.PublicOf(Priv(name));

        var vectors = new JsonArray();
        void Add(string op, string name, JsonObject input, JsonObject output) =>
            vectors.Add(new JsonObject { ["name"] = op + " " + name, ["op"] = op, ["in"] = input, ["out"] = output });
        // a signature vector and its flipped-bit twin
        void Sig(string op, string name, JsonObject input, byte[] message, byte[] sig)
        {
            var good = input.DeepClone().AsObject();
            good["sig"] = X(sig);
            Add(op, name, good, new JsonObject { ["message"] = X(message), ["valid"] = true });
            var flipped = sig.ToArray();
            flipped[5] ^= 0x10;
            var bad = input.DeepClone().AsObject();
            bad["sig"] = X(flipped);
            Add(op, name + " (flipped bit)", bad, new JsonObject { ["message"] = X(message), ["valid"] = false });
        }

        var a = OnlineIdentity.FromKeys(Priv("A_sign"), Priv("A_dh"));
        var b = OnlineIdentity.FromKeys(Priv("B_sign"), Priv("B_dh"));
        var h = OnlineIdentity.FromKeys(Priv("H_sign"), Priv("S_dh"));

        foreach (var (name, id) in new[] { ("A_sign", a), ("B_sign", b), ("H_sign", h) })
        {
            Add("key_id", name, new JsonObject { ["sign_pub"] = X(id.SignPub) }, new JsonObject { ["key_id"] = X(id.KeyId) });
            Add("friend_code", name, new JsonObject { ["sign_pub"] = X(id.SignPub) }, new JsonObject { ["code"] = id.FriendCode });
        }

        // 1.2 parsing
        var code = a.FriendCode;
        var symbols = code[4..].Replace("-", "");
        foreach (var (name, text, ok) in new[]
                 {
                     ("canonical", code, true),
                     ("lower case with spaces", " " + code.ToLowerInvariant().Replace('-', ' ') + " ", true),
                     ("no dashes", "NWF" + symbols, true),
                     ("mixed separators", "nwf " + symbols[..4] + "-" + symbols[4..8] + " " + symbols[8..], true),
                     ("missing prefix", symbols, false),
                     ("15 symbols", "NWF-" + symbols[..15], false),
                     ("17 symbols", "NWF-" + symbols + "0", false),
                     ("letter I (not in the alphabet)", "NWF-" + symbols[..15] + "I", false),
                     ("letter U (not in the alphabet)", "NWF-" + symbols[..15] + "U", false),
                     ("other separator", "NWF." + symbols, false),
                     ("non-ASCII letter that upper-cases to S", "NWF-" + symbols[..15] + "ſ", false),
                     ("full-width digit", "NWF-" + symbols[..15] + "０", false),
                 })
            Add("friend_code_parse", name, new JsonObject { ["text"] = text }, new JsonObject { ["symbols"] = ok ? symbols : null });

        // 1.1 dh_sig, high S
        Sig("dh_sig", "A", new JsonObject { ["sign_pub"] = X(a.SignPub), ["dh_pub"] = X(a.DhPub) }, OnlineCrypto.Concat(U("nw-dh-v1"), a.DhPub), a.DhSig);
        var highMessage = U("nw-high-s-check");
        Add("high_s", "A", new JsonObject { ["sign_pub"] = X(a.SignPub), ["message"] = X(highMessage), ["sig"] = X(a.Sign(highMessage)) },
            new JsonObject { ["valid"] = true });

        // 1.10 signed HTTP calls
        foreach (var (name, method, path, body) in new[] { ("request", "POST", "/v1/friends/request", "{\"to\":\"AAAAAAAAAAAAAAAAAAAAAA\",\"note\":\"x\"}"), ("list", "POST", "/v1/friends/list", "{}"), ("empty body", "GET", "/v1/status", "") })
        {
            const long ts = 1765400000123;
            var nonce = B64u.Encode(Bytes("http-nonce " + name, 16));
            var message = OnlineCrypto.HttpSignedBytes(method, path, ts, nonce, U(body), B64u.Encode(a.KeyId));
            var sig = a.Sign(message);
            var input = new JsonObject
            {
                ["method"] = method, ["path"] = path, ["ts"] = ts.ToString(), ["nonce"] = nonce, ["body"] = body, ["key_id"] = X(a.KeyId), ["sign_pub"] = X(a.SignPub), ["sig"] = X(sig),
            };
            var header = "1." + B64u.Encode(a.KeyId) + "." + ts + "." + nonce + "." + B64u.Encode(sig);
            Add("http_sig", name, input, new JsonObject { ["message"] = X(message), ["header"] = header, ["valid"] = true });
            if (name == "request")
            {
                var flipped = sig.ToArray();
                flipped[5] ^= 0x10;
                var bad = input.DeepClone().AsObject();
                bad["sig"] = X(flipped);
                Add("http_sig", name + " (flipped bit)", bad, new JsonObject
                {
                    ["message"] = X(message), ["header"] = "1." + B64u.Encode(a.KeyId) + "." + ts + "." + nonce + "." + B64u.Encode(flipped), ["valid"] = false,
                });
            }
        }

        // 1.11 WebSocket, 1.9 hello and the slot owner, the lobby session key
        var wsNonce = Bytes("ws-nonce", 32);
        Sig("ws_sig", "B", new JsonObject { ["sign_pub"] = X(b.SignPub), ["nonce"] = X(wsNonce), ["key_id"] = X(b.KeyId) },
            OnlineCrypto.WsSignedBytes(wsNonce, b.KeyId), b.Sign(OnlineCrypto.WsSignedBytes(wsNonce, b.KeyId)));
        var mbox = Bytes("hello-mbox", 16);
        const long t = 1765400000456;
        var helloMessage = OnlineCrypto.HelloSignedBytes(mbox, Pub("S_dh"), t);
        Sig("hello_sig", "H", new JsonObject { ["sign_pub"] = X(h.SignPub), ["mbox"] = X(mbox), ["sess_pub"] = X(Pub("S_dh")), ["t"] = t }, helloMessage, h.Sign(helloMessage));
        var ownerNonce = Bytes("owner-nonce", 16);
        var ownMessage = OnlineCrypto.MailboxOwnerSignedBytes(mbox, t + 5, ownerNonce);
        Sig("mbox_own_sig", "H", new JsonObject { ["owner_pub"] = X(h.SignPub), ["mbox"] = X(mbox), ["ts"] = t + 5, ["nonce"] = X(ownerNonce) },
            ownMessage, h.SignMailboxOwner(mbox, t + 5, ownerNonce));
        var rowId = Bytes("lobby-row", 16);
        var lobbyMessage = OnlineCrypto.LobbySessionSignedBytes(rowId, Pub("S_dh"));
        Sig("lobby_sess_sig", "H", new JsonObject { ["sign_pub"] = X(h.SignPub), ["row_id"] = X(rowId), ["sess_pub"] = X(Pub("S_dh")) }, lobbyMessage, h.Sign(lobbyMessage));

        // 1.3 KDFs: RFC 5869 A.1 and an empty salt; the mailbox's expand-only uses; PBKDF2
        var ikm = Enumerable.Repeat((byte)0x0b, 22).ToArray();
        var info = Enumerable.Range(0xf0, 10).Select(i => (byte)i).ToArray();
        foreach (var (name, salt, length) in new[] { ("RFC 5869 A.1", Enumerable.Range(0, 13).Select(i => (byte)i).ToArray(), 42), ("empty salt", Array.Empty<byte>(), 32) })
            Add("hkdf", name, new JsonObject { ["ikm"] = X(ikm), ["salt"] = X(salt), ["info"] = X(info), ["len"] = length },
                new JsonObject { ["okm"] = X(OnlineCrypto.Hkdf(ikm, salt, info, length)) });
        var prk = Bytes("hkdf-prk", 32);
        foreach (var (label, length) in new[] { ("id", 16), ("aead", 32), ("aead", 80) })
            Add("hkdf_expand", label + " " + length, new JsonObject { ["prk"] = X(prk), ["info"] = X(U(label)), ["len"] = length },
                new JsonObject { ["okm"] = X(OnlineCrypto.HkdfExpand(prk, U(label), length)) });
        foreach (var (name, password, salt, iterations) in new[] { ("c=1", "password", "salt", 1), ("c=4096", "password", "salt", 4096), ("600000", "password", "nightwatch/mailbox/v1", 600_000) })
            Add("pbkdf2", name, new JsonObject { ["password"] = X(U(password)), ["salt"] = X(U(salt)), ["iterations"] = iterations, ["len"] = 32 },
                new JsonObject { ["dk"] = X(OnlineCrypto.Pbkdf2(U(password), U(salt), iterations, 32)) });

        // 1.4 AEAD
        foreach (var (kind, recipientZero) in new[] { (AeadKind.StatusWrap, false), (AeadKind.MailboxOuter, true) })
            Add("aad", "kind " + (int)kind, new JsonObject
            {
                ["kind"] = (int)kind, ["context"] = X(Bytes("aad-ctx", 16)), ["recipient"] = X(recipientZero ? new byte[16] : Bytes("aad-rcp", 16)),
            }, new JsonObject { ["aad"] = X(OnlineCrypto.Aad(kind, Bytes("aad-ctx", 16), recipientZero ? new byte[16] : Bytes("aad-rcp", 16))) });
        foreach (var (kind, plain) in new[] { (AeadKind.MailboxOuter, "{\"t\":1765400000789,\"id\":\"AAAAAAAAAAAAAAAAAAAAAA\",\"x\":\"café\"}"), (AeadKind.FriendNote, "") })
        {
            var key = Bytes("aead-key " + (int)kind, 32);
            var nonce = Bytes("aead-nonce " + (int)kind, 12);
            var context = Bytes("aead-ctx " + (int)kind, 16);
            var recipient = kind == AeadKind.MailboxOuter ? new byte[16] : Bytes("aead-rcp", 16);
            Add("aead", "kind " + (int)kind, new JsonObject
            {
                ["key"] = X(key), ["nonce"] = X(nonce), ["kind"] = (int)kind, ["context"] = X(context), ["recipient"] = X(recipient), ["plaintext"] = plain,
            }, new JsonObject { ["sealed"] = X(OnlineCrypto.AeadSeal(key, OnlineCrypto.Aad(kind, context, recipient), U(plain), nonce)) });
        }

        // ECDH: A x B, and NIST CAVS ECC CDH P-256 count 0
        Add("ecdh", "A_dh x B_dh", new JsonObject { ["a_priv"] = X(Priv("A_dh")), ["a_pub"] = X(Pub("A_dh")), ["b_pub"] = X(Pub("B_dh")) },
            new JsonObject { ["shared"] = X(P256.Current.Agree(Priv("A_dh"), Pub("B_dh"))) });
        var cavsD = Convert.FromHexString("7d7dc5f71eb29ddaf80d6214632eeae03d9058af1fb6d22ed80badb62bc1a534");
        var cavsPeer = Convert.FromHexString("04700c48f77f56584c5cc632ca65640db91b6bacce3a4df6b42ce7cc838833d287db71e509e3fd9b060ddb20ba5c51dcc5948d46fbf640dfe0441782cab85fa4ac");
        Add("ecdh", "NIST CAVS P-256 count 0", new JsonObject { ["a_priv"] = X(cavsD), ["a_pub"] = X(P256.PublicOf(cavsD)), ["b_pub"] = X(cavsPeer) },
            new JsonObject { ["shared"] = X(P256.Current.Agree(cavsD, cavsPeer)) });

        // 1.5 seal: a guest code to R
        {
            var nonce = Bytes("seal-nonce", 12);
            var plain = "{\"t\":1765400000000,\"id\":\"AAAAAAAAAAAAAAAAAAAAAA\",\"code\":\"BBG1-1HHK-CGA2-8PRH\"}";
            var context = Bytes("seal-mbox", 16);
            Add("seal", "kind 2", new JsonObject
            {
                ["r_priv"] = X(Priv("R_dh")), ["r_pub"] = X(Pub("R_dh")), ["e_priv"] = X(Priv("E_dh")), ["e_pub"] = X(Pub("E_dh")), ["nonce"] = X(nonce),
                ["kind"] = (int)AeadKind.GuestCode, ["context"] = X(context), ["recipient"] = X(new byte[16]), ["plaintext"] = plain,
            }, new JsonObject { ["sealed"] = X(OnlineCrypto.Seal(Pub("R_dh"), AeadKind.GuestCode, context, new byte[16], U(plain), Priv("E_dh"), nonce)) });
        }

        // 1.6 friend key, 1.7 status from A to B
        var kab = a.FriendKey(b.SignPub, b.DhPub, b.DhSig)!;
        Add("friend_key", "A B", new JsonObject
        {
            ["a_dh_priv"] = X(Priv("A_dh")), ["a_dh_pub"] = X(a.DhPub), ["b_dh_priv"] = X(Priv("B_dh")), ["b_dh_pub"] = X(b.DhPub),
            ["a_sign_pub"] = X(a.SignPub), ["b_sign_pub"] = X(b.SignPub),
        }, new JsonObject { ["key"] = X(kab) });
        {
            var ck = Bytes("status-ck", 32);
            var bodyNonce = Bytes("status-body-nonce", 12);
            var wrapNonce = Bytes("status-wrap-nonce", 12);
            var json = "{\"t\":1765400000000,\"id\":\"AAAAAAAAAAAAAAAAAAAAAA\",\"state\":\"hosting\"}";
            Add("status", "A to B", new JsonObject
            {
                ["ck"] = X(ck), ["sender_key_id"] = X(a.KeyId), ["json"] = json, ["body_nonce"] = X(bodyNonce), ["friend_key"] = X(kab),
                ["friend_key_id"] = X(b.KeyId), ["wrap_nonce"] = X(wrapNonce),
            }, new JsonObject
            {
                ["body"] = X(OnlineCrypto.AeadSeal(ck, OnlineCrypto.Aad(AeadKind.StatusBody, a.KeyId, default), U(json), bodyNonce)),
                ["wrap"] = X(OnlineCrypto.AeadSeal(kab, OnlineCrypto.Aad(AeadKind.StatusWrap, a.KeyId, b.KeyId), ck, wrapNonce)),
            });
        }

        // 1.8 mailbox
        foreach (var (name, secret, port, password) in new[]
                 {
                     ("6-byte secret, no password, port 9307", new byte[] { 0x01, 0x23, 0x45, 0x67, 0x89, 0xAB }, 9307, ""),
                     ("4-byte secret, decomposed password (NFC applies)", new byte[] { 0xDE, 0xAD, 0xBE, 0xEF }, 9400, "Café Ångström \U0001F319"),
                     ("4-byte secret, composed form of the same password", new byte[] { 0xDE, 0xAD, 0xBE, 0xEF }, 9400, "Café Ångström \U0001F319"),
                 })
        {
            var (mid, mkey) = OnlineCrypto.Mailbox(secret, port, password);
            Add("mailbox", name, new JsonObject { ["secret"] = X(secret), ["port"] = port, ["password"] = password }, new JsonObject
            {
                ["P"] = X(OnlineCrypto.MailboxInput(secret, port, password)), ["master"] = X(OnlineCrypto.MailboxMaster(secret, port, password)), ["mbox"] = X(mid), ["mkey"] = X(mkey),
            });
        }

        // 1.12 gate
        {
            const string password = "night Å";
            var rowSalt = Bytes("gate-row-salt", 16);
            var nonce = Bytes("gate-nonce", 32);
            var kpw = OnlineCrypto.GateKey(password, rowSalt);
            Add("gate", "B answers H's row", new JsonObject
            {
                ["password"] = password, ["row_salt"] = X(rowSalt), ["nonce"] = X(nonce), ["guest_key_id"] = X(b.KeyId), ["row_id"] = X(rowId),
            }, new JsonObject { ["k_pw"] = X(kpw), ["answer"] = X(OnlineCrypto.GateAnswer(kpw, nonce, b.KeyId, rowId)) });
        }

        // 1.13 registration work: counter 0, the first counters from 0 that prove 12 and 18 bits for A on a fixed day, and the
        // 18-bit counter under B's key and on the next day
        {
            const long day = 20797;
            void Work(string name, byte[] keyId, long d, byte[] counter)
            {
                var message = RegisterWork.Message(keyId, d, counter);
                var hash = SHA256.HashData(message);
                Add("work", name, new JsonObject { ["key_id"] = X(keyId), ["day"] = d, ["n"] = X(counter) },
                    new JsonObject { ["message"] = X(message), ["hash"] = X(hash), ["bits"] = RegisterWork.ZeroBits(hash) });
            }
            var n18 = RegisterWork.First(a.KeyId, day, 18);
            Work("counter 0", a.KeyId, day, new byte[RegisterWork.CounterLength]);
            Work("12 bits", a.KeyId, day, RegisterWork.First(a.KeyId, day, 12));
            Work("18 bits", a.KeyId, day, n18);
            Work("the 18-bit counter under another key", b.KeyId, day, n18);
            Work("the 18-bit counter on the next day", a.KeyId, day + 1, n18);
        }

        // 12 owner broadcasts (BroadcastTests.cs)
        BroadcastVectors.Generate(Add);

        var document = new JsonObject { ["schema"] = 1, ["producer"] = "cs", ["keys"] = keys, ["vectors"] = vectors };
        return document.ToJsonString(new JsonSerializerOptions { WriteIndented = true, Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping })
            .Replace("\r\n", "\n") + "\n";
    }

    /// <summary>Checks every vector of a file with the current backend, as the Worker's check.js does; returns the number checked.
    /// Throws with the vector's name on the first mismatch, an unknown op, or a missing required op.</summary>
    internal static int Verify(string json, string source)
    {
        var document = JsonNode.Parse(json)!.AsObject();
        if (document["schema"]?.GetValue<int>() != 1 || document["vectors"] is not JsonArray vectors) throw new InvalidDataException(source + ": schema 1 expected");
        var seen = new HashSet<string>();
        foreach (var node in vectors)
        {
            var v = node!.AsObject();
            var op = v["op"]!.GetValue<string>();
            seen.Add(op);
            var what = source + " '" + v["name"]?.GetValue<string>() + "'";
            var i = v["in"]!.AsObject();
            var o = v["out"]!.AsObject();
            void Check(bool ok, string message)
            {
                if (!ok) throw new InvalidOperationException(what + ": " + message);
            }
            bool Same(byte[] x, byte[] y) => x.AsSpan().SequenceEqual(y);
            string S(string name) => i[name]!.GetValue<string>();
            void SigCheck(string pubField, byte[] message)
            {
                Check(X(message) == o["message"]!.GetValue<string>(), "message differs");
                Check(P256.Current.Verify(H(i[pubField]), message, H(i["sig"])) == o["valid"]!.GetValue<bool>(), "valid differs");
            }
            switch (op)
            {
                case "key_id":
                    Check(X(OnlineCrypto.KeyId(H(i["sign_pub"]))) == o["key_id"]!.GetValue<string>(), "key_id differs");
                    break;
                case "tag":
                    Check(X(OnlineCrypto.Tag(H(i["join_pub"]))) == o["tag"]!.GetValue<string>(), "tag differs");
                    break;
                case "friend_code":
                    Check(OnlineCrypto.FriendCode(H(i["sign_pub"])) == o["code"]!.GetValue<string>(), "code differs");
                    break;
                case "friend_code_parse":
                {
                    var parsed = OnlineCrypto.ParseFriendCode(S("text"));
                    Check(parsed?[4..].Replace("-", "") == o["symbols"]?.GetValue<string>(), "symbols differ");
                    break;
                }
                case "dh_sig":
                    SigCheck("sign_pub", OnlineCrypto.Concat(U("nw-dh-v1"), H(i["dh_pub"])));
                    if (o["valid"]!.GetValue<bool>()) Check(OnlineCrypto.VerifyDh(H(i["sign_pub"]), H(i["dh_pub"]), H(i["sig"])), "VerifyDh refused it");
                    break;
                case "http_sig":
                {
                    var keyId = B64u.Encode(H(i["key_id"]));
                    var message = OnlineCrypto.HttpSignedBytes(S("method"), S("path"), long.Parse(S("ts")), S("nonce"), U(S("body")), keyId);
                    var header = "1." + keyId + "." + S("ts") + "." + S("nonce") + "." + B64u.Encode(H(i["sig"]));
                    Check(header == o["header"]!.GetValue<string>(), "header differs");
                    SigCheck("sign_pub", message);
                    Check(OnlineCrypto.VerifyHttpSignature(header, H(i["sign_pub"]), S("method"), S("path"), U(S("body"))) == o["valid"]!.GetValue<bool>(),
                        "VerifyHttpSignature differs");
                    break;
                }
                case "ws_sig":
                    SigCheck("sign_pub", OnlineCrypto.WsSignedBytes(H(i["nonce"]), H(i["key_id"])));
                    break;
                case "high_s":
                    Check(P256.Current.Verify(H(i["sign_pub"]), H(i["message"]), H(i["sig"])), "low form does not verify");
                    Check(P256.Current.Verify(H(i["sign_pub"]), H(i["message"]), P256.FlipS(H(i["sig"]))) == o["valid"]!.GetValue<bool>(), "high form differs");
                    break;
                case "hello_sig":
                    SigCheck("sign_pub", OnlineCrypto.HelloSignedBytes(H(i["mbox"]), H(i["sess_pub"]), i["t"]!.GetValue<long>()));
                    break;
                case "mbox_own_sig":
                    SigCheck("owner_pub", OnlineCrypto.MailboxOwnerSignedBytes(H(i["mbox"]), i["ts"]!.GetValue<long>(), H(i["nonce"])));
                    break;
                case "lobby_sess_sig":
                    SigCheck("sign_pub", OnlineCrypto.LobbySessionSignedBytes(H(i["row_id"]), H(i["sess_pub"])));
                    break;
                case "hkdf":
                    Check(X(OnlineCrypto.Hkdf(H(i["ikm"]), H(i["salt"]), H(i["info"]), i["len"]!.GetValue<int>())) == o["okm"]!.GetValue<string>(), "okm differs");
                    break;
                case "hkdf_expand":
                    Check(X(OnlineCrypto.HkdfExpand(H(i["prk"]), H(i["info"]), i["len"]!.GetValue<int>())) == o["okm"]!.GetValue<string>(), "okm differs");
                    break;
                case "pbkdf2":
                    Check(X(OnlineCrypto.Pbkdf2(H(i["password"]), H(i["salt"]), i["iterations"]!.GetValue<int>(), i["len"]!.GetValue<int>())) == o["dk"]!.GetValue<string>(),
                        "dk differs");
                    break;
                case "aad":
                    Check(X(OnlineCrypto.Aad((AeadKind)i["kind"]!.GetValue<int>(), H(i["context"]), H(i["recipient"]))) == o["aad"]!.GetValue<string>(), "aad differs");
                    break;
                case "aead":
                {
                    var aad = OnlineCrypto.Aad((AeadKind)i["kind"]!.GetValue<int>(), H(i["context"]), H(i["recipient"]));
                    Check(X(OnlineCrypto.AeadSeal(H(i["key"]), aad, U(S("plaintext")), H(i["nonce"]))) == o["sealed"]!.GetValue<string>(), "sealed differs");
                    Check(OnlineCrypto.AeadOpen(H(i["key"]), aad, H(o["sealed"])) is { } plain && Encoding.UTF8.GetString(plain) == S("plaintext"), "does not open");
                    break;
                }
                case "ecdh":
                    Check(Same(P256.PublicOf(H(i["a_priv"])), H(i["a_pub"])), "a_pub is not a_priv's");
                    Check(X(P256.Current.Agree(H(i["a_priv"]), H(i["b_pub"]))) == o["shared"]!.GetValue<string>(), "shared differs");
                    break;
                case "seal":
                {
                    var kind = (AeadKind)i["kind"]!.GetValue<int>();
                    Check(Same(P256.PublicOf(H(i["e_priv"])), H(i["e_pub"])), "e_pub is not e_priv's");
                    Check(X(OnlineCrypto.Seal(H(i["r_pub"]), kind, H(i["context"]), H(i["recipient"]), U(S("plaintext")), H(i["e_priv"]), H(i["nonce"]))) ==
                          o["sealed"]!.GetValue<string>(), "sealed differs");
                    Check(OnlineCrypto.Open(H(i["r_priv"]), kind, H(i["context"]), H(i["recipient"]), H(o["sealed"])) is { } plain && Encoding.UTF8.GetString(plain) == S("plaintext"),
                        "does not open");
                    break;
                }
                case "friend_key":
                {
                    var ab = OnlineCrypto.FriendKey(H(i["a_dh_priv"]), H(i["a_sign_pub"]), H(i["b_dh_pub"]), H(i["b_sign_pub"]));
                    var ba = OnlineCrypto.FriendKey(H(i["b_dh_priv"]), H(i["b_sign_pub"]), H(i["a_dh_pub"]), H(i["a_sign_pub"]));
                    Check(X(ab) == o["key"]!.GetValue<string>() && X(ba) == o["key"]!.GetValue<string>(), "key differs");
                    break;
                }
                case "status":
                {
                    var sender = H(i["sender_key_id"]);
                    var friend = H(i["friend_key_id"]);
                    var body = OnlineCrypto.AeadSeal(H(i["ck"]), OnlineCrypto.Aad(AeadKind.StatusBody, sender, default), U(S("json")), H(i["body_nonce"]));
                    var wrap = OnlineCrypto.AeadSeal(H(i["friend_key"]), OnlineCrypto.Aad(AeadKind.StatusWrap, sender, friend), H(i["ck"]), H(i["wrap_nonce"]));
                    Check(X(body) == o["body"]!.GetValue<string>() && X(wrap) == o["wrap"]!.GetValue<string>() && wrap.Length == 60, "body or wrap differs");
                    Check(OnlineCrypto.OpenStatus(sender, friend, H(i["friend_key"]), wrap, body) is { } plain && Encoding.UTF8.GetString(plain) == S("json"), "does not open");
                    break;
                }
                case "mailbox":
                {
                    var secret = H(i["secret"]);
                    var port = i["port"]!.GetValue<int>();
                    var password = S("password");
                    Check(X(OnlineCrypto.MailboxInput(secret, port, password)) == o["P"]!.GetValue<string>(), "P differs");
                    Check(X(OnlineCrypto.MailboxMaster(secret, port, password)) == o["master"]!.GetValue<string>(), "master differs");
                    var (mid, mkey) = OnlineCrypto.Mailbox(secret, port, password);
                    Check(X(mid) == o["mbox"]!.GetValue<string>() && X(mkey) == o["mkey"]!.GetValue<string>(), "mbox or mkey differs");
                    break;
                }
                case "gate":
                {
                    var kpw = OnlineCrypto.GateKey(S("password"), H(i["row_salt"]));
                    Check(X(kpw) == o["k_pw"]!.GetValue<string>(), "k_pw differs");
                    Check(OnlineCrypto.GateAnswerMatches(kpw, H(i["nonce"]), H(i["guest_key_id"]), H(i["row_id"]), H(o["answer"])), "answer differs");
                    break;
                }
                case "work":
                {
                    var (keyId, day, counter) = (H(i["key_id"]), i["day"]!.GetValue<long>(), H(i["n"]));
                    var message = RegisterWork.Message(keyId, day, counter);
                    Check(X(message) == o["message"]!.GetValue<string>(), "message differs");
                    Check(X(SHA256.HashData(message)) == o["hash"]!.GetValue<string>(), "hash differs");
                    Check(RegisterWork.Bits(keyId, day, counter) == o["bits"]!.GetValue<int>(), "bits differ");
                    break;
                }
                case "broadcast_sig":
                case "broadcast_text":
                {
                    var why = BroadcastVectors.Check(op, i, o);
                    Check(why == null, why ?? "");
                    break;
                }
                default:
                    throw new InvalidOperationException(what + ": unknown op " + op);
            }
        }
        foreach (var op in RequiredOps)
            if (!seen.Contains(op)) throw new InvalidOperationException(source + ": no vector of op " + op);
        return vectors.Count;
    }
}
