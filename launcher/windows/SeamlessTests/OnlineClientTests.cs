using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;

/// <summary>The online client of step 3 (Core/Online: OnlineClient, OnlineFrames, MailboxLogic, MailboxSessions,
/// OnlineService) without the Worker: strict frame and blob parsing, the guest-code and relay rules as pure functions,
/// backoff, the server address rules, the master switch, and the transport against misbehaving local servers (garbage,
/// slow drip, oversize, mid-frame close, close codes). No game, no Internet.</summary>
internal static class OnlineClientTests
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException(message);
    }

    private static GuestEndpoint G4(string ip, int port) => GuestCodes.DecodeGuest4(GuestCodes.EncodeGuest4(IPAddress.Parse(ip), port))!;
    private static GuestEndpoint G6(string ip, int port) => GuestCodes.DecodeGuest6(GuestCodes.EncodeGuest6(IPAddress.Parse(ip), port))!;
    private static readonly Func<GuestEndpoint, bool> Internet = CodePolicy.Internet(false);

    internal static void Run()
    {
        Frames();
        Blobs();
        Intake();
        Relays();
        Rules();
        Server();
        Switch();
        Pins();
        Transport().GetAwaiter().GetResult();
        Console.WriteLine("PASS: online client: frame and blob parsing, guest-code and relay rules, backoff, server address, master switch, pins, transport against misbehaving servers");
    }

    // ---------------------------------------------------------------- server frames

    private static void Frames()
    {
        var nonce = B64u.Encode(new byte[32]);
        Check(ServerFrames.Parse($"{{\"type\":\"challenge\",\"nonce\":\"{nonce}\"}}") is { Known: true, Type: "challenge" }, "challenge refused");
        // unknown fields in a known frame are ignored (PROTOCOL 2.1), unknown types arrive as not known
        Check(ServerFrames.Parse($"{{\"type\":\"challenge\",\"nonce\":\"{nonce}\",\"extra\":1}}") is { Known: true }, "extra field refused");
        Check(ServerFrames.Parse("{\"type\":\"something_new\",\"x\":[1]}") is { Known: false }, "unknown type not passed as unknown");
        var bad = new[]
        {
            "", "[]", "\"x\"", "{}", "{\"type\":1}", "{\"type\":\"Challenge\"}", "{\"type\":\"challenge\"}",
            $"{{\"type\":\"challenge\",\"nonce\":\"{nonce}=\"}}",                       // padding
            $"{{\"type\":\"challenge\",\"nonce\":\"{nonce[..^1]}\"}}",                  // wrong length
            $"{{\"type\":\"challenge\",\"nonce\":\"{nonce[..^1]}B\"}}",                 // non-canonical last symbol
            $"{{\"type\":\"challenge\",\"nonce\":\"{nonce.Replace('A', '+')}\"}}",      // other alphabet
            $"{{\"type\":\"challenge\",\"type\":\"challenge\",\"nonce\":\"{nonce}\"}}", // a key twice
            "﻿{\"type\":\"resync\"}",                                               // byte-order mark
            "{\"type\":\"resync\",\"a\":{\"b\":{\"c\":{\"d\":{}}}}}",                    // depth 5
            "{\"type\":\"resync\",\"a\":" + new string('[', 40) + new string(']', 40) + "}",
            "{\"type\":\"ready\",\"server_ms\":1.5}", "{\"type\":\"ready\",\"server_ms\":\"1\"}",
            "{\"type\":\"ready\",\"server_ms\":1,\"owner\":\"yes\"}",
            "{\"type\":\"blob\",\"id\":\"" + B64u.Encode(new byte[16]) + "\",\"to\":\"Host\",\"blob\":\"" + B64u.Encode(new byte[40]) + "\"}",
            "{\"type\":\"blob\",\"id\":\"" + B64u.Encode(new byte[16]) + "\",\"to\":\"host\",\"blob\":\"" + B64u.Encode(new byte[27]) + "\"}",
            "{\"type\":\"blob\",\"id\":\"" + B64u.Encode(new byte[16]) + "\",\"to\":\"host\",\"blob\":\"" + B64u.Encode(new byte[2049]) + "\"}",
            "{\"type\":\"take_ok\",\"blobs\":[{\"id\":\"x\",\"blob\":\"y\"}]}",
            "{\"type\":\"error\",\"code\":\"Bad Code\"}",
            "{\"type\":\"resync\"", "{\"type\":\"resync\"}x", "{'type':'resync'}",
        };
        foreach (var text in bad) Check(ServerFrames.Parse(text) == null, "frame accepted: " + text[..Math.Min(text.Length, 80)]);
        Check(ServerFrames.Parse("{\"type\":\"resync\",\"pad\":\"" + new string('a', 16384) + "\"}") == null, "oversized frame accepted");
        Check(ServerFrames.Parse("{\"type\":\"resync\",\"a\":{\"b\":{\"c\":{\"d\":1}}}}") != null, "depth 4 refused");
        var blobs = "[" + string.Join(",", Enumerable.Range(0, 33).Select(_ => "{\"id\":\"" + B64u.Encode(new byte[16]) + "\",\"blob\":\"" + B64u.Encode(new byte[40]) + "\"}")) + "]";
        Check(ServerFrames.Parse("{\"type\":\"take_ok\",\"blobs\":" + blobs + "}") == null, "33 blobs accepted");
        Check(ServerFrames.Parse("{\"type\":\"error\",\"code\":\"slot_taken\",\"ref\":\"hello\"}") is { Known: true }, "error frame refused");
        // fetch answers
        var fetch = StrictJson.Parse("{\"hello\":null,\"blobs\":[]}", 4096)!;
        Check(ServerFrames.FetchHello(fetch, out var list, out var ok) == null && ok && list!.Count == 0, "empty fetch answer");
        fetch = StrictJson.Parse("{\"hello\":{\"owner_pub\":\"AAAA\",\"blob\":\"AAAA\"},\"blobs\":[]}", 4096)!;
        Check(ServerFrames.FetchHello(fetch, out _, out ok) == null && !ok, "malformed hello in a fetch answer accepted");
    }

    // ---------------------------------------------------------------- mailbox blobs

    private static MailboxKeys TestBox() => new(RandomNumberGenerator.GetBytes(16), RandomNumberGenerator.GetBytes(32));

    private static void Blobs()
    {
        var box = TestBox();
        var host = OnlineIdentity.New();
        var (sessPriv, sessPub) = P256.Current.NewKeyPair();
        var (joinPriv, joinPub) = P256.Current.NewKeyPair();
        var now = OnlineEnvelope.NowMs();
        var guest = G4("8.8.4.4", 40000);

        // hello: opens with the slot owner's key only
        var hello = MailboxCrypto.HelloBlob(box, host, sessPub, now);
        Check(MailboxCrypto.OpenHello(box, host.SignPub, hello, new ReplayGuard(), now) is { } h && h.SessPub.AsSpan().SequenceEqual(sessPub), "hello does not open");
        Check(MailboxCrypto.OpenHello(box, OnlineIdentity.New().SignPub, hello, new ReplayGuard(), now) == null, "hello under another owner key accepted");
        Check(MailboxCrypto.OpenHello(TestBox(), host.SignPub, hello, new ReplayGuard(), now) == null, "hello of another mailbox accepted");
        Check(MailboxCrypto.OpenHello(box, host.SignPub, hello, new ReplayGuard(), now + 301_000) == null, "old hello accepted");

        // guest code: the good one, then every refusal
        var guard = new ReplayGuard();
        var blob = MailboxCrypto.GuestCodeBlob(box, sessPub, guest, null, joinPub, false, now);
        var opened = MailboxCrypto.OpenGuestCode(box, sessPriv, blob, guard, now, Internet, out _);
        Check(opened is { Member: false } && opened.Code == guest && opened.Tag.AsSpan().SequenceEqual(OnlineCrypto.Tag(joinPub)), "guest code does not open");
        Check(MailboxCrypto.OpenGuestCode(box, sessPriv, blob, guard, now, Internet, out var why) == null && why == BlobRefusal.Replay, "replayed guest code accepted");
        Check(MailboxCrypto.OpenGuestCode(box, sessPriv, MailboxCrypto.GuestCodeBlob(box, sessPub, guest, null, joinPub, true, now), new ReplayGuard(), now, Internet, out _)
            is { Member: true }, "member flag lost");
        var garbage = RandomNumberGenerator.GetBytes(200);
        Check(MailboxCrypto.OpenGuestCode(box, sessPriv, garbage, new ReplayGuard(), now, Internet, out why) == null && why == BlobRefusal.Outer, "forged blob accepted");
        var otherSession = P256.Current.NewKeyPair();
        Check(MailboxCrypto.OpenGuestCode(box, otherSession.Private, blob, new ReplayGuard(), now, Internet, out why) == null && why == BlobRefusal.NotSealedToUs,
            "blob of another session accepted");
        // wrong kind: the same plaintext sealed as kind 3
        byte[] Inner(JsonObject fields, AeadKind kind = AeadKind.GuestCode) =>
            MailboxCrypto.Outer(box, OnlineCrypto.Seal(sessPub, kind, box.Id, new byte[16], OnlineEnvelope.Wrap(fields, now)));
        JsonObject Fields(string code) => new() { ["guest_code"] = code, ["j"] = B64u.Encode(joinPub) };
        Check(MailboxCrypto.OpenGuestCode(box, sessPriv, Inner(Fields(guest.Code), AeadKind.RelayCandidates), new ReplayGuard(), now, Internet, out why) == null &&
              why == BlobRefusal.NotSealedToUs, "wrong-kind blob accepted");
        foreach (var ip in new[] { "192.168.1.20", "10.0.0.5", "127.0.0.1", "203.0.113.7", "100.64.1.1", "169.254.3.3" })
            Check(MailboxCrypto.OpenGuestCode(box, sessPriv, Inner(Fields(GuestCodes.EncodeGuest4(IPAddress.Parse(ip), 40000))), new ReplayGuard(), now, Internet, out why) == null &&
                  why == BlobRefusal.Code, "private-address guest code accepted: " + ip);
        Check(MailboxCrypto.OpenGuestCode(box, sessPriv, Inner(Fields(GuestCodes.EncodeGuest6(IPAddress.Parse("2001:db8::5"), 40000))), new ReplayGuard(), now, Internet, out why) == null &&
              why == BlobRefusal.Code, "documentation IPv6 guest code accepted");
        Check(MailboxCrypto.OpenGuestCode(box, sessPriv, Inner(Fields(GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.4"), 80))), new ReplayGuard(), now, Internet, out _) == null,
            "guest code with port 80 accepted");
        var extra = Fields(guest.Code);
        extra["note"] = "x";
        Check(MailboxCrypto.OpenGuestCode(box, sessPriv, Inner(extra), new ReplayGuard(), now, Internet, out why) == null && why == BlobRefusal.Json, "unknown key accepted");
        Check(MailboxCrypto.OpenGuestCode(box, sessPriv, Inner(new JsonObject { ["guest_code"] = guest.Code }), new ReplayGuard(), now, Internet, out why) == null &&
              why == BlobRefusal.Json, "missing key accepted");
        var badJ = Fields(guest.Code);
        foreach (var wrong in new[] { B64u.Encode(joinPub) + "=", "+" + B64u.Encode(joinPub)[1..], B64u.Encode(joinPub)[..^2], B64u.Encode(joinPub[..64]) })
        {
            badJ["j"] = wrong;
            Check(MailboxCrypto.OpenGuestCode(box, sessPriv, Inner(badJ), new ReplayGuard(), now, Internet, out _) == null, "bad b64u J accepted");
        }
        var notPoint = Fields(guest.Code);
        notPoint["j"] = B64u.Encode(new byte[65]);
        Check(MailboxCrypto.OpenGuestCode(box, sessPriv, Inner(notPoint), new ReplayGuard(), now, Internet, out why) == null && why == BlobRefusal.JoinKey, "J off the curve accepted");
        var member = Fields(guest.Code);
        member["member"] = "yes";
        Check(MailboxCrypto.OpenGuestCode(box, sessPriv, Inner(member), new ReplayGuard(), now, Internet, out why) == null && why == BlobRefusal.Json, "string member flag accepted");
        // the guest's NAT word travels with its code (the host's game says why a punch failed); only the four words
        Check(MailboxCrypto.OpenGuestCode(box, sessPriv, MailboxCrypto.GuestCodeBlob(box, sessPub, guest, null, joinPub, false, now, "hard"), new ReplayGuard(), now,
            Internet, out _) is { Nat: "hard" }, "nat word lost");
        Check(MailboxCrypto.OpenGuestCode(box, sessPriv, MailboxCrypto.GuestCodeBlob(box, sessPub, guest, null, joinPub, false, now, "weird"), new ReplayGuard(), now,
            Internet, out _) is { Nat: "" }, "unknown nat word sent");
        Check(MailboxCrypto.OpenGuestCode(box, sessPriv, blob, new ReplayGuard(), now, Internet, out _) is { Nat: "" }, "nat word without one");
        foreach (var bad in new JsonNode[] { "symmetric", "", 3 })
        {
            var badNat = Fields(guest.Code);
            badNat["nat"] = bad;
            Check(MailboxCrypto.OpenGuestCode(box, sessPriv, Inner(badNat), new ReplayGuard(), now, Internet, out why) == null && why == BlobRefusal.Json,
                "bad nat word accepted: " + bad.ToJsonString());
        }
        Check(MailboxCrypto.OpenGuestCode(box, sessPriv, Inner(Fields(guest.Code + "0")), new ReplayGuard(), now, Internet, out why) == null && why == BlobRefusal.Code, "damaged code accepted");
        // the game's "BBG1-..., BBG6-..." guest code: both travel, each checked
        var six = G6("2606:4700:4700::1111", 40000);
        var both = MailboxCrypto.GuestCodeBlob(box, sessPub, guest, six, joinPub, false, now);
        Check(MailboxCrypto.OpenGuestCode(box, sessPriv, both, new ReplayGuard(), now, Internet, out _) is { } pair && pair.Code6 == six && pair.All.Count() == 2,
            "BBG6 beside BBG1 lost");
        var docSix = Fields(guest.Code);
        docSix["guest_code6"] = GuestCodes.EncodeGuest6(IPAddress.Parse("2001:db8::7"), 40000);
        Check(MailboxCrypto.OpenGuestCode(box, sessPriv, Inner(docSix), new ReplayGuard(), now, Internet, out why) == null && why == BlobRefusal.Code, "documentation BBG6 beside BBG1 accepted");
        var sixFirst = Fields(six.Code);
        sixFirst["guest_code6"] = six.Code;
        Check(MailboxCrypto.OpenGuestCode(box, sessPriv, Inner(sixFirst), new ReplayGuard(), now, Internet, out _) == null, "guest_code6 beside a BBG6 code accepted");
        Check(MailboxCrypto.OwnCodes(guest.Code + ", " + six.Code, Internet) is { } own && own.Code == guest && own.Code6 == six, "own codes: BBG1 and BBG6");
        Check(MailboxCrypto.OwnCodes(six.Code, Internet) is { } only6 && only6.Code == six && only6.Code6 == null, "own codes: BBG6 only");
        Check(MailboxCrypto.OwnCodes(GuestCodes.EncodeGuest4(IPAddress.Parse("192.168.0.4"), 40000) + ", " + six.Code, Internet) is { Code6: null } p6 && p6.Code == six,
            "own codes: a private BBG1 posted");
        Check(MailboxCrypto.OwnCodes("", Internet) == null && MailboxCrypto.OwnCodes("BBG1-nonsense", Internet) == null &&
              MailboxCrypto.OwnCodes(GuestCodes.EncodeGuest4(IPAddress.Parse("10.1.1.1"), 40000), Internet) == null, "own codes from nothing");
        // loopback only in the local test policy
        var loop = Inner(Fields(GuestCodes.EncodeGuest4(IPAddress.Loopback, 47913)));
        Check(MailboxCrypto.OpenGuestCode(box, sessPriv, loop, new ReplayGuard(), now, CodePolicy.Internet(true), out _) != null, "loopback refused in the test policy");

        // relay candidates (kind 3): to the guest's J only
        var members = new List<GuestEndpoint> { G4("8.8.8.8", 41000), G4("1.1.1.1", 41001) };
        var relay = MailboxCrypto.RelayBlob(box, joinPub, members, now);
        Check(MailboxCrypto.OpenRelay(box, joinPriv, relay, new ReplayGuard(), now, Internet) is { Count: 2 } got && got.SequenceEqual(members), "relay blob does not open");
        Check(MailboxCrypto.OpenRelay(box, P256.Current.NewKeyPair().Private, relay, new ReplayGuard(), now, Internet) == null, "relay blob opens for another J");
        Check(MailboxCrypto.OpenRelay(box, joinPriv, blob, new ReplayGuard(), now, Internet) == null, "a guest-code blob opens as relay candidates");
        var privateRelay = MailboxCrypto.RelayBlob(box, joinPub, new List<GuestEndpoint> { G4("8.8.8.8", 41000), G4("192.168.0.9", 41000) }, now);
        Check(MailboxCrypto.OpenRelay(box, joinPriv, privateRelay, new ReplayGuard(), now, Internet) is { Count: 1 }, "private relay candidate passed");
        var five = Enumerable.Range(0, 5).Select(i => G4("8.8.8.8", 41000 + i)).ToList();
        try { MailboxCrypto.RelayBlob(box, joinPub, five, now); Check(false, "5 relay candidates sealed"); }
        catch (ArgumentException) { }
        try { MailboxCrypto.RelayBlob(box, joinPub, new List<GuestEndpoint> { G6("2606:4700:4700::1111", 41000) }, now); Check(false, "a BBG6 relay candidate sealed"); }
        catch (ArgumentException) { }
    }

    // ---------------------------------------------------------------- host intake (security 4 A)

    private static void Intake()
    {
        var intake = new GuestCodeIntake(4);
        Check(intake.Cap == 8, "cap is max players + 4");
        var now = 1_000_000L;
        Check(intake.Offer(G4("8.8.4.4", 40000), now), "first code refused");
        Check(!intake.Offer(G4("8.8.4.4", 40000), now + 1), "duplicate code taken");
        Check(!intake.Offer(G4("8.8.4.4", 40000), now + 3_600_000), "a code handed earlier this session is taken again");
        for (var i = 1; i < 8; i++) Check(intake.Offer(G4("8.8.4.4", 40000 + i), now + i), "code within the cap refused");
        Check(!intake.Offer(G4("8.8.4.4", 41000), now + 100), "9th distinct code in 60 s taken");
        Check(intake.Offer(G4("8.8.4.4", 41000), now + 60_001), "the window does not slide");
        var batch = intake.TakeBatch();
        Check(batch.Count == 9 && intake.Waiting == 0 && batch.Select(c => c.Code).Distinct().Count() == 9, "batch wrong");
        intake.Return(batch);
        Check(intake.Waiting == 9, "returned batch lost");
        var user = Path.Combine(Path.GetTempPath(), "nw-online-intake-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(user);
        try
        {
            var game = new GameCommandFake(user);
            PartyCommandWriter.AddGuestCodes(user, intake.TakeBatch());
            var command = game.Poll().Single();
            Check((string?)command["action"] == "add_guest_code" && ((string)command["name"]!).Split(',').Length == 9, "batched command wrong");
            PartyCommandWriter.AddRelayCodes(user, new[] { G4("8.8.8.8", 41000), G4("8.8.8.8", 41000), G4("1.1.1.1", 41000) });
            command = game.Poll().Single();
            Check((string?)command["action"] == "add_relay_code" && ((string)command["name"]!).Split(',').Length == 2, "relay command wrong");
            PartyCommandWriter.Write(user, PartyAction.NewCode);
            command = game.Poll().Single();
            command.Remove("seq");
            Check(command.ToJsonString() == "{\"action\":\"new_code\",\"name\":\"\"}", "new_code command wrong");
            var secretBefore = PartyCodes.HostSecret(user, false, true);
            var renewed = PartyCodes.RenewSecret(user, false);
            Check(!renewed.SequenceEqual(secretBefore) && PartyCodes.HostSecret(user, false, false).SequenceEqual(renewed), "party secret not renewed");
        }
        finally { Directory.Delete(user, true); }
        Check(!new GuestCodeIntake(4).Offer(new GuestEndpoint(CodeKind.Guest4, IPAddress.Parse("8.8.4.4"), 40000) with { Kind = (CodeKind)99 }, 0), "unknown kind taken");
    }

    // ---------------------------------------------------------------- relay candidates (piece B)

    private static byte[] Tag(int n) => SHA256.HashData(BitConverter.GetBytes(n))[..16];

    private static SeamlessSession.Status HostStatus(params string[] addrs) => new("host", "hosting", "", "", "", "", "",
        new[] { new SeamlessSession.Member("Host", true, true, true, -1, "", "") }
            .Concat(addrs.Select((a, i) => new SeamlessSession.Member("G" + i, true, true, false, 30, "", a))).ToArray());

    private static void Relays()
    {
        var planner = new RelayPlanner();
        var now = 5_000_000L;
        void Note(int tag, GuestEndpoint code, long at, GuestEndpoint? code6 = null) => planner.Note(Tag(tag), code, code6, new byte[65], at);
        Note(1, G4("8.8.4.4", 40001), now);
        Check(planner.AnswerFor(Tag(1), now) == null, "an answer without members");
        Note(2, G4("8.8.4.2", 40002), now + 1);
        Note(3, G6("2606:4700:4700::1111", 40003), now + 2);  // BBG6: no relay candidate
        Note(4, G4("8.8.4.9", 40004), now + 3);               // another guest, not in the game's party
        // the senders' own word counts for nothing: only the game's party makes members (review S1)
        Check(planner.AnswerFor(Tag(1), now + 10) == null && planner.Members(now + 10) == 0, "members without the game's word");
        planner.SetGame(MemberRules.GameKeys(HostStatus("8.8.4.2", "2606:4700:4700:0:aaaa::1")));
        var first = planner.AnswerFor(Tag(1), now + 10);
        Check(first is { Count: 1 } && first[0].Port == 40002, "candidates: members with BBG1 codes only");
        Check(planner.Members(now + 10) == 2 && planner.IsMember(Tag(3), now + 10), "an IPv6 member is matched by its /64");
        Check(planner.AnswerFor(Tag(2), now + 10) == null, "a member got relay candidates");
        Check(planner.AnswerFor(Tag(99), now + 10) == null, "an unknown tag got relay candidates");
        Check(!planner.IsMember(Tag(4), now + 10) && planner.MemberKeys(now + 10).Count == 2, "a sender the game does not have is a member");
        planner.Answered(Tag(1), first!, now + 10);
        Check(planner.AnswerFor(Tag(1), now + 20) == null, "the same candidates sent twice");
        for (var i = 5; i < 10; i++) Note(i, G4("9.9.9." + i, 40000 + i), now + 100 + i);
        planner.SetGame(MemberRules.GameKeys(HostStatus("8.8.4.2", "9.9.9.5", "9.9.9.6", "9.9.9.7", "9.9.9.8", "9.9.9.9")));
        var second = planner.AnswerFor(Tag(1), now + 200);
        Check(second is { Count: 4 } && second.All(c => c.Port is >= 40006 and <= 40009), "not the 4 newest members");
        planner.Answered(Tag(1), second!, now + 200);
        Note(10, G4("9.9.9.10", 40010), now + 300);
        planner.SetGame(MemberRules.GameKeys(HostStatus("8.8.4.2", "9.9.9.5", "9.9.9.6", "9.9.9.7", "9.9.9.8", "9.9.9.9", "9.9.9.10")));
        var third = planner.AnswerFor(Tag(1), now + 300);
        Check(third != null, "third answer refused");
        planner.Answered(Tag(1), third!, now + 300);
        Note(11, G4("9.9.9.11", 40011), now + 400);
        planner.SetGame(MemberRules.GameKeys(HostStatus("8.8.4.2", "9.9.9.6", "9.9.9.7", "9.9.9.8", "9.9.9.9", "9.9.9.10", "9.9.9.11")));
        Check(planner.AnswerFor(Tag(1), now + 400) == null, "a 4th answer within 10 minutes");
        Check(planner.AnswerFor(Tag(1), now + 10 * 60_000 + 11) != null, "the answer cap does not slide");
        // old members drop out
        var later = now + RelayPlanner.MemberLifeMs + 1000;
        Note(21, G4("8.8.4.21", 40021), later);
        Check(planner.AnswerFor(Tag(21), later) == null, "members older than 15 minutes offered");
        Members();
    }

    /// <summary>Review S1: membership is the host's game's word, matched to each sender's code address; earlier senders win
    /// an address; a code holder repeating a member's code (learned from a relay answer) gets nothing; flooding senders
    /// never pushes a member out.</summary>
    private static void Members()
    {
        Check(MemberRules.Key("8.8.4.4") == "4:8.8.4.4" && MemberRules.Key("::ffff:8.8.4.4") == "4:8.8.4.4" &&
              MemberRules.Key("2001:db8:1:2:3::9") == MemberRules.Key("2001:db8:1:2:ffff::1") && MemberRules.Key("2001:db8:1:3::1") != MemberRules.Key("2001:db8:1:2::1") &&
              MemberRules.Key("") == null && MemberRules.Key("not an address") == null && MemberRules.Key(new string('1', 200)) == null, "address keys");
        var guestView = HostStatus("8.8.4.4") with { role = "guest" };
        Check(MemberRules.GameKeys(guestView).Count == 0 && MemberRules.GameKeys(null).Count == 0, "a guest's status names members");
        var lost = HostStatus() with { members = new[] { new SeamlessSession.Member("L", false, false, false, -1, "", "8.8.4.4"), new SeamlessSession.Member("Me", true, true, true, -1, "", "8.8.4.4") } };
        Check(MemberRules.GameKeys(lost).Count == 0, "a lost slot or the host itself counts as a member");
        var planner = new RelayPlanner();
        var now = 1_000_000L;
        planner.Note(Tag(1), G4("8.8.4.4", 40001), null, new byte[65], now);              // the member, while it joins
        planner.SetGame(MemberRules.GameKeys(HostStatus("8.8.4.4")));
        planner.Note(Tag(2), G4("8.8.4.4", 40001), null, new byte[65], now + 5000);       // a code holder repeats its code
        Check(planner.IsMember(Tag(1), now + 6000) && !planner.IsMember(Tag(2), now + 6000), "a later sender took a member's place");
        // two PCs behind one address: two members there, two senders
        planner.SetGame(MemberRules.GameKeys(HostStatus("8.8.4.4", "8.8.4.4")));
        Check(planner.IsMember(Tag(1), now + 6000) && planner.IsMember(Tag(2), now + 6000), "two members behind one NAT");
        planner.SetGame(MemberRules.GameKeys(HostStatus("8.8.4.4")));
        // a flood of senders never pushes the member out, and the member's join key stays
        for (var i = 100; i < 100 + 2 * RelayPlanner.MaxSenders; i++) planner.Note(Tag(i), G4("9.9.9.9", 40000 + i), null, new byte[65], now + 10_000 + i);
        Check(planner.IsMember(Tag(1), now + 20_000) && planner.MemberKeys(now + 20_000).Count == 1, "a flood pushed a member out");
        // the game's party empties: nobody is a member
        planner.SetGame(MemberRules.GameKeys(HostStatus()));
        Check(planner.Members(now + 20_000) == 0, "a member after the game dropped it");
    }

    // ---------------------------------------------------------------- states, posting, outcomes, backoff

    private static void Rules()
    {
        Check(PartyStates.Hosting("host", "hosting") && PartyStates.Hosting("host", "joined") && !PartyStates.Hosting("host", "starting") &&
              !PartyStates.Hosting("host", "error") && !PartyStates.Hosting("guest", "hosting"), "hosting states");
        Check(PartyStates.Joining("guest", "connecting") && PartyStates.Joining("guest", "reconnecting") && !PartyStates.Joining("guest", "joined") &&
              !PartyStates.Joining("host", "connecting"), "joining states");
        Check(PartyStates.InParty("guest", "waiting_for_world") && PartyStates.InParty("guest", "joined") && !PartyStates.InParty("guest", "connecting"), "in-party states");

        Check(GuestPostRules.Due("A", null, false, 0, false, 1), "first post not due");
        Check(!GuestPostRules.Due("A", "A", false, 1000, false, 20_999) && GuestPostRules.Due("A", "A", false, 1000, false, 21_000), "20 s repost");
        Check(GuestPostRules.Due("B", "A", false, 1000, false, 1001), "a changed code is not posted at once");
        Check(GuestPostRules.Due("A", "A", false, 1000, true, 1001), "entering the party is not posted");
        Check(!GuestPostRules.Due("A", "A", true, 1000, true, 200_000) && GuestPostRules.Due("A", "A", true, 1000, true, 301_000), "member repost every 5 minutes");

        Check(JoinWatch.FromNetwork("Connected over UDP through Hunter's relay (203.0.113.9:9307): the host cannot be reached directly. x") == JoinOutcome.MemberRelay, "relay line");
        Check(JoinWatch.FromNetwork("Connected over UDP through the relay server (192.0.2.9:9410, sealed end to end): the host cannot be reached directly or through a member.") == JoinOutcome.Relay, "relay server line");
        Check(JoinWatch.FromNetwork("Connected over UDP via IPv6 [2001:db8::1]:9307 (no NAT in the way). x") == JoinOutcome.Ipv6, "IPv6 line");
        Check(JoinWatch.FromNetwork("Connected over UDP (the host's NAT let us in or punched towards us). x") == JoinOutcome.Direct, "UDP line");
        Check(JoinWatch.FromNetwork("Connected over TCP (the host's port is open). x") == JoinOutcome.Direct, "TCP line");
        foreach (var other in new[] { null, "", "Your NAT is strict", "Connected over carrier pigeon", "connected over TCP (" })
            Check(JoinWatch.FromNetwork(other) == null, "unknown network text classified: " + other);
        var watch = new JoinWatch();
        Check(watch.Observe("guest", "connecting", "", 0) == null && watch.Observe("guest", "joined", "Connected over TCP (x)", 5000) == JoinOutcome.Direct &&
              watch.Observe("guest", "joined", "Connected over TCP (x)", 6000) == null && watch.End(99_000) == null, "one direct outcome");
        watch = new JoinWatch();
        Check(watch.Observe("guest", "connecting", "", 0) == null && watch.Observe("guest", "error", "", 3000) == JoinOutcome.Refused, "refused");
        watch = new JoinWatch();
        watch.Observe("guest", "connecting", "", 0);
        Check(watch.End(29_000) == null && watch.Done, "a short attempt counted as failed");
        watch = new JoinWatch();
        watch.Observe("guest", "connecting", "", 0);
        watch.Observe("guest", "reconnecting", "", 20_000);
        Check(watch.End(31_000) == JoinOutcome.Failed, "failed attempt");
        watch = new JoinWatch();
        watch.Observe("guest", "joined", "something else", 0);
        Check(watch.Observe("guest", "joined", "something else", 10_000) == null && watch.Done && watch.End(60_000) == null, "an unnamed path reported");
        watch = new JoinWatch();
        watch.Observe("guest", "joined", "Connected over TCP (x)", 0);
        Check(watch.Observe("guest", "error", "", 1000) == null, "a lost link after joining reported as refused");
        Check(new[] { JoinOutcome.Direct, JoinOutcome.Ipv6, JoinOutcome.MemberRelay, JoinOutcome.Relay, JoinOutcome.Failed, JoinOutcome.Refused }
            .Select(JoinWatch.Name).SequenceEqual(new[] { "direct", "ipv6", "member_relay", "relay", "failed", "refused" }), "outcome names");

        for (var attempt = 0; attempt < 12; attempt++)
        {
            var expected = Math.Min(60, Math.Pow(2, attempt));
            var low = Backoff.Delay(attempt, 0).TotalSeconds;
            var high = Backoff.Delay(attempt, 0.999999).TotalSeconds;
            Check(Math.Abs(low - expected * 0.5) < 0.01 && Math.Abs(high - expected * 1.5) < 0.01, "backoff range at attempt " + attempt);
        }
        Check(Backoff.Delay(100, 0.5).TotalSeconds == 60, "backoff cap");
        Check(Backoff.AfterClose(1008, 0, 0.5) == TimeSpan.FromMinutes(10), "1008 waits 10 minutes");
        Check(Backoff.AfterClose(4000, 3, 0.5) == null, "4000 reconnects");
        Check(Backoff.AfterClose(4003, 0, 0.5) == TimeSpan.FromSeconds(1) && Backoff.AfterClose(null, 2, 0.5) == TimeSpan.FromSeconds(4), "plain reconnect delays");

        var run = PartyRun.From(new Dictionary<string, string?> { ["BB_PARTY"] = "join", ["BB_PARTY_CODE"] = " BBP3-X ", ["BB_PARTY_PASSWORD"] = "pw", ["BB_PARTY_MAX"] = "6" });
        Check(run is { Mode: "join", Code: "BBP3-X", Password: "pw", MaxPlayers: 6 }, "party run from the environment");
        Check(PartyRun.From(new Dictionary<string, string?> { ["BB_PARTY"] = "off" }) == null && PartyRun.From(new Dictionary<string, string?>()) == null, "a run without a party");
    }

    // ---------------------------------------------------------------- server address

    private static void Server()
    {
        Check(OnlineOptions.ResolveServer(null, null) == (new Uri("https://api.nightwatchlauncher.com"), false), "default server");
        Check(OnlineOptions.ResolveServer(null, "https://api2.nightwatchlauncher.com") == (new Uri("https://api2.nightwatchlauncher.com"), false), "update server not used");
        Check(OnlineOptions.ResolveServer(null, "http://api2.nightwatchlauncher.com").Server.Host == "api.nightwatchlauncher.com", "http update server used");
        Check(OnlineOptions.ResolveServer("http://127.0.0.1:8787", "https://api2.nightwatchlauncher.com") == (new Uri("http://127.0.0.1:8787"), true), "local test server");
        // the developer's switch is the environment only: an https host of the developer's choice, or http on loopback
        Check(OnlineOptions.ResolveServer("https://staging.example.org", null) == (new Uri("https://staging.example.org"), false), "environment server");
        Check(OnlineOptions.ResolveServer("http://localhost:8787", null).Test, "localhost test server");
        Check(OnlineOptions.ResolveServer("http://example.org", null).Server.Host == "api.nightwatchlauncher.com", "remote http server used");
        foreach (var bad in new[] { "https://example.org/x", "https://u:p@example.org", "https://example.org/?a=1", "https://example.org/#x", "ftp://example.org", "example.org", "" })
            Check(OnlineOptions.ParseServer(bad, true) == null, "server accepted: " + bad);
        Check(Updater.OnlineServerFrom("Notes\n<!-- nw-online-server: https://api2.nightwatchlauncher.com -->\nmore", out var refusedLine) == "https://api2.nightwatchlauncher.com" &&
              !refusedLine, "release server line");
        Check(Updater.OnlineServerFrom("<!-- nw-online-server: http://api2.nightwatchlauncher.com -->") == null &&
              Updater.OnlineServerFrom("nw-online-server: https://api2.nightwatchlauncher.com") == null && Updater.OnlineServerFrom(null) == null, "bad release server line used");
        Check(Updater.OnlineServerFrom("Notes without a line", out refusedLine) == null && !refusedLine, "notes without a line count as refused");
        // The address is pinned to the project's domain (review, second pass P6): its own name or a name under it, https,
        // no port. Nothing else from the release notes or from the saved setting is used; the default stays.
        foreach (var good in new[] { "https://nightwatchlauncher.com", "https://api.nightwatchlauncher.com", "https://API2.NightwatchLauncher.com", "https://a.b.nightwatchlauncher.com/" })
        {
            Check(OnlineOptions.ParsePinnedServer(good) is { } pinned && pinned.Host.EndsWith("nightwatchlauncher.com", StringComparison.Ordinal), "refused: " + good);
            Check(!OnlineOptions.SavedServerRefused(good) && OnlineOptions.ResolveServer(null, good).Server.Host == new Uri(good).Host, "saved address not used: " + good);
        }
        foreach (var bad in new[]
                 {
                     "https://api2.example.org", "https://example.org", "https://nightwatchlauncher.com.example.org", "https://evilnightwatchlauncher.com",
                     "https://nightwatchlauncher.co", "https://nightwatchlauncher.com.", "https://api.nightwatchlauncher.com:8443", "https://api.nightwatchlauncher.com:80",
                     "http://api.nightwatchlauncher.com", "http://127.0.0.1:8787", "http://localhost:8787", "https://127.0.0.1", "https://[::1]", "https://localhost",
                     "https://nightwatchlauncher.com@example.org", "https://example.org/nightwatchlauncher.com", "https://example.org?nightwatchlauncher.com",
                     "https://example.org#.nightwatchlauncher.com", "https://nightwatchlauncher.com\\@example.org", "https://nightwatchlauncher.com%2eexample.org",
                     "https://n\u0456ghtwatchlauncher.com", "https://api.n\u0456ghtwatchlauncher.com", "wss://api.nightwatchlauncher.com", "//api.nightwatchlauncher.com",
                     "api.nightwatchlauncher.com", " ",
                 })
        {
            Check(OnlineOptions.ParsePinnedServer(bad) == null, "pinned server accepted: " + bad);
            Check(Updater.OnlineServerFrom("<!-- nw-online-server: " + bad + " -->", out var refused) == null && refused, "release line taken or not refused: " + bad);
            Check(OnlineOptions.ResolveServer(null, bad) == (new Uri(OnlineOptions.DefaultServer), false), "saved address used: " + bad);
            Check(OnlineOptions.SavedServerRefused(bad) == (bad.Trim().Length > 0), "saved address not marked: " + bad);
        }
        Check(!OnlineOptions.SavedServerRefused("") && !OnlineOptions.SavedServerRefused(null), "an empty setting counts as refused");
        // a local test server is reachable through the environment only, never through the notes or the setting
        Check(OnlineOptions.ResolveServer("http://127.0.0.1:8810", "https://example.org") == (new Uri("http://127.0.0.1:8810"), true) &&
              OnlineOptions.ResolveServer(null, "http://127.0.0.1:8810") == (new Uri(OnlineOptions.DefaultServer), false), "the local test path");
        Check(OnlineClient.PathAllowed("/v1/mbox/put") && !OnlineClient.PathAllowed("/v1/mbox/put?x=1") && !OnlineClient.PathAllowed("/v2/x") &&
              !OnlineClient.PathAllowed("/v1/../x"), "path rule");
    }

    // ---------------------------------------------------------------- the master switch

    private static void Switch()
    {
        var file = Path.Combine(Path.GetTempPath(), "nw-online-settings-" + Guid.NewGuid().ToString("N") + ".json");
        try
        {
            var settings = new LauncherSettings(file);
            settings.Load();
            Check(settings.Bool(OnlineService.SettingKey), "online features are not on by default");
            settings.Set(OnlineService.SettingKey, false);
            var made = 0;
            Check(OnlineService.Sync(settings.Bool(OnlineService.SettingKey), () => { made++; throw new InvalidOperationException("made"); }) == null &&
                  made == 0 && OnlineService.Current == null, "switch off still made a client");
        }
        finally { File.Delete(file); }
    }

    // ---------------------------------------------------------------- pins

    private static void Pins()
    {
        var file = Path.Combine(Path.GetTempPath(), "nw-online-pins-" + Guid.NewGuid().ToString("N") + ".json");
        try
        {
            var pins = new HostPins(file);
            var box = RandomNumberGenerator.GetBytes(16);
            Check(pins.Get(box) == null, "pin before any");
            var key = RandomNumberGenerator.GetBytes(16);
            pins.Set(box, key);
            Check(new HostPins(file).Get(box)!.SequenceEqual(key), "pin not kept");
            Check(!File.ReadAllText(file).Contains(B64u.Encode(box)), "the mailbox id is in the pin file");
            for (var i = 0; i < 70; i++) pins.Set(RandomNumberGenerator.GetBytes(16), key);
            Check(JsonNode.Parse(File.ReadAllText(file))!.AsObject().Count == HostPins.MaxEntries, "pin file not capped");
            File.WriteAllText(file, "{not json");
            Check(new HostPins(file).Get(box) == null, "damaged pin file");
        }
        finally { File.Delete(file); }
    }

    // ---------------------------------------------------------------- transport against misbehaving servers

    private static async Task Transport()
    {
        var saved = (OnlineClient.CallTimeout, OnlineSocket.AuthTimeout, OnlineSocket.ConnectTimeout);
        OnlineClient.CallTimeout = TimeSpan.FromSeconds(2);
        OnlineSocket.AuthTimeout = TimeSpan.FromSeconds(1);
        OnlineSocket.ConnectTimeout = TimeSpan.FromSeconds(2);
        try
        {
            await Http();
            await Sockets();
        }
        finally { (OnlineClient.CallTimeout, OnlineSocket.AuthTimeout, OnlineSocket.ConnectTimeout) = saved; }
    }

    private static async Task Http()
    {
        var identity = OnlineIdentity.New();
        async Task<OnlineAnswer> Against(Func<NetworkStream, Task> answer)
        {
            using var server = new FakeServer(async stream => { await FakeServer.ReadRequest(stream); await answer(stream); });
            using var client = new OnlineClient(new Uri($"http://127.0.0.1:{server.Port}"), identity);
            return await client.PostAsync("/v1/mbox/fetch", new JsonObject { ["a"] = 1 }, CancellationToken.None);
        }
        static byte[] Head(string status, long length) =>
            Encoding.ASCII.GetBytes($"HTTP/1.1 {status}\r\nContent-Type: application/json\r\nContent-Length: {length}\r\nConnection: close\r\n\r\n");

        var ok = await Against(async s => { var body = "{\"hello\":null,\"blobs\":[]}"u8.ToArray(); await s.WriteAsync(Head("200 OK", body.Length)); await s.WriteAsync(body); });
        Check(ok.Ok && ok.Body!.Has("blobs"), "plain answer not read");
        var big = await Against(async s => await s.WriteAsync(Head("200 OK", 10_000_000)));
        Check(!big.Ok && big.Error == "too_large", "oversized answer read");
        var drip = await Against(async s =>
        {
            await s.WriteAsync(Head("200 OK", 1000));
            for (var i = 0; i < 100; i++) { await s.WriteAsync(" "u8.ToArray()); await Task.Delay(100); }
        });
        Check(!drip.Ok && drip.Error == "timeout", "slow-drip answer did not time out");
        var garbage = await Against(async s => { var body = "<html>no</html>"u8.ToArray(); await s.WriteAsync(Head("200 OK", body.Length)); await s.WriteAsync(body); });
        Check(!garbage.Ok && garbage.Error == "bad_answer", "garbage answer accepted");
        var cut = await Against(async s => { await s.WriteAsync(Head("200 OK", 500)); await s.WriteAsync("{\"hel"u8.ToArray()); });
        Check(!cut.Ok, "a cut answer read");
        var silent = await Against(async _ => await Task.Delay(5000));
        Check(silent.Error == "timeout", "silent server did not time out");
        var chunked = await Against(async s =>
        {
            await s.WriteAsync(Encoding.ASCII.GetBytes("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nTransfer-Encoding: chunked\r\n\r\n"));
            for (var i = 0; i < 80; i++) await s.WriteAsync(Encoding.ASCII.GetBytes("400\r\n" + new string(' ', 1024) + "\r\n"));
            await s.WriteAsync("0\r\n\r\n"u8.ToArray());
        });
        Check(chunked.Error == "too_large", "a long answer without a length read past the cap");
        // signed call: the retry on "stale" takes the server's clock and signs again
        var calls = 0;
        using (var server = new FakeServer(async stream =>
        {
            var request = await FakeServer.ReadRequest(stream);
            Check(request.Contains("NW-Sig: 1.") && request.Contains("NW-Pub: "), "signed call without its headers");
            var body = Interlocked.Increment(ref calls) == 1
                ? Encoding.UTF8.GetBytes("{\"error\":\"stale\",\"server_ms\":" + (OnlineEnvelope.NowMs() + 600_000) + "}")
                : "{}"u8.ToArray();
            await stream.WriteAsync(Head(calls == 1 ? "401 Unauthorized" : "200 OK", body.Length));
            await stream.WriteAsync(body);
        }))
        {
            using var client = new OnlineClient(new Uri($"http://127.0.0.1:{server.Port}"), identity);
            var answer = await client.SignedAsync("/v1/friends/list", new JsonObject(), CancellationToken.None);
            Check(answer.Ok && calls == 2 && Math.Abs(client.NowMs - OnlineEnvelope.NowMs() - 600_000) < 5000, "stale retry wrong");
        }
    }

    private static async Task Sockets()
    {
        var identity = OnlineIdentity.New();
        // a well-behaved start, then whatever the case does
        Task<(OnlineSocket Socket, FakeServer Server)> Run(Func<NetworkStream, int, Task> after, bool handshake = true)
        {
            var connection = 0;
            var server = new FakeServer(async stream =>
            {
                await FakeServer.WebSocketAccept(stream);
                var n = Interlocked.Increment(ref connection);
                if (handshake)
                {
                    await stream.WriteAsync(FakeServer.Text($"{{\"type\":\"challenge\",\"nonce\":\"{B64u.Encode(RandomNumberGenerator.GetBytes(32))}\"}}"));
                    var auth = await FakeServer.ReadClientText(stream);
                    Check(auth != null && auth.Contains("\"type\":\"auth\"") && auth.Contains("\"sign_pub\""), "auth frame wrong");
                    await stream.WriteAsync(FakeServer.Text("{\"type\":\"ready\",\"server_ms\":1,\"owner\":true}"));
                }
                await after(stream, n);
            });
            var client = new OnlineClient(new Uri($"http://127.0.0.1:{server.Port}"), identity);
            var socket = new OnlineSocket(client, "test", "/v1/ws/mbox", () => new JsonObject { ["sign_pub"] = B64u.Encode(identity.SignPub) },
                ("NW-Mbox", B64u.Encode(new byte[16])));
            return Task.FromResult((socket, server));
        }

        async Task Expect(string what, Func<NetworkStream, int, Task> after, Func<OnlineSocket, bool> done, bool handshake = true, int seconds = 8)
        {
            var (socket, server) = await Run(after, handshake);
            using (server)
            {
                var frames = new List<string>();
                socket.Frame += f => { lock (frames) frames.Add(f.Type); };
                socket.Start();
                var until = DateTime.UtcNow.AddSeconds(seconds);
                while (DateTime.UtcNow < until && !done(socket)) await Task.Delay(50);
                Check(done(socket), what);
                await socket.DisposeAsync();
            }
        }

        // a frame that is not JSON: the socket drops it and connects again
        await Expect("garbage frame did not reconnect", async (s, _) => { await s.WriteAsync(FakeServer.Text("not json at all")); await Task.Delay(3000); },
            socket => socket.Attempts >= 2);
        // a frame over 16 KiB (announced in its header): dropped, reconnect
        await Expect("oversized frame did not reconnect", async (s, _) => { await s.WriteAsync(FakeServer.Header(0x81, 20_000)); await Task.Delay(3000); },
            socket => socket.Attempts >= 2);
        // a binary frame
        await Expect("binary frame did not reconnect", async (s, _) => { await s.WriteAsync(FakeServer.Frame(0x82, new byte[10])); await Task.Delay(3000); },
            socket => socket.Attempts >= 2);
        // half a frame, then the connection goes
        await Expect("mid-frame close did not reconnect", async (s, _) => { var f = FakeServer.Text("{\"type\":\"resync\"}"); await s.WriteAsync(f.AsMemory(0, 6)); },
            socket => socket.Attempts >= 2);
        // the challenge dribbled in slower than the auth deadline
        await Expect("slow-drip challenge did not time out", async (s, n) =>
        {
            var f = FakeServer.Text($"{{\"type\":\"challenge\",\"nonce\":\"{B64u.Encode(new byte[32])}\"}}");
            foreach (var b in f) { await s.WriteAsync(new[] { b }); await Task.Delay(200); }
        }, socket => socket.Attempts >= 2, handshake: false, seconds: 10);
        // a known frame passes; 4000 ends the socket for good
        var stopped = false;
        var (replaced, replacedServer) = await Run(async (s, n) =>
        {
            await s.WriteAsync(FakeServer.Text("{\"type\":\"resync\"}"));
            await s.WriteAsync(FakeServer.Close(4000));
            await Task.Delay(500);
        });
        using (replacedServer)
        {
            var got = new List<string>();
            replaced.Frame += f => { lock (got) got.Add(f.Type); };
            replaced.Stopped += _ => stopped = true;
            replaced.Start();
            var until = DateTime.UtcNow.AddSeconds(5);
            while (DateTime.UtcNow < until && !stopped) await Task.Delay(50);
            await Task.Delay(1600);
            Check(stopped && replaced.LastClose == 4000 && replaced.Attempts == 1 && got.Contains("resync"), "4000 did not stop the socket");
            await replaced.DisposeAsync();
        }
        // 1008: no reconnect within seconds (10 minutes)
        var (banned, bannedServer) = await Run(async (s, _) => { await s.WriteAsync(FakeServer.Close(1008)); await Task.Delay(500); });
        using (bannedServer)
        {
            banned.Start();
            await Task.Delay(3500);
            Check(banned.LastClose == 1008 && banned.Attempts == 1, "1008 reconnected at once");
            await banned.DisposeAsync();
        }
        // nobody listening: connect fails, retries, never throws
        var dead = new OnlineSocket(new OnlineClient(new Uri("http://127.0.0.1:9"), identity), "dead", "/v1/ws/presence");
        dead.Start();
        var deadline = DateTime.UtcNow.AddSeconds(12);  // a refused loopback connect takes ~2 s on Windows
        while (DateTime.UtcNow < deadline && dead.Attempts < 2) await Task.Delay(100);
        Check(dead.Attempts >= 2 && !dead.IsReady, "a refused connect did not retry");
        await dead.DisposeAsync();
    }

    /// <summary>A one-purpose local TCP server: each connection runs the script (HTTP answers, or a WebSocket written by hand,
    /// so the tests can send what a correct server never would).</summary>
    private sealed class FakeServer : IDisposable
    {
        private readonly TcpListener _listener = new(IPAddress.Loopback, 0);
        private readonly CancellationTokenSource _stop = new();
        public int Port { get; }

        public FakeServer(Func<NetworkStream, Task> script)
        {
            _listener.Start();
            Port = ((IPEndPoint)_listener.LocalEndpoint).Port;
            _ = Task.Run(async () =>
            {
                while (!_stop.IsCancellationRequested)
                {
                    TcpClient tcp;
                    try { tcp = await _listener.AcceptTcpClientAsync(_stop.Token); }
                    catch (Exception) { return; }
                    _ = Task.Run(async () =>
                    {
                        using (tcp)
                        {
                            try { await script(tcp.GetStream()); }
                            catch (Exception e) when (e is IOException or ObjectDisposedException or SocketException or InvalidOperationException) { }
                        }
                    });
                }
            });
        }

        public void Dispose()
        {
            _stop.Cancel();
            _listener.Stop();
        }

        public static async Task<string> ReadRequest(NetworkStream stream)
        {
            var data = new List<byte>();
            var one = new byte[1];
            while (!Encoding.ASCII.GetString(data.ToArray()).EndsWith("\r\n\r\n"))
            {
                if (await stream.ReadAsync(one) == 0) break;
                data.Add(one[0]);
            }
            var head = Encoding.ASCII.GetString(data.ToArray());
            var length = head.Split("\r\n").FirstOrDefault(l => l.StartsWith("Content-Length:", StringComparison.OrdinalIgnoreCase)) is { } line
                ? int.Parse(line[15..].Trim()) : 0;
            var body = new byte[length];
            var read = 0;
            while (read < length && await stream.ReadAsync(body.AsMemory(read)) is var n and > 0) read += n;
            return head;
        }

        public static async Task WebSocketAccept(NetworkStream stream)
        {
            var request = await ReadRequest(stream);
            var key = request.Split("\r\n").First(l => l.StartsWith("Sec-WebSocket-Key:", StringComparison.OrdinalIgnoreCase))[18..].Trim();
            var accept = Convert.ToBase64String(SHA1.HashData(Encoding.ASCII.GetBytes(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11")));
            await stream.WriteAsync(Encoding.ASCII.GetBytes(
                $"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {accept}\r\n\r\n"));
        }

        public static byte[] Header(byte first, long length)
        {
            if (length < 126) return new[] { first, (byte)length };
            if (length < 65536) return new[] { first, (byte)126, (byte)(length >> 8), (byte)length };
            var h = new byte[10];
            h[0] = first;
            h[1] = 127;
            for (var i = 0; i < 8; i++) h[2 + i] = (byte)(length >> (56 - 8 * i));
            return h;
        }

        public static byte[] Frame(byte first, byte[] payload) => Header(first, payload.Length).Concat(payload).ToArray();
        public static byte[] Text(string text) => Frame(0x81, Encoding.UTF8.GetBytes(text));
        public static byte[] Close(int code) => Frame(0x88, new[] { (byte)(code >> 8), (byte)code });

        /// <summary>One masked client frame's text (null at the end of the stream).</summary>
        public static async Task<string?> ReadClientText(NetworkStream stream)
        {
            async Task<byte[]?> Exactly(int n)
            {
                var b = new byte[n];
                var got = 0;
                while (got < n)
                {
                    var r = await stream.ReadAsync(b.AsMemory(got));
                    if (r == 0) return null;
                    got += r;
                }
                return b;
            }
            for (;;)
            {
                var head = await Exactly(2);
                if (head == null) return null;
                long length = head[1] & 0x7f;
                if (length == 126) length = (await Exactly(2)) is { } l2 ? l2[0] << 8 | l2[1] : 0;
                else if (length == 127) length = (await Exactly(8)) is { } l8 ? l8.Aggregate(0L, (a, x) => a << 8 | x) : 0;
                var mask = (head[1] & 0x80) != 0 ? await Exactly(4) : new byte[4];
                var payload = await Exactly((int)length) ?? Array.Empty<byte>();
                for (var i = 0; i < payload.Length; i++) payload[i] ^= mask![i % 4];
                if ((head[0] & 0x0f) == 1) return Encoding.UTF8.GetString(payload);
                // control frames (the client's keep-alive pongs) are skipped
            }
        }
    }
}
