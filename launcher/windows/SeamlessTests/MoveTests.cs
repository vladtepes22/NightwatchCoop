using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Core.Online.Move;

/// <summary>Piece F (friends.md F, F2 rows 7 / 8 / 13) and "come along" (D): the party messages (kind 4 host-signed, kind 10
/// to the host) and the guest, member, host and come-along flows as pure tables, the guest's start variables and the
/// network mark rule. No network, no game, no VPN.</summary>
internal static class MoveTests
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException("Move: " + message);
    }

    private static byte[] R16() => RandomNumberGenerator.GetBytes(16);

    private static string InternetCode(byte last = 8) =>
        PartyCodes.Encode(false, false, new byte[] { 8, 8, 8, last }, 9307, PartyCodes.FitSecret(null, false));

    private static string TunnelCode(byte third = 1, byte last = 5) =>
        PartyCodes.Encode(false, false, new byte[] { 10, 8, third, last }, 9307, PartyCodes.FitSecret(null, false));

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
        ToHost();
        GuestFlow();
        MemberFlow();
        HostFlow();
        HostFailures();
        ComeAlong();
        Failures();
        Env();
        NetworkMark();
        Texts();
        Signals();
        Console.WriteLine("PASS: party moves (kind 4 / 10 messages, guest / member / host / come-along flows, F2 rows 7 / 8 / 9 / 10 / 11 / 13, start variables, come along from the column)");
    }

    // ---------------------------------------------------------------- F2 rows 9 / 10 / 11, come along from the column

    private static void Signals()
    {
        GameRequest Answer(string kind, string answer) => new("0123456789abcdef", "answer", kind, answer, "");
        var lost = new GameRequest("0123456789abcdef", "signal", "peer_lost", "", "");
        Check(GameSignals.Action(Answer("no_traffic", "yes"), true, false, false) == SignalAction.GuestMove, "row 9 yes: the guest's move");
        Check(GameSignals.Action(Answer("drops", "yes"), true, false, false) == SignalAction.GuestMove, "row 11 yes: the guest's move");
        foreach (var a in new[] { "no", "closed" })
            Check(GameSignals.Action(Answer("no_traffic", a), true, false, false) == SignalAction.None &&
                  GameSignals.Action(Answer("drops", a), true, false, false) == SignalAction.None, "rows 9 / 11 " + a + ": nothing");
        Check(GameSignals.Action(lost, true, false, false) == SignalAction.ReportToHost, "row 10: the host is asked");
        Check(GameSignals.Action(lost, true, false, true) == SignalAction.None, "row 10: once per run");
        Check(GameSignals.Action(Answer("drops", "yes"), false, false, false) == SignalAction.None &&
              GameSignals.Action(lost, false, false, false) == SignalAction.None, "not hosting's or a solo game's signals");
        Check(GameSignals.Action(Answer("no_traffic", "yes"), true, true, false) == SignalAction.None &&
              GameSignals.Action(lost, true, true, false) == SignalAction.None, "a move under way takes no second one");
        Check(GameSignals.Action(Answer("unreachable", "yes"), true, false, false) == SignalAction.None &&
              GameSignals.Action(Answer("invite", "yes"), true, false, false) == SignalAction.None, "other kinds keep their own paths");
        Check(PartyCommandWriter.AskKinds.Contains("no_traffic") && PartyCommandWriter.AskKinds.Contains("drops"), "the game's own kinds are known kinds");

        // The column's Join while hosting: the reachable guests come along, unless YES in game already brought them
        Check(ComeAlongPlan.BringOnJoin("host", 2, false, true), "hosting with guests: bring them");
        Check(!ComeAlongPlan.BringOnJoin("host", 0, false, true), "hosting alone: join directly");
        Check(!ComeAlongPlan.BringOnJoin("host", 2, true, true), "YES in game: brought already");
        Check(!ComeAlongPlan.BringOnJoin("host", 2, false, false), "no online service: nobody to ask");
        Check(!ComeAlongPlan.BringOnJoin("guest", 2, false, true) && !ComeAlongPlan.BringOnJoin(null, 2, false, true), "only a host brings guests");
    }

    // ---------------------------------------------------------------- messages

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
        var tunnel = TunnelCode();
        var party = new FriendStatus { T = now, State = FriendState.Hosting, Name = "Target", Players = 2, Max = 4, Route = PartyRoute.Direct, Code = InternetCode(9), Password = "pw" };
        foreach (var m in new[]
                 {
                     new PartyMessage(PartyMessageType.Move, reference, "Host\u202e"),
                     new PartyMessage(PartyMessageType.Code, reference, Code: tunnel),
                     new PartyMessage(PartyMessageType.Stay, reference),
                     new PartyMessage(PartyMessageType.ComeAlong, reference, "Host", Target: "Target", Party: party),
                     new PartyMessage(PartyMessageType.NoRoom, reference, "Host", Target: "Target"),
                 })
        {
            var got = Open(PartyMessages.PartyBlob(box, host, joinPub, m, now), out var why);
            Check(got != null && got.Type == m.Type && got.Ref.SequenceEqual(reference), "round trip " + m.Type + " " + why);
            if (m.Type == PartyMessageType.Move) Check(got!.Host == "Host", "names are cleaned (bidi override dropped)");
            if (m.Type == PartyMessageType.Code) Check(got!.Code == GuestCodes.DecodeParty(tunnel)!.Code, "the code is the canonical tunnel code");
            if (m.Type == PartyMessageType.ComeAlong) Check(got!.Party is { State: FriendState.Hosting, Password: "pw" } && got.Target == "Target", "come along carries the party");
        }
        var hostPort = PartyMessages.PartyBlob(box, host, joinPub, new PartyMessage(PartyMessageType.Code, R16(), Code: "10.8.2.7:9307"), now);
        Check(Open(hostPort, out _)?.Code == "10.8.2.7:9307", "a tunnel host:port code is accepted");

        // dropped, never shown: forged, wrong kind, unsigned, wrong key, tampered, outside the /22, LAN form, replayed
        Check(Open(RandomNumberGenerator.GetBytes(300), out var w1) == null && w1 == PartyRefusal.Outer, "a forged blob");
        var relay = MailboxCrypto.RelayBlob(box, joinPub, new[] { GuestCodes.DecodeGuest4(GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.4"), 40000))! }, now);
        Check(Open(relay, out var w2) == null && w2 == PartyRefusal.NotSealedToUs, "a kind-3 blob is not a party message");
        var move = new PartyMessage(PartyMessageType.Move, R16(), "Host");
        Check(Open(PartyMessages.PartyBlob(box, d => host.Sign(d), joinPub, move, now, signIt: false), out var w3) == null && w3 == PartyRefusal.Json, "an unsigned message");
        Check(Open(PartyMessages.PartyBlob(box, other, joinPub, move, now), out var w4) == null && w4 == PartyRefusal.Signature, "a message signed by another key");
        Check(Open(PartyMessages.PartyBlob(box, host, joinPub, move, now), out _, other.SignPub) == null, "a message checked against another pinned key");
        // the signature over one message pasted onto another
        var id = R16();
        var signedMsg = PartyMessages.MessageJson(new PartyMessage(PartyMessageType.Stay, reference));
        var forgedMsg = PartyMessages.MessageJson(new PartyMessage(PartyMessageType.Code, reference, Code: tunnel));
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
        foreach (var bad in new[] { InternetCode(), PartyCodes.Encode(true, false, new byte[] { 10, 8, 1, 5 }, 9307, PartyCodes.FitSecret(null, false)), "192.168.1.5:9307", "10.8.4.1:9307", "10.8.1.5:80" })
            Check(Open(PartyMessages.PartyBlob(box, host, joinPub, new PartyMessage(PartyMessageType.Code, R16(), Code: bad), now), out var w7) == null && w7 == PartyRefusal.Content,
                "a code outside the tunnel /22 (or a LAN code, or a low port)");
        var closed = party with { Code = "" };
        Check(Open(PartyMessages.PartyBlob(box, host, joinPub, new PartyMessage(PartyMessageType.ComeAlong, R16(), "Host", Target: "T", Party: closed), now), out var w8) == null &&
              w8 == PartyRefusal.Content, "a come-along without a code");
        var once = PartyMessages.PartyBlob(box, host, joinPub, move with { Ref = R16() }, now);
        Check(Open(once, out _) != null && Open(once, out var w9) == null && w9 == PartyRefusal.Replay, "a replayed message");
        Check(PartyMessages.OpenParty(box, joinPriv, host.SignPub, PartyMessages.PartyBlob(box, host, joinPub, move with { Ref = R16() }, now - 400_000), guard, now, out var w10) == null &&
              w10 == PartyRefusal.Replay, "a message older than 300 s");
        Check(PartyMessages.ReadMessage(Encoding.UTF8.GetBytes("{\"type\":\"stay\",\"ref\":\"" + B64u.Encode(R16()) + "\",\"x\":1}")) == null, "an extra key");
        Check(PartyMessages.ReadMessage(Encoding.UTF8.GetBytes("{\"type\":\"warp\",\"ref\":\"" + B64u.Encode(R16()) + "\"}")) == null, "an unknown type");
        var big = new PartyMessage(PartyMessageType.Move, R16(), new string('x', 3000));
        Check(PartyMessages.PartyBlob(box, host, joinPub, big, now).Length < 2048, "a long name is cut and the blob fits the mailbox");
    }

    private static void ToHost()
    {
        var box = MailboxKeys.From(GuestCodes.DecodeParty(InternetCode())!, "");
        var (sessPriv, sessPub) = P256.Current.NewKeyPair();
        var (_, joinPub) = P256.Current.NewKeyPair();
        var now = OnlineEnvelope.NowMs();
        var guard = new ReplayGuard();
        var reference = R16();
        foreach (var type in new[] { ToHostType.Join, ToHostType.Follow, ToHostType.Stay })
        {
            var m = PartyMessages.OpenToHost(box, sessPriv, PartyMessages.ToHostBlob(box, sessPub, type, reference, "Guest\n", joinPub, now), guard, now);
            Check(m != null && m.Type == type && m.Ref.SequenceEqual(reference) && m.Name == "Guest" && m.Tag.SequenceEqual(OnlineCrypto.Tag(joinPub)), "kind 10 round trip " + type);
        }
        var (_, otherSess) = P256.Current.NewKeyPair();
        Check(PartyMessages.OpenToHost(box, sessPriv, PartyMessages.ToHostBlob(box, otherSess, ToHostType.Join, R16(), "G", joinPub, now), guard, now) == null,
            "a request sealed to another hosting session");
        var code = MailboxCrypto.GuestCodeBlob(box, sessPub, GuestCodes.DecodeGuest4(GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.4"), 40000))!, null, joinPub, false, now);
        Check(PartyMessages.OpenToHost(box, sessPriv, code, guard, now) == null, "a guest code (kind 2) is not a request");
        var extra = MailboxCrypto.Outer(box, OnlineCrypto.Seal(sessPub, AeadKind.JoinRequest, box.Id, new byte[16], OnlineEnvelope.Wrap(new JsonObject
        {
            ["type"] = "join", ["ref"] = B64u.Encode(R16()), ["name"] = "G", ["j"] = B64u.Encode(joinPub), ["code"] = "x",
        }, now)));
        Check(PartyMessages.OpenToHost(box, sessPriv, extra, guard, now) == null, "a request with an extra key");
        var badType = MailboxCrypto.Outer(box, OnlineCrypto.Seal(sessPub, AeadKind.JoinRequest, box.Id, new byte[16], OnlineEnvelope.Wrap(new JsonObject
        {
            ["type"] = "kick", ["ref"] = B64u.Encode(R16()), ["name"] = "G", ["j"] = B64u.Encode(joinPub),
        }, now)));
        Check(PartyMessages.OpenToHost(box, sessPriv, badType, guard, now) == null, "a request of an unknown type");
    }

    // ---------------------------------------------------------------- follower flows

    private static void GuestFlow()
    {
        const long t0 = 1_000_000;
        var req = R16();
        var flow = FollowFlow.Guest(req, "Host", vpnInstalled: false, t0, out var fx);
        Check(fx.Count == 3 && One<PostToHost>(fx).Type == ToHostType.Join && Has<NoteFailedJoin>(fx, n => n.Guest) && Has<CloseGame>(fx), "title yes: request, network note, clean close");
        Check(flow.Phase == FollowPhase.Closing, "closing");
        Check(flow.Tick(t0 + 10_000).Count == 0, "nothing at 10 s");
        Check(One<PostToHost>(flow.Tick(t0 + 20_000)).Type == ToHostType.Join, "the request is posted again every 20 s");
        Check(flow.GameClosed(t0 + 21_000).Single() is ConnectVpn, "closed -> the VPN");
        Check(flow.GameClosed(t0 + 21_000).Count == 0, "closed twice: once");
        Check(flow.VpnDone(true, "", t0 + 30_000).Single() is StartGuestGame, "VPN up -> the waiting game");
        Check(flow.GameStarted(true, t0 + 40_000).Count == 0 && flow.Phase == FollowPhase.Waiting, "waiting for the code");
        Check(flow.FromHost(new PartyMessage(PartyMessageType.Code, R16(), Code: "10.8.1.5:9307"), t0 + 41_000).Count == 0, "another reference is ignored");
        Check(One<Notice>(flow.FromHost(new PartyMessage(PartyMessageType.Move, req, "Host"), t0 + 45_000)).Kind == MoveNotice.Moving && flow.Accepted, "the host said yes");
        Check(flow.FromHost(new PartyMessage(PartyMessageType.Move, req, "Host"), t0 + 46_000).Count == 0, "told once");
        Check(flow.Tick(t0 + 6 * 60_000).Count == 0, "accepted: no 5-minute end, no reposts");
        var code = flow.FromHost(new PartyMessage(PartyMessageType.Code, req, Code: "10.8.1.5:9307"), t0 + 7 * 60_000);
        Check(One<WriteCodeFile>(code).Code == "10.8.1.5:9307" && Has<Notice>(code, n => n.Kind == MoveNotice.CodeArrived) && flow.Phase == FollowPhase.Joined && flow.Done,
            "the code goes to the code file");
        Check(flow.FromHost(new PartyMessage(PartyMessageType.Code, req, Code: "10.8.1.5:9307"), t0 + 7 * 60_000 + 30_000).Count == 0, "a repost is ignored");
        Check(flow.FromHost(new PartyMessage(PartyMessageType.Stay, req), t0 + 8 * 60_000).Count == 0, "stay after the code: ignored");

        // Keep playing from the host, after the waiting game started: the message and the waiting game quits
        var kept = FollowFlow.Guest(req, "Host", true, t0, out _);
        kept.GameClosed(t0 + 1);
        kept.VpnDone(true, "", t0 + 2);
        kept.GameStarted(true, t0 + 3);
        var stay = kept.FromHost(new PartyMessage(PartyMessageType.Stay, req), t0 + 60_000);
        Check(One<Notice>(stay).Kind == MoveNotice.HostStaying && Has<QuitWaitingGame>(stay) && kept.Phase == FollowPhase.Stayed, "Keep playing -> staying on this connection");
        // Keep playing before the game is up: nothing to quit, and the late steps do nothing
        var early = FollowFlow.Guest(req, "Host", true, t0, out _);
        var early1 = early.FromHost(new PartyMessage(PartyMessageType.Stay, req), t0 + 1000);
        Check(One<Notice>(early1).Kind == MoveNotice.HostStaying && !Has<QuitWaitingGame>(early1), "Keep playing while closing");
        Check(early.GameClosed(t0 + 2000).Count == 0 && early.VpnDone(true, "", t0 + 3000).Count == 0, "no VPN or restart after Keep playing");
        // 5 minutes without an answer
        var silent = FollowFlow.Guest(req, "Host", true, t0, out _);
        silent.GameClosed(t0 + 1);
        silent.VpnDone(true, "", t0 + 2);
        silent.GameStarted(true, t0 + 3);
        var end = silent.Tick(t0 + FollowFlow.NoAnswerMs);
        Check(One<Notice>(end).Kind == MoveNotice.HostStaying && Has<QuitWaitingGame>(end), "5 minutes without an answer");
        // the host said yes, then its move failed
        var failed = FollowFlow.Guest(req, "Host", true, t0, out _);
        failed.FromHost(new PartyMessage(PartyMessageType.Move, req, "Host"), t0 + 5000);
        Check(One<Notice>(failed.FromHost(new PartyMessage(PartyMessageType.Stay, req), t0 + 90_000)).Kind == MoveNotice.HostMoveFailed, "stay after yes = the host's move failed");
        // the host said yes and never delivered
        var late = FollowFlow.Guest(req, "Host", true, t0, out _);
        late.FromHost(new PartyMessage(PartyMessageType.Move, req, "Host"), t0 + 5000);
        Check(late.Tick(t0 + FollowFlow.CodeWaitMs - 1).Count == 0 && One<Notice>(late.Tick(t0 + FollowFlow.CodeWaitMs)).Kind == MoveNotice.MoveTimedOut, "no code in the game's wait");
        // the code arrives before the game is up: written at once, joined when the game starts
        var quick = FollowFlow.Guest(req, "Host", true, t0, out _);
        quick.GameClosed(t0 + 1);
        Check(Has<WriteCodeFile>(quick.FromHost(new PartyMessage(PartyMessageType.Code, req, Code: "10.8.1.5:9307"), t0 + 2)), "an early code is written at once");
        quick.VpnDone(true, "", t0 + 3);
        quick.GameStarted(true, t0 + 4);
        Check(quick.Phase == FollowPhase.Joined, "joined once the game is up");
        // F2 row 13: the VPN fails
        var vpn = FollowFlow.Guest(req, "Host", false, t0, out _);
        vpn.GameClosed(t0 + 1);
        var fail = vpn.VpnDone(false, "Setup was cancelled.", t0 + 2);
        Check(One<Notice>(fail) is { Kind: MoveNotice.VpnFailed, Detail: "Setup was cancelled." } && vpn.Phase == FollowPhase.Failed && !Has<StartGuestGame>(fail), "the VPN failed: the final message");
        Check(vpn.Tick(t0 + FollowFlow.CodeWaitMs).Count == 0, "a failed flow stays quiet");
    }

    private static void MemberFlow()
    {
        const long t0 = 2_000_000;
        var move = R16();
        var flow = FollowFlow.Member(move, "Host", "a1b2c3d4e5f60718", vpnInstalled: false, t0, out var fx);
        var ask = One<AskInGame>(fx);
        Check(ask is { Kind: "move_member", Who: "Host", Install: true, Id: "a1b2c3d4e5f60718" }, "a verified move -> the question (installs first)");
        Check(FollowFlow.Member(move, "Host", "a1b2c3d4e5f60719", true, t0, out var fx2) != null && !One<AskInGame>(fx2).Install, "installed: no install line");
        Check(flow.GameClosed(t0).Count == 0 && flow.Tick(t0 + FollowFlow.CodeWaitMs * 2).Count == 0, "nothing happens before the answer");
        var yes = flow.Answer("yes", t0 + 5000);
        Check(One<PostToHost>(yes).Type == ToHostType.Follow && Has<CloseGame>(yes) && flow.Phase == FollowPhase.Closing, "yes -> follow + clean close");
        Check(flow.Answer("no", t0 + 6000).Count == 0, "one answer");
        flow.GameClosed(t0 + 7000);
        flow.VpnDone(true, "", t0 + 8000);
        flow.GameStarted(true, t0 + 9000);
        Check(Has<WriteCodeFile>(flow.FromHost(new PartyMessage(PartyMessageType.Code, move, Code: "10.8.0.9:9307"), t0 + 30_000)) && flow.Done, "the code goes to the file");

        var no = FollowFlow.Member(move, "Host", "a1b2c3d4e5f60720", true, t0, out _);
        var stay = no.Answer("no", t0 + 1000);
        Check(One<PostToHost>(stay).Type == ToHostType.Stay && !Has<CloseGame>(stay) && no.Phase == FollowPhase.Stayed, "no -> stay, the game keeps running");
        var closed = FollowFlow.Member(move, "Host", "a1b2c3d4e5f60721", true, t0, out _);
        Check(One<PostToHost>(closed.Answer("closed", t0 + 1000)).Type == ToHostType.Stay, "the question closed -> stay");
        var gone = FollowFlow.Member(move, "Host", "a1b2c3d4e5f60722", true, t0, out _);
        var off = gone.FromHost(new PartyMessage(PartyMessageType.Stay, move), t0 + 1000);
        Check(One<CancelInGame>(off).Id == "a1b2c3d4e5f60722" && One<Notice>(off).Kind == MoveNotice.HostMoveFailed, "the host's move failed before the answer: the question goes");
        var early = FollowFlow.Member(move, "Host", "a1b2c3d4e5f60723", true, t0, out _);
        Check(early.FromHost(new PartyMessage(PartyMessageType.Code, move, Code: "10.8.0.9:9307"), t0 + 1).Count == 0, "a code before the yes is not used");
    }

    // ---------------------------------------------------------------- host flow

    private static ToHostMessage Request(string name, byte[]? reference = null, ToHostType type = ToHostType.Join)
    {
        var (_, pub) = P256.Current.NewKeyPair();
        return new ToHostMessage(type, reference ?? R16(), name, pub, OnlineCrypto.Tag(pub));
    }

    private static ToHostMessage Answer(ToHostMessage member, byte[] moveId, bool follow) =>
        member with { Type = follow ? ToHostType.Follow : ToHostType.Stay, Ref = moveId };

    private static void HostFlow()
    {
        const long t0 = 3_000_000;
        var asks = 0;
        var moveId = R16();
        var flow = new HostMoveFlow("Hostname", vpnInstalled: false, () => "ask" + (++asks).ToString("x8"), () => moveId);
        var a = Request("Alice");
        var ask = One<AskInGame>(flow.Request(a, t0));
        Check(ask is { Kind: "move_host", Who: "Alice", Install: true } && flow.Phase == HostPhase.Asked, "a request -> the question at once");
        Check(flow.Request(a, t0 + 1000).Count == 0, "the same request again: once");
        var b = Request("Bob");
        Check(flow.Request(b, t0 + 2000).Count == 0 && flow.Waiting == 2, "a request while the question is open joins it");
        // the members: two in the party, one of them also a requester (it is asked once)
        var m1 = Request("Member1");
        var m2 = Request("Member2");
        var members = new List<(byte[], byte[])> { (m1.Tag, m1.JoinPub), (m2.Tag, m2.JoinPub), (b.Tag, b.JoinPub) };
        Check(flow.Answer("wrong-id", "yes", members, t0 + 3000).Count == 0, "another question's answer");
        var yes = flow.Answer(ask.Id, "yes", members, t0 + 5000);
        var sends = yes.OfType<SendParty>().ToList();
        Check(Has<NoteFailedJoin>(yes, n => !n.Guest), "yes: the host's network is marked");
        Check(sends.Count(s => s.Message.Type == PartyMessageType.Move && s.Message.Ref.SequenceEqual(moveId)) == 2, "each member gets the move (the requester among them once)");
        Check(sends.Count(s => s.Message.Type == PartyMessageType.Move && !s.Message.Ref.SequenceEqual(moveId)) == 2, "each waiting guest hears move");
        Check(sends.All(s => s.Message.Host == "Hostname"), "the move names the host");
        Check(One<Notice>(yes) is { Kind: MoveNotice.HostMoving, Count: 2 } && !Has<CloseGame>(yes) && flow.Moving, "the game stays open while members answer");
        // forged and late answers
        Check(flow.MemberAnswer(Answer(Request("Stranger"), moveId, true), t0 + 6000).Count == 0, "an answer from a tag that is not a member");
        Check(flow.MemberAnswer(Answer(m1, R16(), true), t0 + 6000).Count == 0, "an answer to another move");
        Check(flow.MemberAnswer(Answer(m1, moveId, true), t0 + 7000).Count == 0, "member 1 follows");
        Check(flow.MemberAnswer(Answer(m1, moveId, false), t0 + 7500).Count == 0, "one answer per member");
        Check(flow.Request(Request("Carol"), t0 + 8000).Single() is SendParty { Message.Type: PartyMessageType.Move }, "a request during the move: move at once");
        Check(Has<CloseGame>(flow.MemberAnswer(Answer(m2, moveId, false), t0 + 9000)) && flow.Phase == HostPhase.Closing, "every member answered: the game closes");
        Check(flow.GameClosed(t0 + 20_000).Single() is ConnectVpn, "closed -> VPN");
        Check(flow.VpnDone(true, "", t0 + 30_000).Single() is StartHostGame, "VPN -> host on the VPN route");
        Check(flow.Hosting(null, t0 + 40_000).Count == 0 && flow.Phase == HostPhase.Starting, "not on the tunnel yet");
        flow.Hosting("10.8.1.9:9307", t0 + 50_000);
        Check(flow.Tick(t0 + 52_000).Count == 0, "the code waits ~3 s");
        var codes = flow.Tick(t0 + 53_000).OfType<SendParty>().ToList();
        Check(codes.Count == 4 && codes.All(c => c.Message is { Type: PartyMessageType.Code, Code: "10.8.1.9:9307" }), "the code to the three guests and the member that followed");
        Check(codes.Count(c => c.Message.Ref.SequenceEqual(moveId)) == 1 && codes.Any(c => c.Tag.SequenceEqual(m1.Tag)) && !codes.Any(c => c.Tag.SequenceEqual(m2.Tag)),
            "not to the member that stayed");
        Check(flow.Tick(t0 + 60_000).Count == 0 && flow.Tick(t0 + 83_000).OfType<SendParty>().Count() == 4, "posted again every 30 s");
        var late = Request("Dave");
        var lateFx = flow.Request(late, t0 + 90_000);
        Check(lateFx.Count == 2 && lateFx.OfType<SendParty>().Any(s => s.Message.Type == PartyMessageType.Code), "a request while hosting gets move and the code");
        var report = flow.Tick(t0 + 53_000 + HostMoveFlow.FollowReportMs);
        Check(Has<Notice>(report, n => n is { Kind: MoveNotice.NotFollowed, Name: "Member2", Count: 0 }), "the host is told who did not follow");
        Check(!Has<Notice>(flow.Tick(t0 + 53_000 + HostMoveFlow.FollowReportMs + 30_000)), "told once");
        flow.Tick(t0 + 53_000 + HostMoveFlow.ServeMs + 1);
        Check(flow.Phase == HostPhase.Done && flow.Ended, "done after 10 minutes");

        // rate: 5 requests a minute per party; bundling: one question per 30 s
        var rate = new HostMoveFlow("H", true, () => "ask" + (++asks).ToString("x8"));
        var first = rate.Request(Request("G1"), t0);
        Check(!One<AskInGame>(first).Install, "installed: no install line");
        for (var i = 2; i <= 5; i++) rate.Request(Request("G" + i), t0 + i * 1000);
        Check(rate.Waiting == 5, "five requests bundled");
        Check(rate.Request(Request("G6"), t0 + 10_000).Count == 0 && rate.Waiting == 5, "the sixth in a minute is dropped");
        var no = rate.Answer(rate.AskId, "no", Array.Empty<(byte[], byte[])>(), t0 + 20_000);
        Check(no.Count == 5 && no.All(e => e is SendParty { Message.Type: PartyMessageType.Stay }) && rate.Phase == HostPhase.Idle, "no -> Keep playing to every bundled guest");
        Check(rate.Request(Request("G7"), t0 + 25_000).Count == 0, "still over the rate");
        Check(One<AskInGame>(rate.Request(Request("G8"), t0 + 61_000)) is { Who: "G8" }, "a new minute, the last question long ago: asked at once");
        var bundle = new HostMoveFlow("H", true, () => "ask" + (++asks).ToString("x8"));
        bundle.Request(Request("Alexandra"), t0);
        bundle.Answer(bundle.AskId, "closed", Array.Empty<(byte[], byte[])>(), t0 + 1000);
        bundle.Request(Request("Bo"), t0 + 5000);
        bundle.Request(Request("Cy"), t0 + 6000);
        Check(bundle.Tick(t0 + 29_000).Count == 0 && One<AskInGame>(bundle.Tick(t0 + 30_000)).Who == "Bo +1", "two requests, one question (\"Bo +1\")");
        Check(HostMoveFlow.WhoText(new[] { new string('n', 40), "x", "y" }).EndsWith(" +2") && HostMoveFlow.WhoText(new[] { new string('n', 40), "x", "y" }).Length <= 24,
            "a long name keeps its +n within 24");
        // a question nobody answers: withdrawn after 5 minutes, the guests let go
        var ignored = new HostMoveFlow("H", true, () => "ask" + (++asks).ToString("x8"));
        ignored.Request(Request("G"), t0);
        var expire = ignored.Tick(t0 + HostMoveFlow.AskLifeMs);
        Check(Has<CancelInGame>(expire) && Has<SendParty>(expire, s => s.Message.Type == PartyMessageType.Stay) && ignored.Phase == HostPhase.Idle, "an unanswered question goes after 5 minutes");
        // no members: yes closes at once; members that never answer: closes after 15 s
        var alone = new HostMoveFlow("H", true, () => "ask" + (++asks).ToString("x8"));
        alone.Request(Request("G"), t0);
        Check(Has<CloseGame>(alone.Answer(alone.AskId, "yes", Array.Empty<(byte[], byte[])>(), t0 + 1000)), "no members: the game closes at once");
        var slow = new HostMoveFlow("H", true, () => "ask" + (++asks).ToString("x8"));
        slow.Request(Request("G"), t0);
        var sm = Request("M");
        slow.Answer(slow.AskId, "yes", new[] { (sm.Tag, sm.JoinPub) }, t0 + 1000);
        Check(slow.Tick(t0 + 15_999).Count == 0 && Has<CloseGame>(slow.Tick(t0 + 16_000)), "a member that does not answer: the game closes after 15 s");
        Check(slow.MemberAnswer(sm with { Type = ToHostType.Join }, t0 + 17_000).Count == 0, "a join request is not a member answer");
    }

    private static void HostFailures()
    {
        const long t0 = 4_000_000;
        var moveId = R16();
        var flow = new HostMoveFlow("H", false, () => "abcdef0123456789", () => moveId);
        var g = Request("G");
        flow.Request(g, t0);
        var m1 = Request("M1");
        var m2 = Request("M2");
        flow.Answer("abcdef0123456789", "yes", new[] { (m1.Tag, m1.JoinPub), (m2.Tag, m2.JoinPub) }, t0 + 1000);
        flow.MemberAnswer(Answer(m1, moveId, true), t0 + 2000);
        flow.MemberAnswer(Answer(m2, moveId, false), t0 + 3000);
        flow.GameClosed(t0 + 4000);
        var fail = flow.VpnDone(false, "OpenVPN could not be installed.", t0 + 5000);
        Check(One<Notice>(fail) is { Kind: MoveNotice.VpnFailed, Detail: "OpenVPN could not be installed." } && flow.Phase == HostPhase.Failed && flow.Ended, "F2 row 13 at the host");
        var stays = fail.OfType<SendParty>().ToList();
        Check(stays.Count == 2 && stays.All(s => s.Message.Type == PartyMessageType.Stay) && stays.Any(s => s.Tag.SequenceEqual(g.Tag)) && stays.Any(s => s.Tag.SequenceEqual(m1.Tag)),
            "everyone still waiting is let go (not the member that stayed)");
        Check(flow.Request(Request("Late"), t0 + 6000).Count == 0, "no requests after a failed move");
        var start = new HostMoveFlow("H", true, () => "abcdef0123456780", () => moveId);
        start.Request(g with { Ref = R16() }, t0);
        start.Answer("abcdef0123456780", "yes", Array.Empty<(byte[], byte[])>(), t0 + 1);
        start.GameClosed(t0 + 2);
        start.VpnDone(true, "", t0 + 3);
        var noStart = start.HostStartFailed(t0 + 4);
        Check(noStart.Single() is SendParty { Message.Type: PartyMessageType.Stay } && start.Phase == HostPhase.Failed, "the host's game did not start again: the guest is let go");
    }

    // ---------------------------------------------------------------- come along

    private static void ComeAlong()
    {
        var party = new FriendStatus { State = FriendState.Hosting, Name = "Newhost", Players = 2, Max = 4, Route = PartyRoute.Vpn, Code = "10.8.1.20:9307" };
        var m = new PartyMessage(PartyMessageType.ComeAlong, R16(), "Oldhost", Target: "Newhost", Party: party);
        var flow = ComeAlongFlow.Start(m, "0123456789abcdef", vpnInstalled: false, out var fx);
        Check(One<AskInGame>(fx) is { Kind: "come_along", Who: "Oldhost", Target: "Newhost", Install: true }, "come along -> the question (VPN party, not installed)");
        ComeAlongFlow.Start(m with { Party = party with { Route = PartyRoute.Direct, Code = InternetCode() } }, "0123456789abcdee", false, out var direct);
        Check(!One<AskInGame>(direct).Install, "a direct party needs no VPN");
        Check(flow.GameClosed(0).Count == 0, "nothing before the answer");
        Check(flow.Answer("yes", 1).Single() is CloseGame && flow.Phase == ComePhase.Closing, "yes -> clean close");
        Check(flow.GameClosed(2).Single() is JoinParty { HostName: "Newhost" } join && join.Party == party && flow.Phase == ComePhase.Done, "then the join of the new party");
        var no = ComeAlongFlow.Start(m, "0123456789abcdea", true, out _);
        Check(no.Answer("no", 1).Count == 0 && no.Phase == ComePhase.Done && no.GameClosed(2).Count == 0, "no -> stays");

        // the host's side: as many as the new party has seats
        var members = Enumerable.Range(0, 3).Select(_ => { var r = Request("x"); return (r.Tag, r.JoinPub); }).ToList();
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
        Check(JoinFailure.CanMove(now - 60_000, now) && !JoinFailure.CanMove(now - 301_000, now) && !JoinFailure.CanMove(null, now) && !JoinFailure.CanMove(now + 200_000, now),
            "row 7: a move only with a live hello");
        Check(!JoinFailure.NotHosting(now - 30_000, false, now) && JoinFailure.NotHosting(now - 35_000, false, now) && !JoinFailure.NotHosting(now - 99_000, true, now) &&
              !JoinFailure.NotHosting(null, false, now), "row 7: no hello after 35 s of connecting");
        Check(JoinFailure.Refusal("guest", "error", "Wrong party password.", false) == "Wrong party password.", "row 8: the reason");
        Check(JoinFailure.Refusal("guest", "error", "a\u0007b\nc", false) == "abc", "row 8: display text only");
        Check(JoinFailure.Refusal("guest", "error", "x", true) == null, "an error after being in is not a refusal");
        Check(JoinFailure.Refusal("guest", "connecting", "x", false) == null && JoinFailure.Refusal("host", "error", "x", false) == null, "only a guest's error");
        Check(JoinFailure.Refusal("guest", "error", null, false) == "", "a refusal without a reason");
    }

    // ---------------------------------------------------------------- start variables, network mark, texts

    private static void Env()
    {
        var internet = InternetCode();
        var env = MoveEnv.Join(true, internet, "Host\u200b", vpnInstalled: false, allowLoopback: false, "0123456789abcdef");
        Check(env.Count == 4 && env["BB_ONLINE_HELP"] == "1" && env["BB_ONLINE_JOIN_ID"] == "0123456789abcdef" && env["BB_ONLINE_HOST_NAME"] == "Host" &&
              env["BB_ONLINE_VPN_MISSING"] == "1", "an Internet join: the online help");
        var quiet = MoveEnv.Join(true, internet, "", vpnInstalled: true, false, "0123456789abcdef");
        Check(quiet.Count == 2 && !quiet.ContainsKey("BB_ONLINE_HOST_NAME") && !quiet.ContainsKey("BB_ONLINE_VPN_MISSING"), "no name, VPN installed");
        Check(MoveEnv.Join(false, internet, "H", false, false, "0123456789abcdef").Count == 0, "online features off: nothing");
        Check(MoveEnv.Join(true, TunnelCode(), "H", false, false, "0123456789abcdef").Count == 0, "a VPN join: nothing");
        Check(MoveEnv.Join(true, PartyCodes.Encode(true, false, new byte[] { 192, 168, 1, 5 }, 9307, PartyCodes.FitSecret(null, false)), "H", false, false, "0123456789abcdef").Count == 0,
            "a LAN join: nothing");
        Check(MoveEnv.Join(true, "203.0.113.5:9307", "H", false, false, "0123456789abcdef").Count == 0, "an address without a mailbox: nothing");
        Check(MoveEnv.Join(true, internet, "H", false, false, "XYZ").Count == 0, "a bad id: nothing");
        var restart = MoveEnv.Restart(@"C:\user\party_move_code.txt");
        Check(restart["BB_PARTY_CODE"] == "" && restart["BB_PARTY_CODE_FILE"].EndsWith("party_move_code.txt") && restart["BB_PARTY_CODE_WAIT"] == "600" &&
              restart["BB_ONLINE_HELP"] == "0", "a moved guest's restart waits 600 s for the code file");
        Check(MoveEnv.HostRestart()["BB_PARTY_AUTOCONTINUE"] == "1", "the host's restart loads the same save");
        Check(MoveEnv.CodeFileText("10.8.1.5:9307") == "internet=10.8.1.5:9307\n", "the code file's form");
        var run = PartyRun.From(new Dictionary<string, string?>
        {
            ["BB_PARTY"] = "join", ["BB_PARTY_CODE"] = internet, ["BB_ONLINE_HELP"] = "1", ["BB_ONLINE_JOIN_ID"] = "0123456789abcdef", ["BB_ONLINE_HOST_NAME"] = "Host",
        })!;
        Check(run.JoinId == "0123456789abcdef" && run.HostName == "Host" && run.CodeFile == "", "the run knows the title's answer id");
        var moved = PartyRun.From(new Dictionary<string, string?> { ["BB_PARTY"] = "join", ["BB_PARTY_CODE"] = "", ["BB_PARTY_CODE_FILE"] = "f", ["BB_ONLINE_HELP"] = "0", ["BB_ONLINE_JOIN_ID"] = "0123456789abcdef" })!;
        Check(moved.JoinId == "" && moved.CodeFile == "f", "a moved run has no title question");
        Check(AskIds.New() is { Length: 16 } id && PartyCommandWriter.ValidAskId(id), "ask ids are what the game takes");
    }

    private static void NetworkMark()
    {
        var now = new DateTime(2026, 12, 10, 0, 0, 0, DateTimeKind.Utc);
        var one = FailedHosts.Add(null, "aaaa", now);
        Check(one.Count == 1 && !FailedHosts.ShouldMark(one), "one host: that host's network");
        var again = FailedHosts.Add(one, "aaaa", now.AddMinutes(5));
        Check(again.Count == 1 && !FailedHosts.ShouldMark(again), "the same host twice: still one");
        var two = FailedHosts.Add(again, "bbbb", now.AddMinutes(10));
        Check(FailedHosts.ShouldMark(two), "two hosts: this network");
        var old = FailedHosts.Add(one, "cccc", now.AddDays(31));
        Check(old.Count == 1 && !FailedHosts.ShouldMark(old), "a host from over 30 days ago is forgotten");
        var many = new Dictionary<string, DateTime>();
        for (var i = 0; i < 12; i++) many = FailedHosts.Add(many, "h" + i, now.AddMinutes(i));
        Check(many.Count == FailedHosts.Keep && many.ContainsKey("h11") && !many.ContainsKey("h0"), "at most 8, the oldest go");
        var record = new NetworkRecord { FailedHosts = two };
        var json = System.Text.Json.JsonSerializer.Serialize(record);
        Check(System.Text.Json.JsonSerializer.Deserialize<NetworkRecord>(json)!.FailedHosts!.Count == 2, "the record keeps the hosts");
    }

    private static void Texts()
    {
        var final = MoveTexts.Text(new Notice(MoveNotice.VpnFailed, "", "Setup was cancelled."));
        Check(final.StartsWith("Couldn't connect through the Nightwatch VPN either.") && final.Contains("Setup was cancelled.") && final.Contains("(LAN)") &&
              final.Contains("your own VPN") && final.Contains("send a report"), "F2 row 13's final message names what is left and the report");
        Check(MoveTexts.Text(new Notice(MoveNotice.HostStaying, "Host")).StartsWith("Host is staying on this connection"), "Keep playing");
        Check(MoveTexts.Text(new Notice(MoveNotice.HostNotHosting, "Host")).StartsWith("Host isn't hosting right now") &&
              MoveTexts.Text(new Notice(MoveNotice.HostNotHosting)).StartsWith("The host isn't hosting"), "row 7");
        Check(MoveTexts.Text(new Notice(MoveNotice.Refused, "", "Wrong party password.")).EndsWith("Wrong party password.") &&
              !MoveTexts.Text(new Notice(MoveNotice.Refused)).Contains("VPN"), "row 8: the reason, no VPN offer");
        Check(MoveTexts.Text(new Notice(MoveNotice.NotFollowed, "A, B", Count: 1)).Contains("A, B stayed behind") &&
              MoveTexts.Text(new Notice(MoveNotice.NotFollowed, "A, B", Count: 1)).Contains("1 member(s)"), "who did not follow");
        foreach (var kind in Enum.GetValues<MoveNotice>())
            Check(MoveTexts.Text(new Notice(kind, "N", "D", 1)).Length > 0 && MoveTexts.Title(kind).Length > 0, "a text for " + kind);
    }
}
