using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Core.Online.Move;

/// <summary>"Come along" (friends.md D) and a failed join's messages (F2 rows 7 / 8): the host-signed party messages (kind 4),
/// the come-along flows as pure tables and the guest's start variables. No network, no game.</summary>
internal static class MoveTests
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException("Move: " + message);
    }

    private static byte[] R16() => RandomNumberGenerator.GetBytes(16);

    private static string InternetCode(byte last = 8) =>
        PartyCodes.Encode(false, false, new byte[] { 8, 8, 8, last }, 9307, PartyCodes.FitSecret(null, false));

    private static T One<T>(List<MoveEffect> effects) where T : MoveEffect
    {
        var found = effects.OfType<T>().ToList();
        Check(found.Count == 1, $"expected one {typeof(T).Name}, got {found.Count} in [{string.Join(", ", effects.Select(e => e.GetType().Name))}]");
        return found[0];
    }

    private static bool Has<T>(List<MoveEffect> effects, Func<T, bool>? match = null) where T : MoveEffect =>
        effects.OfType<T>().Any(e => match?.Invoke(e) ?? true);

    internal static void Run()
    {
        Messages();
        ComeAlong();
        ComeAlongFromColumn();
        Failures();
        Env();
        Texts();
        Console.WriteLine("PASS: come along and a failed join (kind 4 messages, come-along flows, F2 rows 7 / 8, start variables, come along from the column)");
    }

    // ---------------------------------------------------------------- come along from the column, the restart cover

    private static void ComeAlongFromColumn()
    {
        // The column's Join while hosting: the reachable guests come along, unless YES in game already brought them
        Check(ComeAlongPlan.BringOnJoin("host", 2, false, true), "hosting with guests: bring them");
        Check(!ComeAlongPlan.BringOnJoin("host", 0, false, true), "hosting alone: join directly");
        Check(!ComeAlongPlan.BringOnJoin("host", 2, true, true), "YES in game: brought already");
        Check(!ComeAlongPlan.BringOnJoin("host", 2, false, false), "no online service: nobody to ask");
        Check(ComeAlongPlan.ContinueAfterJoin("host", true) is { } go && go["BB_PARTY_AUTOCONTINUE"] == "1" &&
              ComeAlongPlan.ContinueAfterJoin("guest", true) != null, "a join from the world continues the character");
        Check(ComeAlongPlan.ContinueAfterJoin("host", false) == null && ComeAlongPlan.ContinueAfterJoin(null, true) == null &&
              ComeAlongPlan.ContinueAfterJoin("", true) == null, "a join from the title or without a party game stops at the title");
        SeamlessSession.Status Row(string role, bool inWorld, string area) => new(role, "", "", "", "", "", "",
            new[] { new SeamlessSession.Member("host", true, true, false, 0, "m24_01_00_00"), new SeamlessSession.Member("me", true, inWorld, true, 0, area) });
        Check(ComeAlongPlan.ContinueAfterJoin(Row("guest", false, "m21_00_00_00")) != null, "a guest waiting in its own world for the summons is loaded");
        Check(ComeAlongPlan.ContinueAfterJoin(Row("guest", true, "")) != null && ComeAlongPlan.ContinueAfterJoin(Row("host", true, "m24_01_00_00")) != null,
            "in the host's world, or hosting in the world: loaded");
        Check(ComeAlongPlan.ContinueAfterJoin(Row("guest", false, "")) == null && ComeAlongPlan.ContinueAfterJoin((SeamlessSession.Status?)null) == null,
            "at the title (no area) or without a status: the title");
        // the cover over that restart (RestartCoverRule): it stays until the character is in the world, and every doubt ends it
        Check(RestartCoverRule.Decide(1, -1, true, "", true, false) == RestartCoverRule.Verdict.Keep &&
              RestartCoverRule.Decide(20, -1, false, "", false, false) == RestartCoverRule.Verdict.Keep, "cover: kept while the old game closes and the new one starts");
        Check(RestartCoverRule.Decide(30, 20, true, "connecting", false, false) == RestartCoverRule.Verdict.Keep &&
              RestartCoverRule.Decide(50, 40, true, "joined", false, false) == RestartCoverRule.Verdict.Keep, "cover: kept through boot, link and load");
        Check(RestartCoverRule.Decide(50, 40, true, "joined", true, false) == RestartCoverRule.Verdict.Done, "cover: done when the character is in the world");
        Check(RestartCoverRule.Decide(5, -1, true, "", false, true) == RestartCoverRule.Verdict.GiveUp &&
              RestartCoverRule.Decide(50, 40, true, "joined", true, true) == RestartCoverRule.Verdict.GiveUp, "cover: a launcher window in front ends it");
        Check(RestartCoverRule.Decide(RestartCoverRule.StartWaitS + 1, -1, false, "", false, false) == RestartCoverRule.Verdict.GiveUp, "cover: the new game never started");
        Check(RestartCoverRule.Decide(40, 30, false, "", false, false) == RestartCoverRule.Verdict.GiveUp, "cover: the new game ended");
        Check(RestartCoverRule.Decide(40, 30, true, "error", false, false) == RestartCoverRule.Verdict.GiveUp, "cover: the join failed");
        Check(RestartCoverRule.Decide(200, RestartCoverRule.JoinWaitS + 1, true, "connecting", false, false) == RestartCoverRule.Verdict.GiveUp, "cover: the time limit");
        Check(RestartCoverRule.Decide(10, 5, true, "", false, false, untilWorld: false, windowUpS: -1) == RestartCoverRule.Verdict.Keep &&
              RestartCoverRule.Decide(10, 5, true, "", false, false, untilWorld: false, windowUpS: 1) == RestartCoverRule.Verdict.Keep &&
              RestartCoverRule.Decide(10, 5, true, "", false, false, untilWorld: false, windowUpS: RestartCoverRule.WindowSettleS) == RestartCoverRule.Verdict.Done,
            "cover: a restart to the title ends when the new window stands");
        Check(RestartCoverRule.Decide(10, 5, true, "", true, false, untilWorld: false, windowUpS: -1) == RestartCoverRule.Verdict.Keep,
            "cover: to the title, a stale 'in the world' does not end it before the window");
        Check(RestartCoverRule.RelaunchContinues("@echo off\r\nset \"BB_PARTY=host\"\r\nset \"BB_PARTY_AUTOCONTINUE=1\"\r\n") &&
              !RestartCoverRule.RelaunchContinues("set \"BB_PARTY=host\"\nset \"BB_PARTY_AUTOCONTINUE=0\"\n") &&
              !RestartCoverRule.RelaunchContinues("set \"BB_PARTY=\"\nset \"BB_PARTY_AUTOCONTINUE=1\"\n") && !RestartCoverRule.RelaunchContinues(""),
            "cover: the game's own restart waits for the world only when it continues a party character");
        Check(!ComeAlongPlan.BringOnJoin("guest", 2, false, true) && !ComeAlongPlan.BringOnJoin(null, 2, false, true), "only a host brings guests");
    }

    private static void Messages()
    {
        var box = MailboxKeys.From(GuestCodes.DecodeParty(InternetCode())!, "");
        var host = OnlineIdentity.New();
        var other = OnlineIdentity.New();
        var (joinPriv, joinPub) = P256.Current.NewKeyPair();
        var now = OnlineEnvelope.NowMs();
        var guard = new ReplayGuard();
        PartyMessage? Open(byte[] blob, out PartyRefusal why, byte[]? signPub = null) =>
            PartyMessages.OpenParty(box, joinPriv, signPub ?? host.SignPub, blob, guard, now, out why);

        // every type round-trips, signed by the host
        var reference = R16();
        var party = new FriendStatus { T = now, State = FriendState.Hosting, Name = "Target", Players = 2, Max = 4, Code = InternetCode(9), Password = "pw" };
        foreach (var m in new[]
                 {
                     new PartyMessage(PartyMessageType.ComeAlong, reference, "Host\u202e", Target: "Target", Party: party),
                     new PartyMessage(PartyMessageType.NoRoom, reference, "Host", Target: "Target"),
                 })
        {
            var got = Open(PartyMessages.PartyBlob(box, host, joinPub, m, now), out var why);
            Check(got != null && got.Type == m.Type && got.Ref.SequenceEqual(reference), "round trip " + m.Type + " " + why);
            if (m.Type == PartyMessageType.ComeAlong)
                Check(got!.Host == "Host" && got.Party is { State: FriendState.Hosting, Password: "pw" } && got.Target == "Target",
                    "come along carries the party; names are cleaned (bidi override dropped)");
        }

        // dropped, never shown: forged, wrong kind, unsigned, wrong key, tampered, a party without a public code, replayed
        Check(Open(RandomNumberGenerator.GetBytes(300), out var w1) == null && w1 == PartyRefusal.Outer, "a forged blob");
        var relay = MailboxCrypto.RelayBlob(box, joinPub, new[] { GuestCodes.DecodeGuest4(GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.4"), 40000))! }, now);
        Check(Open(relay, out var w2) == null && w2 == PartyRefusal.NotSealedToUs, "a kind-3 blob is not a party message");
        var move = new PartyMessage(PartyMessageType.NoRoom, R16(), "Host", Target: "T");
        Check(Open(PartyMessages.PartyBlob(box, d => host.Sign(d), joinPub, move, now, signIt: false), out var w3) == null && w3 == PartyRefusal.Json, "an unsigned message");
        Check(Open(PartyMessages.PartyBlob(box, other, joinPub, move, now), out var w4) == null && w4 == PartyRefusal.Signature, "a message signed by another key");
        Check(Open(PartyMessages.PartyBlob(box, host, joinPub, move, now), out _, other.SignPub) == null, "a message checked against another pinned key");
        // the signature over one message pasted onto another
        var id = R16();
        var signedMsg = PartyMessages.MessageJson(new PartyMessage(PartyMessageType.NoRoom, reference, "Host", Target: "A"));
        var forgedMsg = PartyMessages.MessageJson(new PartyMessage(PartyMessageType.ComeAlong, reference, "Host", Target: "Target", Party: party));
        var tag = OnlineCrypto.Tag(joinPub);
        var sig = host.Sign(PartyMessages.SignedBytes(box.Id, tag, now, id, signedMsg));
        var swapped = Encoding.UTF8.GetBytes(new JsonObject { ["t"] = now, ["id"] = B64u.Encode(id), ["msg"] = B64u.Encode(forgedMsg), ["sig"] = B64u.Encode(sig) }.ToJsonString());
        Check(Open(MailboxCrypto.Outer(box, OnlineCrypto.Seal(joinPub, AeadKind.PartyMessage, box.Id, tag, swapped)), out var w5) == null && w5 == PartyRefusal.Signature,
            "a signature moved onto another message");
        // signed for another member's tag (a member replaying its own message to someone else)
        var (_, otherPub) = P256.Current.NewKeyPair();
        var otherTag = OnlineCrypto.Tag(otherPub);
        var sig2 = host.Sign(PartyMessages.SignedBytes(box.Id, otherTag, now, id, signedMsg));
        var retagged = Encoding.UTF8.GetBytes(new JsonObject { ["t"] = now, ["id"] = B64u.Encode(R16()), ["msg"] = B64u.Encode(signedMsg), ["sig"] = B64u.Encode(sig2) }.ToJsonString());
        Check(Open(MailboxCrypto.Outer(box, OnlineCrypto.Seal(joinPub, AeadKind.PartyMessage, box.Id, tag, retagged)), out var w6) == null && w6 == PartyRefusal.Signature,
            "a message signed for another tag");
        foreach (var bad in new[] { PartyCodes.Encode(true, false, new byte[] { 10, 8, 1, 5 }, 9307, PartyCodes.FitSecret(null, false)), "192.168.1.5:9307",
                     "10.20.1.5:9307", PartyCodes.Encode(false, false, new byte[] { 10, 20, 1, 5 }, 9307, PartyCodes.FitSecret(null, false)) })
            Check(Open(PartyMessages.PartyBlob(box, host, joinPub, new PartyMessage(PartyMessageType.ComeAlong, R16(), "Host", Target: "T", Party: party with { Code = bad }), now),
                    out var w7) == null && w7 == PartyRefusal.Content, "a come-along party with a LAN or private code");
        var closed = party with { Code = "" };
        Check(Open(PartyMessages.PartyBlob(box, host, joinPub, new PartyMessage(PartyMessageType.ComeAlong, R16(), "Host", Target: "T", Party: closed), now), out var w8) == null &&
              w8 == PartyRefusal.Content, "a come-along without a code");
        var once = PartyMessages.PartyBlob(box, host, joinPub, move with { Ref = R16() }, now);
        Check(Open(once, out _) != null && Open(once, out var w9) == null && w9 == PartyRefusal.Replay, "a replayed message");
        Check(PartyMessages.OpenParty(box, joinPriv, host.SignPub, PartyMessages.PartyBlob(box, host, joinPub, move with { Ref = R16() }, now - 400_000), guard, now, out var w10) == null &&
              w10 == PartyRefusal.Replay, "a message older than 300 s");
        Check(PartyMessages.ReadMessage(Encoding.UTF8.GetBytes("{\"type\":\"no_room\",\"ref\":\"" + B64u.Encode(R16()) + "\",\"host\":\"H\",\"target\":\"T\",\"x\":1}")) == null, "an extra key");
        foreach (var gone in new[] { "warp", "move", "stay" })
            Check(PartyMessages.ReadMessage(Encoding.UTF8.GetBytes("{\"type\":\"" + gone + "\",\"ref\":\"" + B64u.Encode(R16()) + "\"}")) == null, "an unknown type: " + gone);
        var big = new PartyMessage(PartyMessageType.NoRoom, R16(), new string('x', 3000), Target: "T");
        Check(PartyMessages.PartyBlob(box, host, joinPub, big, now).Length < 2048, "a long name is cut and the blob fits the mailbox");
    }

    private static void ComeAlong()
    {
        var party = new FriendStatus { State = FriendState.Hosting, Name = "Newhost", Players = 2, Max = 4, Code = InternetCode() };
        var m = new PartyMessage(PartyMessageType.ComeAlong, R16(), "Oldhost", Target: "Newhost", Party: party);
        var flow = ComeAlongFlow.Start(m, "0123456789abcdef", out var fx);
        Check(One<AskInGame>(fx) is { Kind: "come_along", Who: "Oldhost", Target: "Newhost" }, "come along -> the question");
        Check(flow.GameClosed(0).Count == 0, "nothing before the answer");
        Check(flow.Answer("yes", 1).Single() is CloseGame && flow.Phase == ComePhase.Closing, "yes -> clean close");
        Check(flow.GameClosed(2).Single() is JoinParty { HostName: "Newhost" } join && join.Party == party && flow.Phase == ComePhase.Done, "then the join of the new party");
        var no = ComeAlongFlow.Start(m, "0123456789abcdea", out _);
        Check(no.Answer("no", 1).Count == 0 && no.Phase == ComePhase.Done && no.GameClosed(2).Count == 0, "no -> stays");

        // the host's side: as many as the new party has seats
        var members = Enumerable.Range(0, 3).Select(_ => { var (_, pub) = P256.Current.NewKeyPair(); return (OnlineCrypto.Tag(pub), pub); }).ToList();
        Check(ComeAlongPlan.FreeSeats(party) == 1 && ComeAlongPlan.FreeSeats(party with { Max = 0 }) == int.MaxValue && ComeAlongPlan.FreeSeats(party with { Players = 4 }) == 0,
            "free seats: max - players - the joining host");
        var plan = ComeAlongPlan.Effects(members, "Oldhost", "Newhost", party, R16);
        Check(plan.OfType<SendParty>().Count(s => s.Message.Type == PartyMessageType.ComeAlong) == 1 &&
              plan.OfType<SendParty>().Count(s => s.Message.Type == PartyMessageType.NoRoom) == 2, "one seat: one comes along, two are told there is no room");
        Check(One<Notice>(plan) is { Kind: MoveNotice.BroughtGuests, Count: 1, Detail: "2" }, "the host is told");
        var all = ComeAlongPlan.Effects(members, "Oldhost", "Newhost", party with { Max = 8 }, R16);
        Check(all.OfType<SendParty>().All(s => s.Message.Type == PartyMessageType.ComeAlong) && all.OfType<SendParty>().Count() == 3, "room for all");
    }

    // ---------------------------------------------------------------- F2 rows 7 / 8

    private static void Failures()
    {
        const long now = 10_000_000;
        Check(JoinFailure.HelloLive(now - 60_000, now) && !JoinFailure.HelloLive(now - 301_000, now) && !JoinFailure.HelloLive(null, now) &&
              !JoinFailure.HelloLive(now + 200_000, now), "row 7: a live hello");
        Check(!JoinFailure.NotHosting(now - 30_000, false, now) && JoinFailure.NotHosting(now - 35_000, false, now) && !JoinFailure.NotHosting(now - 99_000, true, now) &&
              !JoinFailure.NotHosting(null, false, now), "row 7: no hello after 35 s of connecting");
        Check(JoinFailure.Refusal("guest", "error", "Wrong party password.", false) == "Wrong party password.", "row 8: the reason");
        Check(JoinFailure.Refusal("guest", "error", "a\u0007b\nc", false) == "abc", "row 8: display text only");
        Check(JoinFailure.Refusal("guest", "error", "x", true) == null, "an error after being in is not a refusal");
        Check(JoinFailure.Refusal("guest", "connecting", "x", false) == null && JoinFailure.Refusal("host", "error", "x", false) == null, "only a guest's error");
        Check(JoinFailure.Refusal("guest", "error", null, false) == "", "a refusal without a reason");
        // T1: the title says "isn't hosting" unless the host is live; the command the game reads
        Check(JoinFailure.HostLive(now - 60_000, false, now) && !JoinFailure.HostLive(null, false, now) && !JoinFailure.HostLive(now - 301_000, false, now) &&
              !JoinFailure.HostLive(now - 1_000, true, now), "T1: live = a live hello from the host this join expects");
        var cmd = System.Text.Encoding.UTF8.GetString(PartyCommandWriter.SerializeOnlineHost("0123456789abcdef", true));
        Check(cmd == "{\"action\":\"online_host\",\"id\":\"0123456789abcdef\",\"live\":true}", "T1: the online_host command");
        var threw = false;
        try { PartyCommandWriter.SerializeOnlineHost("XYZ", false); } catch (ArgumentException) { threw = true; }
        Check(threw, "T1: a bad join id is refused");
    }

    private static void Env()
    {
        var internet = InternetCode();
        var env = MoveEnv.Join(true, internet, "Host\u200b", allowLoopback: false, "0123456789abcdef");
        Check(env.Count == 3 && env["BB_ONLINE_HELP"] == "1" && env["BB_ONLINE_JOIN_ID"] == "0123456789abcdef" && env["BB_ONLINE_HOST_NAME"] == "Host",
            "an Internet join: the online help");
        var quiet = MoveEnv.Join(true, internet, "", false, "0123456789abcdef");
        Check(quiet.Count == 2 && !quiet.ContainsKey("BB_ONLINE_HOST_NAME"), "no name");
        Check(MoveEnv.Join(false, internet, "H", false, "0123456789abcdef").Count == 0, "online features off: nothing");
        Check(MoveEnv.Join(true, PartyCodes.Encode(false, false, new byte[] { 10, 8, 1, 5 }, 9307, PartyCodes.FitSecret(null, false)), "H", false, "0123456789abcdef").Count == 0,
            "a private address: nothing");
        Check(MoveEnv.Join(true, PartyCodes.Encode(true, false, new byte[] { 192, 168, 1, 5 }, 9307, PartyCodes.FitSecret(null, false)), "H", false, "0123456789abcdef").Count == 0,
            "a LAN join: nothing");
        Check(MoveEnv.Join(true, "203.0.113.5:9307", "H", false, "0123456789abcdef").Count == 0, "an address without a mailbox: nothing");
        Check(MoveEnv.Join(true, internet, "H", false, "XYZ").Count == 0, "a bad id: nothing");
        Check(MoveEnv.HostRestart()["BB_PARTY_AUTOCONTINUE"] == "1", "a restart as host loads the same save");
        var run = PartyRun.From(new Dictionary<string, string?>
        {
            ["BB_PARTY"] = "join", ["BB_PARTY_CODE"] = internet, ["BB_ONLINE_HELP"] = "1", ["BB_ONLINE_JOIN_ID"] = "0123456789abcdef", ["BB_ONLINE_HOST_NAME"] = "Host",
        })!;
        Check(run.JoinId == "0123456789abcdef" && run.HostName == "Host", "the run knows the title's answer id");
        var quietRun = PartyRun.From(new Dictionary<string, string?> { ["BB_PARTY"] = "join", ["BB_PARTY_CODE"] = internet, ["BB_ONLINE_HELP"] = "0", ["BB_ONLINE_JOIN_ID"] = "0123456789abcdef" })!;
        Check(quietRun.JoinId == "", "without the online help the run has no answer id");
        Check(PartyCommandWriter.AskKinds.SequenceEqual(new[] { "invite", "invite_host", "come_along" }), "the ask kinds the launcher sends");
        Check(AskIds.New() is { Length: 16 } id && PartyCommandWriter.ValidAskId(id), "ask ids are what the game takes");
    }

    private static void Texts()
    {
        Check(MoveTexts.Text(new Notice(MoveNotice.HostNotHosting, "Host")).StartsWith("Host isn't hosting right now") &&
              MoveTexts.Text(new Notice(MoveNotice.HostNotHosting)).StartsWith("The host isn't hosting"), "row 7");
        Check(MoveTexts.Text(new Notice(MoveNotice.Refused, "", "Wrong party password.")).EndsWith("Wrong party password.") &&
              !MoveTexts.Text(new Notice(MoveNotice.Refused)).Contains("VPN"), "row 8: the reason");
        foreach (var kind in Enum.GetValues<MoveNotice>())
            Check(MoveTexts.Text(new Notice(kind, "N", "D", 1)).Length > 0 && MoveTexts.Title(kind).Length > 0, "a text for " + kind);
    }
}
