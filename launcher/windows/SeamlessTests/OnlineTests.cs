using System.Diagnostics;
using System.IO;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;

/// <summary>The online core (Core/Online): PROTOCOL.md section 1 on both P-256 backends with fixed vectors, the shared
/// vector files, the identity's two copies, name cleaning, endpoint rules, the strict code decoders and the command file.</summary>
internal static class OnlineTests
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException(message);
    }

    private static byte[] H(string hex) => Convert.FromHexString(hex);
    private static bool Same(byte[]? a, byte[]? b) => a != null && b != null && a.AsSpan().SequenceEqual(b);

    internal static void Run()
    {
        var saved = P256.Override;
        try
        {
            Codec();
            Symmetric();
            foreach (var backend in new[] { P256.Cng, P256.Bc })
            {
                P256.Override = backend;
                KnownCurveAnswers(backend);
                Formats(backend);
            }
            CrossBackend();
            Envelope();
            Vectors();
            Identity();
            Names();
            Endpoints();
            CommandFile();
        }
        finally
        {
            P256.Override = saved;
            OnlineCrypto.ForceManagedSymmetric = false;
        }
        Console.WriteLine("PASS: online core: crypto formats on CNG and BouncyCastle, shared vectors, identity copies, names, endpoint rules, strict codes, command file");
    }

    // ---------------------------------------------------------------- b64u and friend codes

    private static void Codec()
    {
        Check(B64u.Encode(new byte[] { 0xfb, 0xff }) == "-_8", "b64u uses - and _ without padding");
        Check(Same(B64u.Decode("-_8", 2), new byte[] { 0xfb, 0xff }), "b64u round trip");
        foreach (var bad in new[] { "-_8=", "+/8", "-_8 ", " -_8", "-_9", "A", "AAAAA", "-_\n8", "\u00e9AA" })
            Check(B64u.Decode(bad) == null, "b64u accepted " + bad.Replace("\n", "\\n"));
        Check(B64u.Decode("AAAA", 2) == null && B64u.Decode("AAAA", 3) != null && B64u.Decode("", 0) != null && B64u.Decode(null) == null,
            "b64u length rule");
        Check(B64u.Decode("AB") == null && B64u.Decode("AA") != null, "b64u accepted stray bits in the last symbol");

        var pub = P256.PublicOf(OnlineVectors.Key(1));
        var code = OnlineCrypto.FriendCode(pub);
        Check(System.Text.RegularExpressions.Regex.IsMatch(code, "^NWF(-[0-9A-HJKMNP-TV-Z]{4}){4}$"), "friend code form: " + code);
        // the 80 bits are SHA-256(sign_pub)[0..10], MSB first
        var hash = SHA256.HashData(pub);
        var bits = string.Concat(hash.Take(10).Select(b => Convert.ToString(b, 2).PadLeft(8, '0')));
        var expect = "NWF" + string.Concat(Enumerable.Range(0, 16).Select(i => (i % 4 == 0 ? "-" : "") + "0123456789ABCDEFGHJKMNPQRSTVWXYZ"[Convert.ToInt32(bits.Substring(i * 5, 5), 2)]));
        Check(code == expect, "friend code bits differ");
        var plain = code.Replace("-", "");
        foreach (var ok in new[] { code, code.ToLowerInvariant(), plain, " " + string.Join(" ", plain.Chunk(4).Select(c => new string(c))) + " ", "nwf-" + plain[3..] })
            Check(OnlineCrypto.ParseFriendCode(ok) == code, "friend code not parsed: " + ok);
        foreach (var bad in new[] { plain[3..], "NWG" + plain[3..], plain + "0", plain[..^1], plain[..^1] + "U", plain[..^1] + "I", plain[..^1] + "O",
                     plain[..^1] + "\uff10", code + ".", "", "NWF" })
            Check(OnlineCrypto.ParseFriendCode(bad) == null, "friend code accepted: " + bad);
        Check(OnlineCrypto.FriendCodeMatches(code.ToLowerInvariant(), pub) && !OnlineCrypto.FriendCodeMatches(code, P256.PublicOf(OnlineVectors.Key(2))),
            "friend code is not self-certifying");
    }

    // ---------------------------------------------------------------- HKDF / PBKDF2 / AES-GCM, class library and BouncyCastle

    private static void Symmetric()
    {
        foreach (var managed in new[] { false, true })
        {
            OnlineCrypto.ForceManagedSymmetric = managed;
            var path = managed ? "BouncyCastle" : "class library";
            // RFC 5869 A.1
            var okm = OnlineCrypto.Hkdf(Enumerable.Repeat((byte)0x0b, 22).ToArray(), H("000102030405060708090a0b0c"), H("f0f1f2f3f4f5f6f7f8f9"), 42);
            Check(Same(okm, H("3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865")), "HKDF RFC 5869 A.1 (" + path + ")");
            var expand = OnlineCrypto.HkdfExpand(H("077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5"), H("f0f1f2f3f4f5f6f7f8f9"), 42);
            Check(Same(expand, okm), "HKDF-Expand with the RFC's PRK (" + path + ")");
            // PBKDF2-HMAC-SHA256 ("password", "salt")
            Check(Same(OnlineCrypto.Pbkdf2("password"u8, "salt"u8, 1, 32), H("120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b")), "PBKDF2 c=1 (" + path + ")");
            Check(Same(OnlineCrypto.Pbkdf2("password"u8, "salt"u8, 4096, 32), H("c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a")), "PBKDF2 c=4096 (" + path + ")");
            // AES-256-GCM, NIST test cases 13 and 14 (zero key, zero IV)
            var key = new byte[32];
            var nonce = new byte[12];
            Check(Same(OnlineCrypto.AeadSeal(key, ReadOnlySpan<byte>.Empty, ReadOnlySpan<byte>.Empty, nonce), H("000000000000000000000000530f8afbc74536b9a963b4f1c4cb738b")),
                "AES-GCM test case 13 (" + path + ")");
            var sealed14 = OnlineCrypto.AeadSeal(key, ReadOnlySpan<byte>.Empty, new byte[16], nonce);
            Check(Same(sealed14, H("000000000000000000000000cea7403d4d606b6e074ec5d3baf39d18d0d1c8a799996bf0265b98b5d48ab919")), "AES-GCM test case 14 (" + path + ")");
            Check(Same(OnlineCrypto.AeadOpen(key, ReadOnlySpan<byte>.Empty, sealed14), new byte[16]), "AES-GCM open (" + path + ")");
            var aad = OnlineCrypto.Aad(AeadKind.Invite, OnlineVectors.Bytes("c", 16), OnlineVectors.Bytes("r", 16));
            var sealed_ = OnlineCrypto.AeadSeal(OnlineVectors.Bytes("k", 32), aad, "hello"u8);
            Check(Same(OnlineCrypto.AeadOpen(OnlineVectors.Bytes("k", 32), aad, sealed_), "hello"u8.ToArray()), "AEAD round trip (" + path + ")");
            for (var i = 0; i < sealed_.Length; i++)
            {
                var bad = sealed_.ToArray();
                bad[i] ^= 1;
                Check(OnlineCrypto.AeadOpen(OnlineVectors.Bytes("k", 32), aad, bad) == null, "AEAD opened a changed byte at " + i + " (" + path + ")");
            }
            Check(OnlineCrypto.AeadOpen(OnlineVectors.Bytes("k", 32), aad, sealed_[..27]) == null, "AEAD opened a short blob");
            Check(OnlineCrypto.AeadOpen(OnlineVectors.Bytes("k", 32), OnlineCrypto.Aad(AeadKind.Lobby, OnlineVectors.Bytes("c", 16), OnlineVectors.Bytes("r", 16)), sealed_) == null,
                "AEAD opened under another kind");
            Check(OnlineCrypto.AeadOpen(OnlineVectors.Bytes("k", 32), OnlineCrypto.Aad(AeadKind.Invite, OnlineVectors.Bytes("c", 16), new byte[16]), sealed_) == null,
                "AEAD opened for another recipient");
        }
        OnlineCrypto.ForceManagedSymmetric = false;
        var aadBytes = OnlineCrypto.Aad(AeadKind.StatusWrap, OnlineVectors.Bytes("c", 16), default);
        Check(aadBytes.Length == 36 && aadBytes[0] == 'n' && aadBytes[1] == 'w' && aadBytes[2] == 1 && aadBytes[3] == 6 &&
              aadBytes.AsSpan(20).ToArray().All(b => b == 0), "AAD layout");

        // PBKDF2 at the protocol's 600,000 iterations on this PC (class library path)
        var watch = Stopwatch.StartNew();
        OnlineCrypto.Pbkdf2("password"u8, "nightwatch/mailbox/v1"u8, OnlineCrypto.Pbkdf2Iterations, 32);
        var bcl = watch.ElapsedMilliseconds;
        OnlineCrypto.ForceManagedSymmetric = true;
        watch.Restart();
        OnlineCrypto.Pbkdf2("password"u8, "nightwatch/mailbox/v1"u8, OnlineCrypto.Pbkdf2Iterations, 32);
        var managedMs = watch.ElapsedMilliseconds;
        OnlineCrypto.ForceManagedSymmetric = false;
        Console.WriteLine($"PBKDF2-SHA256 600,000 iterations: {bcl} ms (class library), {managedMs} ms (BouncyCastle)");
    }

    // ---------------------------------------------------------------- P-256 known answers per backend

    private static void KnownCurveAnswers(IP256 backend)
    {
        // RFC 6979 A.2.5: P-256 key, SHA-256, "sample"
        var d = H("C9AFA9D845BA75166B5C215767B1D6934E50C3DB36E89B127B8A622B120F6721");
        var q = H("04" + "60FED4BA255A9D31C961EB74C6356D68C049B8923B61FA6CE669622E60F29FB6" + "7903FE1008B8BC99A41AE9E95628BC64F2F1B20C2D7E9F5177A3C294D4462299");
        Check(Same(P256.PublicOf(d), q), "RFC 6979 public key");
        var rs = H("EFD48B2AACB6A8FD1140DD9CD45E81D69D2C877B56AAF991C34D0EA84EAF3716" + "F7CB1C942D657C41D436C7A1B6E29F65F3E900DBB9AFF4064DC4AB2F843ACDA8");
        Check(backend.Verify(q, "sample"u8, rs), "RFC 6979 signature does not verify on " + backend.Name);
        Check(backend.Verify(q, "sample"u8, P256.FlipS(rs)), "high-S signature refused on " + backend.Name);
        if (backend == P256.Bc) Check(Same(backend.Sign(d, "sample"u8), rs), "BouncyCastle does not sign with RFC 6979 nonces");
        Check(!backend.Verify(q, "samplf"u8, rs), "signature over another message verified on " + backend.Name);
        var badR = rs.ToArray();
        Array.Clear(badR, 0, 32);
        Check(!backend.Verify(q, "sample"u8, badR) && !backend.Verify(q, "sample"u8, rs[..63]) && !backend.Verify(q, "sample"u8, rs.Concat(new byte[1]).ToArray()),
            "malformed signature verified on " + backend.Name);
        var nOrder = H("FFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551");
        Check(!backend.Verify(q, "sample"u8, rs[..32].Concat(nOrder).ToArray()), "s = n verified on " + backend.Name);

        // NIST CAVS ECC CDH P-256, count 0
        var peer = H("04" + "700c48f77f56584c5cc632ca65640db91b6bacce3a4df6b42ce7cc838833d287" + "db71e509e3fd9b060ddb20ba5c51dcc5948d46fbf640dfe0441782cab85fa4ac");
        var dIut = H("7d7dc5f71eb29ddaf80d6214632eeae03d9058af1fb6d22ed80badb62bc1a534");
        Check(Same(P256.PublicOf(dIut), H("04" + "ead218590119e8876b29146ff89ca61770c4edbbf97d38ce385ed281d8a6b230" + "28af61281fd35e2fa7002523acc85a429cb06ee6648325389f59edfce1405141")),
            "CAVS public key");
        Check(Same(backend.Agree(dIut, peer), H("46fc62106420ff012e54a434fbdd2d25ccc5852060561e68040dd7778997bd7b")), "CAVS ECDH on " + backend.Name);

        // invalid points
        var offCurve = peer.ToArray();
        offCurve[64] ^= 1;
        var compressed = new byte[33];
        compressed[0] = (byte)(2 + (peer[64] & 1));
        peer.AsSpan(1, 32).CopyTo(compressed.AsSpan(1));
        foreach (var bad in new[] { offCurve, compressed, new byte[] { 0 }, new byte[65], peer[..64], peer.Concat(new byte[1]).ToArray() })
        {
            Check(!P256.IsValidPublic(bad), "invalid point accepted");
            var threw = false;
            try { backend.Agree(dIut, bad); } catch (CryptographicException) { threw = true; }
            Check(threw, "ECDH with an invalid point on " + backend.Name);
            Check(!backend.Verify(bad, "sample"u8, rs), "verify with an invalid key on " + backend.Name);
        }
        var scalarRefused = false;
        try { P256.PublicOf(nOrder); } catch (CryptographicException) { scalarRefused = true; }
        Check(scalarRefused, "private scalar n accepted");

        // a fresh pair works
        var (priv, pub) = backend.NewKeyPair();
        Check(priv.Length == 32 && pub.Length == 65 && Same(P256.PublicOf(priv), pub), "new key pair on " + backend.Name);
        Check(backend.Verify(pub, "x"u8, backend.Sign(priv, "x"u8)), "sign / verify a new key on " + backend.Name);
    }

    // ---------------------------------------------------------------- PROTOCOL 1.5-1.12 on the current backend

    private static void Formats(IP256 backend)
    {
        var who = backend.Name;
        var a = OnlineVectors.OnlineIdentityFor(1, 2);
        var b = OnlineVectors.OnlineIdentityFor(3, 4);
        var c = OnlineVectors.OnlineIdentityFor(7, 8);
        Check(OnlineCrypto.VerifyDh(a.SignPub, a.DhPub, a.DhSig) && !OnlineCrypto.VerifyDh(b.SignPub, a.DhPub, a.DhSig), "dh_sig binding on " + who);

        // 1.5 seal / open
        var mbox = OnlineVectors.Bytes("mbox", 16);
        var tag = OnlineVectors.Bytes("guest tag", 16);
        var sealed_ = OnlineCrypto.Seal(a.DhPub, AeadKind.RelayCandidates, mbox, tag, "candidates"u8);
        Check(sealed_.Length == 65 + 12 + 10 + 16, "sealed length on " + who);
        Check(Same(a.Open(AeadKind.RelayCandidates, mbox, tag, sealed_), "candidates"u8.ToArray()), "open on " + who);
        Check(b.Open(AeadKind.RelayCandidates, mbox, tag, sealed_) == null, "another key opened a sealed blob on " + who);
        Check(a.Open(AeadKind.PartyMessage, mbox, tag, sealed_) == null && a.Open(AeadKind.RelayCandidates, mbox, new byte[16], sealed_) == null,
            "sealed blob opened under another kind / recipient on " + who);
        var badPoint = sealed_.ToArray();
        badPoint[64] ^= 1;
        Check(a.Open(AeadKind.RelayCandidates, mbox, tag, badPoint) == null && a.Open(AeadKind.RelayCandidates, mbox, tag, sealed_[..92]) == null,
            "sealed blob with an invalid e_pub or too short opened on " + who);

        // 1.6 friend key: both sides agree, a third differs, an unsigned dh key is refused
        var kab = a.FriendKey(b.SignPub, b.DhPub, b.DhSig)!;
        var kba = b.FriendKey(a.SignPub, a.DhPub, a.DhSig)!;
        Check(Same(kab, kba) && kab.Length == 32, "friend keys differ on " + who);
        Check(!Same(kab, a.FriendKey(c.SignPub, c.DhPub, c.DhSig)), "friend key does not depend on the friend");
        Check(a.FriendKey(b.SignPub, c.DhPub, c.DhSig) == null, "friend key with another identity's dh key on " + who);

        // 1.7 status
        var kac = a.FriendKey(c.SignPub, c.DhPub, c.DhSig)!;
        var frame = OnlineCrypto.SealStatus(a.KeyId, "{\"state\":\"online\"}"u8.ToArray(), new[] { (b.KeyId, kab), (c.KeyId, kac) });
        Check(frame.Wraps.Count == 2 && frame.Wraps.Values.All(w => w.Length == 60), "status wraps are 60 bytes");
        var forB = frame.Wraps[B64u.Encode(b.KeyId)];
        Check(Same(OnlineCrypto.OpenStatus(a.KeyId, b.KeyId, kba, forB, frame.Body), "{\"state\":\"online\"}"u8.ToArray()), "status open on " + who);
        Check(OnlineCrypto.OpenStatus(a.KeyId, c.KeyId, kac, forB, frame.Body) == null, "a friend opened another friend's wrap on " + who);
        Check(OnlineCrypto.OpenStatus(b.KeyId, b.KeyId, kba, forB, frame.Body) == null, "status opened as from another sender on " + who);

        // 1.9 hello
        var sess = P256.Current.NewKeyPair();
        var guard = new ReplayGuard();
        var now = OnlineEnvelope.NowMs();
        var hello = HostHello.Build(a, mbox, sess.Public, now);
        var read = HostHello.Read(hello, mbox, guard, now);
        Check(read != null && Same(read.SignPub, a.SignPub) && Same(read.SessPub, sess.Public) && Same(read.KeyId, a.KeyId), "hello read on " + who);
        Check(HostHello.Read(hello, mbox, guard, now) == null, "hello replay accepted on " + who);
        Check(HostHello.Read(HostHello.Build(a, mbox, sess.Public, now), OnlineVectors.Bytes("other", 16), new ReplayGuard(), now) == null, "hello for another mailbox on " + who);
        Check(HostHello.Read(HostHello.Build(a, mbox, sess.Public, now - 301_000), mbox, new ReplayGuard(), now) == null, "stale hello on " + who);
        var json = JsonNode.Parse(HostHello.Build(a, mbox, sess.Public, now))!.AsObject();
        json["dh_pub"] = B64u.Encode(b.DhPub);
        Check(HostHello.Read(Encoding.UTF8.GetBytes(json.ToJsonString()), mbox, new ReplayGuard(), now) == null, "hello with a foreign dh key on " + who);
        json = JsonNode.Parse(HostHello.Build(a, mbox, sess.Public, now))!.AsObject();
        json["sess_pub"] = B64u.Encode(P256.Current.NewKeyPair().Public);
        Check(HostHello.Read(Encoding.UTF8.GetBytes(json.ToJsonString()), mbox, new ReplayGuard(), now) == null, "hello with a swapped session key on " + who);
        json = JsonNode.Parse(HostHello.Build(a, mbox, sess.Public, now))!.AsObject();
        json["extra"] = 1;
        Check(HostHello.Read(Encoding.UTF8.GetBytes(json.ToJsonString()), mbox, new ReplayGuard(), now) == null, "hello with an extra field on " + who);
        var dup = Encoding.UTF8.GetString(HostHello.Build(a, mbox, sess.Public, now)).Replace("{\"t\":", "{\"t\":1,\"t\":");
        Check(HostHello.Read(Encoding.UTF8.GetBytes(dup), mbox, new ReplayGuard(), now) == null, "hello with a field twice on " + who);
        var ownerSig = a.SignMailboxOwner(mbox, now, OnlineVectors.Bytes("n", 16));
        Check(P256.Current.Verify(a.SignPub, OnlineCrypto.MailboxOwnerSignedBytes(mbox, now, OnlineVectors.Bytes("n", 16)), ownerSig), "owner proof on " + who);

        // 1.10 HTTP
        var header = a.HttpSignature("POST", "/v1/friends", now, "{}"u8);
        Check(OnlineCrypto.VerifyHttpSignature(header, a.SignPub, "POST", "/v1/friends", "{}"u8), "HTTP signature on " + who);
        Check(!OnlineCrypto.VerifyHttpSignature(header, a.SignPub, "POST", "/v1/friends", "{ }"u8) &&
              !OnlineCrypto.VerifyHttpSignature(header, a.SignPub, "GET", "/v1/friends", "{}"u8) &&
              !OnlineCrypto.VerifyHttpSignature(header, a.SignPub, "POST", "/v1/friendz", "{}"u8) &&
              !OnlineCrypto.VerifyHttpSignature(header, b.SignPub, "POST", "/v1/friends", "{}"u8), "HTTP signature accepted for another call on " + who);
        var parts = header.Split('.');
        Check(parts.Length == 5 && parts[0] == "1" && parts[2] == now.ToString() && B64u.Decode(parts[3], 16) != null, "NW-Sig form");
        foreach (var bad in new[] { "2." + header[2..], header + ".x", header.Replace("." + parts[2] + ".", ".0" + parts[2] + "."), header.Replace("." + parts[2] + ".", ".-1.") })
            Check(!OnlineCrypto.VerifyHttpSignature(bad, a.SignPub, "POST", "/v1/friends", "{}"u8), "malformed NW-Sig accepted: " + bad[..12]);
        var signed = Encoding.UTF8.GetString(OnlineCrypto.HttpSignedBytes("GET", "/x", 5, "AAAA", ReadOnlySpan<byte>.Empty, "BBBB"));
        Check(signed == "nw-http-v1\nGET\n/x\n5\nAAAA\ne3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855\nBBBB", "HTTP signing string");

        // 1.11 WebSocket
        var nonce = OnlineVectors.Bytes("ws", 32);
        var answer = b.AnswerChallenge("{\"type\":\"challenge\",\"nonce\":\"" + B64u.Encode(nonce) + "\"}");
        var auth = answer == null ? null : StrictJson.Parse(answer, 1024);
        Check(auth != null && auth.HasExactly("type", "key_id", "sig") && auth.Str("type") == "auth" && Same(auth.Bytes("key_id", 16), b.KeyId) &&
              P256.Current.Verify(b.SignPub, OnlineCrypto.WsSignedBytes(nonce, b.KeyId), auth.Bytes("sig", 64)!), "WebSocket answer on " + who);
        foreach (var bad in new[]
                 {
                     "{\"type\":\"challenge\",\"nonce\":\"" + B64u.Encode(nonce[..31]) + "\"}",
                     "{\"type\":\"challenge\",\"nonce\":\"" + B64u.Encode(nonce) + "\",\"x\":1}",
                     "{\"type\":\"chall\",\"nonce\":\"" + B64u.Encode(nonce) + "\"}",
                     "[\"challenge\"]", "not json",
                 })
            Check(b.AnswerChallenge(bad) == null, "malformed challenge answered: " + bad);

        // 1.12 gate (one PBKDF2 per password)
        var rowSalt = OnlineVectors.Bytes("salt", 16);
        var kpw = OnlineCrypto.GateKey("open sesame", rowSalt);
        var rowId = OnlineVectors.Bytes("row", 16);
        var gate = OnlineCrypto.GateAnswer(kpw, nonce, b.KeyId, rowId);
        Check(OnlineCrypto.GateAnswerMatches(kpw, nonce, b.KeyId, rowId, gate) && !OnlineCrypto.GateAnswerMatches(kpw, nonce, c.KeyId, rowId, gate) &&
              !OnlineCrypto.GateAnswerMatches(kpw, nonce, b.KeyId, rowId, gate[..31]), "gate answer");
    }

    // ---------------------------------------------------------------- both backends together

    private static void CrossBackend()
    {
        var data = "nw cross check"u8.ToArray();
        foreach (var (signer, verifier) in new[] { (P256.Cng, P256.Bc), (P256.Bc, P256.Cng) })
        {
            var (priv, pub) = signer.NewKeyPair();
            var sig = signer.Sign(priv, data);
            Check(verifier.Verify(pub, data, sig) && verifier.Verify(pub, data, P256.FlipS(sig)), $"{signer.Name} signature does not verify on {verifier.Name}");
            var (peerPriv, peerPub) = verifier.NewKeyPair();
            Check(Same(signer.Agree(priv, peerPub), verifier.Agree(peerPriv, pub)), $"ECDH differs between {signer.Name} and {verifier.Name}");
        }
        // a blob sealed on one backend opens on the other; a status from one side opens on the other
        var a = OnlineVectors.OnlineIdentityFor(1, 2);
        var b = OnlineVectors.OnlineIdentityFor(3, 4);
        P256.Override = P256.Cng;
        var sealed_ = OnlineCrypto.Seal(a.DhPub, AeadKind.Invite, b.KeyId, a.KeyId, "invite"u8);
        var kab = a.FriendKey(b.SignPub, b.DhPub, b.DhSig)!;
        var header = a.HttpSignature("GET", "/v1/x", 1, ReadOnlySpan<byte>.Empty);
        P256.Override = P256.Bc;
        Check(Same(a.Open(AeadKind.Invite, b.KeyId, a.KeyId, sealed_), "invite"u8.ToArray()), "CNG seal does not open on BouncyCastle");
        Check(Same(kab, b.FriendKey(a.SignPub, a.DhPub, a.DhSig)), "friend key differs across backends");
        Check(OnlineCrypto.VerifyHttpSignature(header, a.SignPub, "GET", "/v1/x", ReadOnlySpan<byte>.Empty), "CNG HTTP signature does not verify on BouncyCastle");
        P256.Override = null;
        Environment.SetEnvironmentVariable("BB_ONLINE_KEYS", "bc");
        Check(P256.Current == P256.Bc, "BB_ONLINE_KEYS=bc ignored");
        Environment.SetEnvironmentVariable("BB_ONLINE_KEYS", "cng");
        Check(P256.Current == P256.Cng, "BB_ONLINE_KEYS=cng ignored");
        Environment.SetEnvironmentVariable("BB_ONLINE_KEYS", null);
        Check(P256.Current == (WineHost.IsWine ? P256.Bc : P256.Cng), "default backend");
    }

    // ---------------------------------------------------------------- plaintext envelope

    private static void Envelope()
    {
        const long now = 1_765_400_000_000;
        var guard = new ReplayGuard();
        var fresh = OnlineEnvelope.Wrap(new JsonObject { ["code"] = "x" }, now);
        var read = OnlineEnvelope.Read(fresh, guard, now);
        Check(read != null && read.Str("code") == "x" && read.Int("t") == now && read.Bytes("id", 16) != null, "envelope round trip");
        Check(OnlineEnvelope.Read(fresh, guard, now + 1000) == null, "envelope replay accepted");
        Check(OnlineEnvelope.Read(fresh, new ReplayGuard(), now + 300_000) != null && OnlineEnvelope.Read(fresh, new ReplayGuard(), now + 300_001) == null,
            "envelope age limit is not 300 s");
        Check(OnlineEnvelope.Read(fresh, new ReplayGuard(), now - 120_000) != null && OnlineEnvelope.Read(fresh, new ReplayGuard(), now - 120_001) == null,
            "envelope future limit is not 120 s");
        // the id is remembered 600 s, then forgotten (by then the age rule refuses it anyway)
        var g = new ReplayGuard(maxAgeMs: 10_000_000);
        Check(OnlineEnvelope.Read(fresh, g, now) != null && OnlineEnvelope.Read(fresh, g, now + 599_999) == null && OnlineEnvelope.Read(fresh, g, now + 600_000) != null,
            "id memory is not 600 s");
        foreach (var bad in new[]
                 {
                     "{\"t\":" + now + "}", "{\"id\":\"AAAAAAAAAAAAAAAAAAAAAA\"}", "{\"t\":" + now + ".5,\"id\":\"AAAAAAAAAAAAAAAAAAAAAA\"}",
                     "{\"t\":\"" + now + "\",\"id\":\"AAAAAAAAAAAAAAAAAAAAAA\"}", "{\"t\":" + now + ",\"id\":\"AAAA\"}",
                     "{\"t\":" + now + ",\"id\":\"AAAAAAAAAAAAAAAAAAAAAA\",\"t\":" + now + "}", "[1]", "\ufeff{}",
                 })
            Check(OnlineEnvelope.Read(Encoding.UTF8.GetBytes(bad), new ReplayGuard(), now) == null, "envelope accepted: " + bad);
        Check(OnlineEnvelope.Read(new byte[] { (byte)'{', 0xff, (byte)'}' }, new ReplayGuard(), now) == null, "envelope accepted invalid UTF-8");
        var small = new ReplayGuard(capacity: 2);
        Check(OnlineEnvelope.Read(OnlineEnvelope.Wrap(new JsonObject(), now), small, now) != null && OnlineEnvelope.Read(OnlineEnvelope.Wrap(new JsonObject(), now), small, now) != null &&
              OnlineEnvelope.Read(OnlineEnvelope.Wrap(new JsonObject(), now), small, now) == null, "a full replay memory forgot an id instead of refusing");
        Check(OnlineEnvelope.Read(OnlineEnvelope.Wrap(new JsonObject(), now + 600_000), small, now + 600_000) != null, "replay memory never expires");
        var threw = false;
        try { OnlineEnvelope.Wrap(new JsonObject { ["t"] = 1 }, now); } catch (ArgumentException) { threw = true; }
        Check(threw, "envelope took a caller's t");
    }

    // ---------------------------------------------------------------- shared vector files

    private static void Vectors()
    {
        var generated = OnlineVectors.Generate();
        string csPath;
        try { csPath = WorldJoinTests.RepoFile(OnlineVectors.CsFile); }
        catch (FileNotFoundException) { throw new InvalidOperationException("cs.json is missing: run SeamlessTests --online-vectors <repo>/" + OnlineVectors.CsFile); }
        var committed = File.ReadAllText(csPath).Replace("\r\n", "\n");
        Check(committed == generated, "cs.json differs from the generator (run SeamlessTests --online-vectors " + OnlineVectors.CsFile + ")");
        var checkedCs = 0;
        foreach (var backend in new[] { P256.Cng, P256.Bc })
        {
            P256.Override = backend;
            checkedCs = OnlineVectors.Verify(committed, "cs.json on " + backend.Name);
        }
        OnlineCrypto.ForceManagedSymmetric = true;
        OnlineVectors.Verify(committed, "cs.json with managed AES / HKDF / PBKDF2");
        OnlineCrypto.ForceManagedSymmetric = false;
        P256.Override = null;
        string? jsPath = null;
        try { jsPath = WorldJoinTests.RepoFile(OnlineVectors.JsFile); } catch (FileNotFoundException) { }
        if (jsPath != null)
        {
            var js = File.ReadAllText(jsPath);
            var checkedJs = 0;
            foreach (var backend in new[] { P256.Cng, P256.Bc })
            {
                P256.Override = backend;
                checkedJs = OnlineVectors.Verify(js, "js.json on " + backend.Name);
            }
            P256.Override = null;
            Console.WriteLine($"PASS: shared vectors: cs.json {checkedCs} entries, js.json {checkedJs} entries, on CNG and BouncyCastle");
        }
        else Console.WriteLine($"PASS: shared vectors: cs.json {checkedCs} entries on CNG and BouncyCastle (no js.json yet)");
    }

    // ---------------------------------------------------------------- identity copies

    private static void Identity()
    {
        var root = Path.Combine(Path.GetTempPath(), "nw-identity-" + Guid.NewGuid().ToString("N"));
        try
        {
            var (p1, b1) = OnlineIdentity.Locations(Path.Combine(root, "one"), true, Path.Combine(root, "local"));
            var (p2, b2) = OnlineIdentity.Locations(Path.Combine(root, "two"), true, Path.Combine(root, "local"));
            Check(b1 == Path.Combine(root, "one", "backup", OnlineIdentity.FileName) && !b1.StartsWith(Path.Combine(root, "local")),
                "with BB_LAUNCHER_CONFIG_DIR the second copy left the config dir");
            Check(OnlineIdentity.Locations(@"C:\cfg", false, @"C:\local").Backup == Path.Combine(@"C:\local", "nightwatch", OnlineIdentity.FileName),
                "default second copy is not under LOCALAPPDATA\\nightwatch");

            var first = OnlineIdentity.LoadOrCreate(p1, b1);
            Check(first.How == IdentityLoad.Created && File.Exists(p1) && File.Exists(b1), "first start: " + first.How);
            var other = OnlineIdentity.LoadOrCreate(p2, b2);
            Check(!Same(first.SignPub, other.SignPub) && first.FriendCode != other.FriendCode, "two config dirs gave one identity");
            var again = OnlineIdentity.LoadOrCreate(p1, b1);
            Check(again.How == IdentityLoad.Loaded && Same(again.SignPub, first.SignPub) && Same(again.DhPub, first.DhPub), "identity not loaded again");
            Check(again.ToString() == "online identity " + first.FriendCode, "ToString shows more than the friend code");

            var text = File.ReadAllText(p1);
            Check(!text.Contains(B64u.Encode(KeyOf(first))) && text.Contains("\"sign_priv\":\"dpapi:"), "a private key is stored unwrapped");

            // damaged primary (one byte), backup good: repaired from the backup, the damaged file kept aside
            File.WriteAllText(p1, text.Replace("\"dh_pub\":\"", "\"dh_pub\":\"A"));
            var repaired = OnlineIdentity.LoadOrCreate(p1, b1);
            Check(repaired.How == IdentityLoad.Repaired && Same(repaired.SignPub, first.SignPub) && File.ReadAllText(p1) == text && File.Exists(p1 + ".damaged"),
                "damaged primary not repaired: " + repaired.How);
            // missing backup
            File.Delete(b1);
            Check(OnlineIdentity.LoadOrCreate(p1, b1).How == IdentityLoad.Repaired && File.ReadAllText(b1) == text, "missing backup not repaired");
            // truncated backup, then a backup that is not a file of ours
            File.WriteAllText(b1, text[..40]);
            Check(OnlineIdentity.LoadOrCreate(p1, b1).How == IdentityLoad.Repaired && File.ReadAllText(b1) == text, "truncated backup not repaired");
            File.WriteAllBytes(b1, new byte[] { 0xff, 0xfe, 0 });
            Check(OnlineIdentity.LoadOrCreate(p1, b1).How == IdentityLoad.Repaired && File.ReadAllText(b1) == text, "garbage backup not repaired");

            // a copy from another user or PC: the checksum is right but DPAPI cannot open the keys
            var foreign = Foreign(text);
            Check(OnlineIdentity.Parse(foreign) == null, "a key wrapped for another user was accepted");
            File.WriteAllText(p1, foreign);
            Check(OnlineIdentity.LoadOrCreate(p1, b1).How == IdentityLoad.Repaired && File.ReadAllText(p1) == text, "another user's copy was not replaced");
            // keys that open but belong to other public keys
            Check(OnlineIdentity.Parse(SwapKeys(text, File.ReadAllText(p2))) == null, "an identity with another identity's private key was accepted");

            // both damaged: a new identity, flagged
            File.WriteAllText(p1, foreign);
            File.WriteAllText(b1, "{}");
            var recreated = OnlineIdentity.LoadOrCreate(p1, b1);
            Check(recreated.How == IdentityLoad.Recreated && !Same(recreated.SignPub, first.SignPub) && OnlineIdentity.LoadOrCreate(p1, b1).How == IdentityLoad.Loaded,
                "both copies damaged: " + recreated.How);
            Check(File.ReadAllText(b1 + ".damaged") == "{}", "the unreadable backup was not kept aside");

            // a plain (unwrapped) private key never loads, even with a right checksum
            Check(OnlineIdentity.Parse(Unwrapped(text, first)) == null, "an unwrapped private key was accepted");
        }
        finally
        {
            try { Directory.Delete(root, true); } catch (IOException) { }
        }
    }

    private static byte[] KeyOf(OnlineIdentity identity) =>
        (byte[])typeof(OnlineIdentity).GetField("_signPriv", System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Instance)!.GetValue(identity)!;

    private static string Rewrite(string text, Func<JsonObject, JsonObject> change)
    {
        var body = change(JsonNode.Parse(text.Split('\n')[1])!.AsObject()).ToJsonString();
        return "nw-identity-v1 " + Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(body))).ToLowerInvariant() + "\n" + body + "\n";
    }

    private static string Foreign(string text) => Rewrite(text, json =>
    {
        json["sign_priv"] = "dpapi:" + Convert.ToBase64String(RandomNumberGenerator.GetBytes(230));
        return json;
    });

    private static string SwapKeys(string text, string otherText) => Rewrite(text, json =>
    {
        var other = JsonNode.Parse(otherText.Split('\n')[1])!.AsObject();
        json["sign_priv"] = other["sign_priv"]!.GetValue<string>();
        return json;
    });

    private static string Unwrapped(string text, OnlineIdentity identity) => Rewrite(text, json =>
    {
        json["sign_priv"] = B64u.Encode(KeyOf(identity));
        return json;
    });

    // ---------------------------------------------------------------- names

    private static void Names()
    {
        var cases = new (string In, string Out)[]
        {
            ("Gehrman", "Gehrman"),
            ("  Lady   Maria \t of\nthe  Tower ", "Lady Maria of the Tower"),
            ("Eve\u202Elin\u202C", "Evelin"),                              // RLO / PDF
            ("\u2066Iso\u2069late\u200E\u200F", "Isolate"),                // isolates, LRM / RLM
            ("Ze\u200Bro\u200C\u200Dwidth\uFEFF", "Zerowidth"),
            ("Cafe\u0301", "Caf\u00e9"),                                  // NFC
            ("q\u0346\u0346\u0346\u0346\u0346x", "q\u0346\u0346x"),        // zalgo: at most two marks in a row
            ("Cafe\u0301\u0346\u0346\u0346", "Caf\u00e9\u0346\u0346"),   // NFC first, then the cap
            ("\U0001F319 Moon \U0001F44D\U0001F3FD", "\U0001F319 Moon \U0001F44D\U0001F3FD"),
            ("\U0001F468\u200D\U0001F469\u200D\U0001F467", "\U0001F468\U0001F469\U0001F467"),  // ZWJ dropped (Cf)
            ("\u72E9\u4EBA\u306E\u591C", "\u72E9\u4EBA\u306E\u591C"),
            ("\ud55c\uad6d\uc5b4", "\ud55c\uad6d\uc5b4"),
            ("", "Player"),
            ("   ", "Player"),
            ("\u200B\u202E\uFEFF", "Player"),
            ("\u3164\u115F\u1160\uFFA0", "Player"),                        // Hangul fillers
            ("\uE000Private\uDB80\uDC00", "Private"),                      // private use (BMP and plane 15)
            ("Un\u0378assigned", "Unassigned"),
            ("Lone\uD800Surrogate\uDC00", "LoneSurrogate"),
            ("Bell\u0007Tab\u0009End\u0085", "BellTab End"),
            ("A\u2028B\u2029C\u00A0D\u3000E", "A B C D E"),
            ("<Bold>[url]&amp;", "<Bold>[url]&amp;"),                      // plain text: shown as typed, never parsed
            (new string('x', 1000), new string('x', 24)),
            (string.Concat(Enumerable.Repeat("\U0001F319", 30)), string.Concat(Enumerable.Repeat("\U0001F319", 24))),
            (string.Concat(Enumerable.Repeat("e\u0301", 30)), string.Concat(Enumerable.Repeat("\u00e9", 24))),
        };
        foreach (var (input, output) in cases)
        {
            var got = NameRules.Clean(input);
            Check(got == output, $"name '{Escape(input)}' cleaned to '{Escape(got)}', expected '{Escape(output)}'");
            Check(NameRules.Clean(got) == got, "cleaning is not stable for " + Escape(input));
        }
        Check(NameRules.Clean(null) == "Player" && NameRules.CleanLabel("") == "" && NameRules.CleanLabel(null) == "", "empty fallbacks");
        Check(NameRules.CleanLabel(new string('m', 100)) == new string('m', 32) && NameRules.CleanLabel("Nocturne\u202E 1.2") == "Nocturne 1.2", "mod label rules");
        // long grapheme clusters (an endless Hangul jamo run, a base with many marks) cannot blow up the length
        var jamo = NameRules.Clean(new string('\u1100', 500) + "\u1161");
        Check(jamo == "Player" || jamo.Length <= 24 * 12, "jamo run length: " + jamo.Length);
        Check(new System.Globalization.StringInfo(NameRules.Clean(string.Concat(Enumerable.Repeat("\U0001F1EF\U0001F1F5", 40)))).LengthInTextElements == 24,
            "flags not counted as text elements");
    }

    private static string Escape(string text) => string.Concat(text.Select(c => c is < ' ' or > '~' ? $"\\u{(int)c:X4}" : c.ToString()));

    // ---------------------------------------------------------------- endpoint rules and strict decoders

    private static void Endpoints()
    {
        // The engine's own spellings: a literal from engine/docs/party/network_robustness.md and an independent transliteration of
        // party_rudp.cpp; the BBP3 codes are the ones PartyCodeTests checks against party_code.cpp.
        var g = GuestCodes.DecodeGuest4("BBG1-0ZR0-000V-PPCD");
        Check(g != null && g.Address.ToString() == "127.0.0.1" && g.Port == 47961 && g.Code == "BBG1-0ZR0-000V-PPCD", "BBG1 engine literal");
        Check(GuestCodes.EncodeGuest4(IPAddress.Parse("198.51.100.20"), 9307) == "BBG1-1HHK-CGA2-8PRH" &&
              GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.4"), 40000) == "BBG1-0208-0G29-RG4A", "BBG1 encoder");
        Check(GuestCodes.EncodeGuest6(IPAddress.Parse("2606:4700:4700::1111"), 9307) == "BBG6-4R34-E027-0000-0000-0000-000H-24J5-Q20" &&
              GuestCodes.EncodeGuest6(IPAddress.Parse("2a00:1450:4001:82a::200e"), 51000) == "BBG6-5801-8M20-0442-M000-0000-0010-1V3K-HXR", "BBG6 encoder");
        var g6 = GuestCodes.DecodeGuest("bbg6-4r34-e027-0000-0000-0000-000h-24j5-q20");
        Check(g6 is { Kind: CodeKind.Guest6, Port: 9307 } && g6.Address.Equals(IPAddress.Parse("2606:4700:4700::1111")), "BBG6 decode");
        Check(GuestCodes.DecodeGuest("BBG10ZR0000VPPCD")?.Code == "BBG1-0ZR0-000V-PPCD", "BBG1 without dashes");

        var partyCases = new (bool Lan, bool Password, byte[] Ip, int Port, byte[] Secret, string Code)[]
        {
            (false, false, new byte[] { 203, 0, 113, 7 }, 9307, H("0123456789AB"), "BBP3-HJR0-E43G-28T5-CY4T-QXD"),
            (false, true, new byte[] { 203, 0, 113, 7 }, 9307, H("DEADBEEF"), "BBP3-NJR0-E43X-XBDY-XZMY"),
            (false, false, new byte[] { 203, 0, 113, 7 }, 9400, H("0123456789AB"), "BBP3-1JR0-E43J-9E01-4D2P-F2DB-30"),
            (false, true, new byte[] { 203, 0, 113, 7 }, 9400, H("DEADBEEF"), "BBP3-5JR0-E43J-9E6Y-NPZE-ZG6"),
            (true, false, new byte[] { 0, 0, 0, 22 }, 9307, H("0123456789AB"), "BBP3-J5G1-4D2P-F2DB-9D"),
            (true, true, new byte[] { 0, 0, 0, 22 }, 9307, H("DEADBEEF"), "BBP3-P5PY-NPZE-ZP4"),
            (false, false, new byte[] { 255, 255, 255, 255 }, 65535, H("0123456789AB"), "BBP3-1ZZZ-ZZZZ-ZZR1-4D2P-F2DB-ED"),
        };
        foreach (var c in partyCases)
        {
            var p = GuestCodes.DecodeParty(c.Code);
            Check(p != null && p.Lan == c.Lan && p.Password == c.Password && !p.RelayOnly && p.Ipv4.SequenceEqual(c.Ip) && p.Port == c.Port &&
                  p.Secret.SequenceEqual(c.Secret) && p.Code == c.Code, "BBP3 decode " + c.Code);
            Check(GuestCodes.DecodeParty(c.Code.ToLowerInvariant()) != null, "BBP3 lower case " + c.Code);
        }
        var relay = new PartyCodeInfo(false, true, true, new byte[] { 8, 8, 8, 8 }, 9307, H("01020304"), IPAddress.Parse("2606:4700:4700::1111").GetAddressBytes());
        Check(relay.Code.EndsWith("+6-4R34-E027-0000-0000-0000-000H-24JG", StringComparison.Ordinal), "BBP3 +6 tail differs from the engine's");
        Check(GuestCodes.DecodeParty(relay.Code) is { RelayOnly: true, Ipv6: { Length: 16 } } back && back.Code == relay.Code, "BBP3 relay flag and +6 tail");
        var plainRelay = relay with { RelayOnly = false, Ipv6 = null };
        Check(PartyCodes.Encode(false, true, new byte[] { 8, 8, 8, 8 }, 9307, H("0102030400000000")) == plainRelay.Code, "BBP3 encoder differs from PartyCodes.Encode");

        // decoder negatives
        var good4 = "BBG1-0ZR0-000V-PPCD";
        var good6 = "BBG6-4R34-E027-0000-0000-0000-000H-24J5-Q20";
        var goodP = "BBP3-NJR0-E43X-XBDY-XZMY";
        foreach (var bad in new[]
                 {
                     "BBG1-0ZR0-000V-PPCE",            // CRC
                     "BBG1-0ZR0-000V-PPC",             // short
                     "BBG1-0ZR0-000V-PPCDD",           // long
                     "BBG1-2ZR0-000V-PPCD",            // a bit above the 56
                     "BBG1-0ZR0-000V-PPCD ",           // blank
                     "BBG1-OZR0-000V-PPCD",            // O for 0 (the engine's typing aid, not here)
                     "BBGI-0ZR0-000V-PPCD", "BBG6-0ZR0-000V-PPCD", "BBP3-0ZR0-000V-PPCD", "XBG1-0ZR0-000V-PPCD", "",
                     GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.8.8"), 1)[..^4] + "0000",
                 })
            Check(GuestCodes.DecodeGuest4(bad) == null && GuestCodes.DecodeGuest(bad) == null, "BBG1 accepted: " + bad);
        Check(GuestCodes.DecodeGuest4(PortZero4()) == null, "BBG1 with port 0 accepted");
        foreach (var bad in new[] { good6[..^1] + "1", good6[..^1], good6 + "0", good6[..^1] + "R", good6.Replace("BBG6", "BBG1") })
            Check(GuestCodes.DecodeGuest6(bad) == null, "BBG6 accepted: " + bad);
        foreach (var bad in new[]
                 {
                     goodP[..^1] + "0", goodP[..^1], goodP + "0", goodP.Replace("BBP3", "BBP2"), goodP.Replace("BBP3", "BBPE"),
                     "BBP2-HJR0-E43G-28T5-CY4T-QXD", "203.0.113.7:9307", goodP + "+6-0000", goodP + "+7-4R34-E027-0000-0000-0000-000H-24JG",
                     goodP + "+6-4R34-E027-0000-0000-0000-000H-24JH", goodP + " ",
                 })
            Check(GuestCodes.DecodeParty(bad) == null, "BBP3 accepted: " + bad);
        // the explicit-port spelling of 9307 decodes in the engine but is not canonical: refused
        Check(GuestCodes.DecodeParty(ExplicitDefaultPort()) == null, "non-canonical BBP3 accepted");

        // endpoint rules
        var refused4 = new[]
        {
            "0.0.0.0", "0.1.2.3", "10.0.0.1", "10.8.0.5", "100.64.0.1", "100.127.255.254", "127.0.0.1", "169.254.1.1", "172.16.0.1", "172.31.255.1",
            "192.0.0.1", "192.0.2.1", "192.88.99.1", "192.168.1.10", "198.18.0.1", "198.19.255.1", "198.51.100.20", "203.0.113.7", "224.0.0.1",
            "239.255.255.250", "240.0.0.1", "255.255.255.255",
        };
        foreach (var ip in refused4)
            Check(!EndpointRules.Allowed(EndpointScope.Internet, IPAddress.Parse(ip), 9307), "Internet endpoint accepted: " + ip);
        foreach (var ip in new[] { "8.8.8.8", "1.1.1.1", "100.63.255.255", "100.128.0.1", "172.15.0.1", "172.32.0.1", "26.1.2.3", "25.1.2.3", "192.169.0.1", "223.255.255.254" })
            Check(EndpointRules.Allowed(EndpointScope.Internet, IPAddress.Parse(ip), 9307), "public endpoint refused: " + ip);
        foreach (var ip in new[]
                 {
                     "::", "::1", "::ffff:8.8.8.8", "fc00::1", "fd12:3456::1", "fe80::1", "ff02::1", "2001::1", "2001:0:4136:e378::1", "2001:db8::1",
                     "2002:808:808::1", "3fff::1", "100::1", "64:ff9b::808:808", "2001:2::1", "2001:10::1",
                 })
            Check(!EndpointRules.Allowed(EndpointScope.Internet, IPAddress.Parse(ip), 9307), "Internet IPv6 endpoint accepted: " + ip);
        foreach (var ip in new[] { "2606:4700:4700::1111", "2a00:1450:4001:82a::200e", "2001:200::1", "3ffe::1", "3fff:1000::1" })
            Check(EndpointRules.Allowed(EndpointScope.Internet, IPAddress.Parse(ip), 9307), "public IPv6 refused: " + ip);
        Check(!EndpointRules.Allowed(EndpointScope.Internet, IPAddress.Parse("fe80::1%3"), 9307), "scoped IPv6 accepted");
        foreach (var port in new[] { 0, 1, 80, 1023, 65536, -1 })
            Check(!EndpointRules.Allowed(EndpointScope.Internet, IPAddress.Parse("8.8.8.8"), port), "port accepted: " + port);
        Check(EndpointRules.Allowed(EndpointScope.Internet, IPAddress.Parse("8.8.8.8"), 1024) && EndpointRules.Allowed(EndpointScope.Internet, IPAddress.Parse("8.8.8.8"), 65535),
            "port bounds");
        foreach (var ip in new[] { "10.8.0.2", "10.8.1.77", "10.8.3.254" })
            Check(EndpointRules.Allowed(EndpointScope.Vpn, IPAddress.Parse(ip), 9307), "tunnel address refused: " + ip);
        foreach (var ip in new[] { "10.8.0.0", "10.8.0.1", "10.8.3.255", "10.8.4.1", "10.9.0.2", "192.168.1.10", "8.8.8.8", "::1" })
            Check(!EndpointRules.Allowed(EndpointScope.Vpn, IPAddress.Parse(ip), 9307), "VPN endpoint outside the tunnel accepted: " + ip);

        // decode + rules
        var publicGuest = GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.4"), 40000);
        Check(EndpointRules.AcceptGuestCode(publicGuest, EndpointScope.Internet)?.Code == publicGuest, "public guest code refused");
        Check(EndpointRules.AcceptGuestCode(good4, EndpointScope.Internet) == null, "loopback guest code accepted");
        Check(EndpointRules.AcceptGuestCode(GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.4"), 80), EndpointScope.Internet) == null, "guest code with port 80 accepted");
        Check(EndpointRules.AcceptGuestCode(good6, EndpointScope.Internet) != null && EndpointRules.AcceptGuestCode(good6, EndpointScope.Vpn) == null, "BBG6 scopes");
        Check(EndpointRules.AcceptGuestCode(GuestCodes.EncodeGuest4(IPAddress.Parse("10.8.2.9"), 9307), EndpointScope.Vpn) != null &&
              EndpointRules.AcceptGuestCode(GuestCodes.EncodeGuest4(IPAddress.Parse("10.8.2.9"), 9307), EndpointScope.Internet) == null, "tunnel guest code scopes");
        Check(EndpointRules.AcceptRelayCode(publicGuest, EndpointScope.Internet) != null && EndpointRules.AcceptRelayCode(good6, EndpointScope.Internet) == null,
            "relay codes are BBG1 only");
        var internetParty = PartyCodes.Encode(false, true, new byte[] { 8, 8, 4, 4 }, 9307, H("DEADBEEF00000000"));
        Check(EndpointRules.AcceptPartyCode(internetParty, EndpointScope.Internet) != null && EndpointRules.AcceptPartyCode(internetParty, EndpointScope.Vpn) == null,
            "Internet party code scopes");
        Check(EndpointRules.AcceptPartyCode(goodP, EndpointScope.Internet) == null, "party code with a documentation address accepted");
        Check(EndpointRules.AcceptPartyCode("BBP3-P5PY-NPZE-ZP4", EndpointScope.Internet) == null && EndpointRules.AcceptPartyCode("BBP3-P5PY-NPZE-ZP4", EndpointScope.Vpn) == null,
            "LAN party code accepted");
        var vpnParty = PartyCodes.Encode(false, false, new byte[] { 10, 8, 1, 20 }, 9307, H("0123456789AB0000"));
        Check(EndpointRules.AcceptPartyCode(vpnParty, EndpointScope.Vpn) != null && EndpointRules.AcceptPartyCode(vpnParty, EndpointScope.Internet) == null, "VPN party code scopes");
        var tailPrivate = new PartyCodeInfo(false, false, false, new byte[] { 8, 8, 4, 4 }, 9307, H("0123456789AB"), IPAddress.Parse("fd00::1").GetAddressBytes()).Code;
        Check(EndpointRules.AcceptPartyCode(tailPrivate, EndpointScope.Internet) == null, "party code with a private IPv6 tail accepted");
    }

    private static string PortZero4()
    {
        // a well-formed BBG1 (right CRC) for 8.8.8.8:0, built by hand since the encoder refuses port 0
        var b = new byte[] { 8, 8, 8, 8, 0, 0, 0 };
        byte crc = 0x5a;
        foreach (var x in b.AsSpan(0, 6)) { crc ^= x; for (var i = 0; i < 8; i++) crc = (byte)((crc & 0x80) != 0 ? crc << 1 ^ 7 : crc << 1); }
        b[6] = crc;
        ulong v = 0;
        foreach (var x in b) v = v << 8 | x;
        const string alphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
        return "BBG1-" + string.Concat(Enumerable.Range(0, 12).Select(i => alphabet[(int)(v >> (5 * (11 - i)) & 31)]));
    }

    private static string ExplicitDefaultPort()
    {
        // BBP3 with the default-port flag clear and port 9307 written out (wire 2 = password), CRC right
        var bits = new List<int>();
        void Put(uint value, int n) { for (var i = n - 1; i >= 0; i--) bits.Add((int)(value >> i & 1)); }
        Put(2, 4);
        foreach (var x in new byte[] { 8, 8, 4, 4 }) Put(x, 8);
        Put(9307, 16);
        foreach (var x in H("DEADBEEF")) Put(x, 8);
        var payload = bits.Count;
        var symbols = (payload + 8 + 4) / 5;
        var k = symbols * 5 - payload;
        uint[] polys = { 0x07, 0x119, 0x233, 0x385, 0x80F };
        uint mask = (1u << k) - 1, reg = mask;
        for (var i = 0; i < payload; i++)
        {
            var top = (reg >> (k - 1) & 1) ^ (uint)bits[i];
            reg = reg << 1 & mask;
            if (top != 0) reg ^= polys[k - 8];
        }
        Put(reg, k);
        const string alphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
        var text = "BBP3";
        for (var i = 0; i < symbols; i++)
        {
            if (i % 4 == 0) text += "-";
            var v = 0;
            for (var b = 0; b < 5; b++) v = v << 1 | bits[i * 5 + b];
            text += alphabet[v];
        }
        return text;
    }

    // ---------------------------------------------------------------- party_command.json

    private static void CommandFile()
    {
        Check(Encoding.UTF8.GetString(PartyCommandWriter.Serialize(PartyAction.AddGuestCode, "BBG1-0ZR0-000V-PPCD")) ==
              "{\"action\":\"add_guest_code\",\"name\":\"BBG1-0ZR0-000V-PPCD\"}", "command bytes");
        Check(Encoding.UTF8.GetString(PartyCommandWriter.Serialize(PartyAction.Quit, "")) == "{\"action\":\"quit\",\"name\":\"\"}", "quit bytes");
        // the bytes the old writer made (anonymous object, default escaping) for every caller's value
        foreach (var (action, name) in new[] { ("quit", ""), ("add_guest_code", "BBG1-AAAA, bbg6-x\n<&'\"+\u00e9"), ("add_relay_code", "BBG1-0ZR0-000V-PPCD"), ("kick", "Name \u00e9") })
            Check(PartyCommandWriter.Serialize(PartyCommandWriter.Parse(action)!.Value, name).SequenceEqual(System.Text.Json.JsonSerializer.SerializeToUtf8Bytes(new { action, name })),
                "command bytes differ from the old writer for " + action);
        Check(PartyCommandWriter.Parse("delete_saves") == null && PartyCommandWriter.Parse("QUIT") == null, "unknown command name accepted");
        var threw = false;
        try { PartyCommandWriter.Serialize(PartyAction.AddGuestCode, new string('x', 4096)); } catch (ArgumentException) { threw = true; }
        Check(threw, "a command the game would ignore (>= 4096 bytes) was written");

        var dir = Path.Combine(Path.GetTempPath(), "nw-command-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(dir);
        try
        {
            // what the game takes from the queue's file, without the seq
            var game = new GameCommandFake(dir);
            string Taken()
            {
                var list = game.Poll();
                if (list.Count != 1) return "count " + list.Count;
                list[0].Remove("seq");
                return list[0].ToJsonString();
            }
            var guest = EndpointRules.AcceptGuestCode("bbg1-0208-0g29-rg4a", EndpointScope.Internet)!;
            PartyCommandWriter.AddGuestCode(dir, guest);
            Check(!File.Exists(Path.Combine(dir, PartyCommandWriter.FileName + ".tmp")) && Taken() == "{\"action\":\"add_guest_code\",\"name\":\"BBG1-0208-0G29-RG4A\"}",
                "guest code command (canonical code, no temp left)");
            var six = GuestCodes.DecodeGuest6("BBG6-4R34-E027-0000-0000-0000-000H-24J5-Q20")!;
            PartyCommandWriter.AddGuestCodes(dir, new[] { guest, six, guest });
            Check(Taken() == "{\"action\":\"add_guest_code\",\"name\":\"BBG1-0208-0G29-RG4A,BBG6-4R34-E027-0000-0000-0000-000H-24J5-Q20\"}", "several guest codes in one command");
            PartyCommandWriter.AddGuestCodes(dir, new[] { guest, six }, c => c == guest ? "hard" : "nonsense");
            Check(Taken() == "{\"action\":\"add_guest_code\",\"name\":\"BBG1-0208-0G29-RG4A@hard,BBG6-4R34-E027-0000-0000-0000-000H-24J5-Q20\"}",
                "guest codes with the guest's NAT word");
            threw = false;
            try
            {
                PartyCommandWriter.AddGuestCodes(dir, Enumerable.Range(1, 33).Select(i => GuestCodes.DecodeGuest4(GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.8." + i), 9307))!));
            }
            catch (ArgumentException) { threw = true; }
            Check(threw, "more than 32 guest codes in one command");
            PartyCommandWriter.AddRelayCode(dir, guest);
            Check(Taken() == "{\"action\":\"add_relay_code\",\"name\":\"BBG1-0208-0G29-RG4A\"}", "relay command");
            threw = false;
            try { PartyCommandWriter.AddRelayCode(dir, GuestCodes.DecodeGuest6("BBG6-4R34-E027-0000-0000-0000-000H-24J5-Q20")!); } catch (ArgumentException) { threw = true; }
            Check(threw, "a BBG6 code was written as a relay code");
            threw = false;
            try { SeamlessSession.PostCommand(dir, "format_c"); } catch (ArgumentException) { threw = true; }
            Check(threw, "PostCommand wrote an unknown action");
        }
        finally { Directory.Delete(dir, true); }
    }
}
