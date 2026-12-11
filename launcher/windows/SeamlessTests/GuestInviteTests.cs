using System.Security.Cryptography;
using System.Text;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Core.Online.Lobby;

/// <summary>A guest's invites (user, 11 Dec 2026; Core/Online/Friends/GuestInvites.cs): the offer for every state of the game,
/// the invite a guest builds for its host's party (with the host's key, which the invited join pins), the invite's wire
/// form and its strict reading, the receiving side (the host's key and name, the title, when the invite goes), the rows of
/// the column and of the game's page, the in-game question's "via", and the "host first" wait.</summary>
internal static class GuestInviteTests
{
    private const string Prefix = "nightwatch-coop-9.9.9-";

    private static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException("guest invites: " + message);
    }

    internal static void Run()
    {
        Offers();
        Build();
        Wire();
        Receiving();
        Rows();
        Ask();
        HostWait();
        Console.WriteLine("PASS: guest invites: offers (host, guest, host first, every reason), the host's party with its key, wire form, receiving side, rows, question, host-first wait");
    }

    private static Friend F(string name, FriendStatus? status)
    {
        var (id, code) = DemoFriendsTransport.Fake(name);
        return new Friend { KeyId = id, Code = code, NoteName = name, Status = status };
    }

    private static string Key(string name) => DemoFriendsTransport.Fake(name).KeyId;

    private static string InternetCode() => PartyCodes.Encode(false, false, DemoLobbyTransport.RandomPublic(), GuestCodes.DefaultPort, RandomNumberGenerator.GetBytes(6));

    private static GuestParty Guest(string? hostKey = null, bool mailbox = true, string? code = null) =>
        new(code ?? InternetCode(), "hunter", 4, mailbox, hostKey ?? Key("Hanna"), "Hanna");

    private static InviteOffer Offer(bool running, string runMode, string role, string state, bool hostingWithCode = false, string partyMode = "join",
        GuestParty? guest = null) =>
        GuestInvites.Offer(new InviteInputs(running, runMode, role, state, hostingWithCode, partyMode, guest));

    // ---------------------------------------------------------------- the offer

    private static void Offers()
    {
        // no game: the launcher on Host or Join starts it as a host; co-op off: "host a party first" as before
        Check(Offer(false, "", "", "", partyMode: "join") is { Way: InviteWay.HostFirst, Step: HostStep.Start }, "no game, on Join: start as a host");
        Check(Offer(false, "", "", "", partyMode: "host") is { Way: InviteWay.HostFirst, Step: HostStep.Start }, "no game, on Host: start as a host");
        Check(Offer(false, "", "", "", partyMode: "off") is { Way: InviteWay.None, Why: NoInvite.NoCode }, "no game, co-op off: no invite");
        // hosting
        Check(Offer(true, "host", "host", "hosting", hostingWithCode: true) == InviteOffer.Hosting, "hosting with a code: the host's invite");
        Check(Offer(true, "host", "host", "joined", hostingWithCode: false) is { Way: InviteWay.None, Why: NoInvite.NoCode }, "hosting without a code: none");
        // a guest in someone's party
        var guest = Guest();
        var offer = Offer(true, "join", "guest", "joined", guest: guest);
        Check(offer is { Way: InviteWay.Guest, PartyHost: "Hanna" } && offer.HostKey == guest.HostKey, "a guest whose join pinned the host's key: a guest's invite");
        Check(Offer(true, "join", "guest", "waiting_for_world", guest: guest).Way == InviteWay.Guest, "also while the host's world loads");
        Check(Offer(true, "join", "guest", "joined", guest: guest with { HostKey = "" }) is { Way: InviteWay.None, Why: NoInvite.PastedCode },
            "a pasted code (the first hello trusted): only the host can invite");
        Check(Offer(true, "join", "guest", "joined", guest: guest with { HostKey = "zz" }).Why == NoInvite.PastedCode, "a broken key counts as none");
        Check(Offer(true, "join", "guest", "joined", guest: guest with { Mailbox = false }) is { Way: InviteWay.None, Why: NoInvite.OwnRoute },
            "a VPN / LAN code (no mailbox, no key): only the host can invite");
        Check(Offer(true, "", "guest", "joined") is { Way: InviteWay.None, Why: NoInvite.HostOnly }, "a join this launcher did not watch: only the host");
        Check(Offer(true, "join", "guest", "reconnecting", guest: guest) is { Way: InviteWay.None, Why: NoInvite.Reconnecting },
            "a guest reconnecting: no restart over its party");
        // in nobody's party
        Check(Offer(true, "join", "guest", "connecting") is { Way: InviteWay.HostFirst, Step: HostStep.Restart, Restarts: true },
            "a Join game not linked to a host: restart as a host");
        Check(Offer(true, "join", "", "") is { Way: InviteWay.HostFirst, Step: HostStep.Restart }, "a Join game with no status yet: restart as a host");
        Check(Offer(true, "host", "host", "starting") is { Way: InviteWay.HostFirst, Step: HostStep.Wait, Restarts: false },
            "a host game whose party is not open yet: wait for it");
        Check(Offer(true, "", "", "") is { Way: InviteWay.None, Why: NoInvite.NoCoop }, "a game without co-op: none (another save)");
        foreach (var why in Enum.GetValues<NoInvite>().Where(w => w != NoInvite.None))
        {
            Check(GuestInvites.Text(why).Length > 0, "a text for " + why);
            Check(GuestInvites.GameWord(why).Length > 0, "a game word for " + why);
        }
        // who the Invite is for
        var host = F("Hanna", new FriendStatus { State = FriendState.Hosting });
        var party = F("Pim", new FriendStatus { State = FriendState.InParty });
        var online = F("Olaf", new FriendStatus { State = FriendState.Launcher });
        var away = F("Wren", null);
        Check(!offer.For(host) && offer.For(online) && !offer.For(party) && !offer.For(away), "a guest invites online friends, not its own host");
        Check(InviteOffer.Hosting.For(host), "a host may still invite a hosting friend (it would bring its guests)");
        var pasted = Offer(true, "join", "guest", "joined", guest: guest with { HostKey = "" });
        Check(pasted.ShowsWhy(online) && !pasted.ShowsWhy(party) && !pasted.ShowsWhy(away), "the reason shows on rows that would have Invite");
        Check(!InviteOffer.NotHosting.ShowsWhy(online), "\"host a party first\" shows no button, as before");
        Check(offer.Tip?.Contains("Hanna") == true && pasted.Tip == GuestInvites.Text(NoInvite.PastedCode) && InviteOffer.Hosting.Tip == null, "tips");
    }

    // ---------------------------------------------------------------- the host's party a guest's invite carries

    private static SeamlessSession.Status GameStatus(params SeamlessSession.Member[] members) =>
        new("guest", "joined", "", "", "", "", "", members, "", 2);

    private static void Build()
    {
        var g = Guest();
        var game = GameStatus(new SeamlessSession.Member("Hanna", true, true, false, 40, "m24_01_00_00"),
            new SeamlessSession.Member("Gus", true, true, true, 0, "m24_02_00_00"),
            new SeamlessSession.Member("Lost", false, false, false, 0, ""));
        var party = GuestInvites.Build(g, game, Prefix + "abc", "nocturne@1.2");
        Check(party is { State: FriendState.Hosting, Name: "Hanna", Players: 2, Max: 4, Ng: 2, Route: PartyRoute.Direct, Password: "hunter", Mods: "nocturne@1.2" },
            "the host's party: its name, the members in, the run's size, the host's NG, the password");
        Check(party!.Code == FriendStatus.AcceptJoinCode(g.Code, PartyRoute.Direct) && party.HostKey == g.HostKey, "the code joined with, the host's key");
        Check(party.Area == AreaNames.Name("m24_01_00_00", 0), "the host member's area");
        Check(party.Build == Prefix + "abc", "this build (the host's: they play together)");
        Check(GuestInvites.Build(g, game, Prefix, "-")!.Mods == "", "no mods label: none");
        Check(GuestInvites.Build(g, null, Prefix, "")!.Players == 1, "no game status: one player");
        Check(GuestInvites.Build(g with { HostKey = "" }, game, Prefix, "") == null, "no pinned key: no guest invite");
        Check(GuestInvites.Build(g with { Mailbox = false }, game, Prefix, "") == null, "no mailbox: no guest invite");
        Check(GuestInvites.Build(g with { Code = "10.8.0.5:7777" }, game, Prefix, "") == null, "not an Internet party code: none");
        Check(GuestInvites.Build(g with { Password = "a\nb" }, game, Prefix, "") == null, "a password the receiver would refuse: none");
        Check(GuestInvites.Build(g with { HostName = "" }, game, Prefix, "")!.Name == NameRules.Clean(""), "an unknown host's name: the cleaned default");
        Check(GuestInvites.Build(g with { Max = 40 }, game, Prefix, "")!.Max == FriendStatus.MaxPlayers, "the size is clamped");
    }

    // ---------------------------------------------------------------- the wire form

    private static void Wire()
    {
        var g = Guest();
        var party = GuestInvites.Build(g, null, Prefix + "abc", "")!;
        var invite = Invite.Create(party, 1_700_000_000_000);
        var json = invite.ToJson();
        var o = JsonNode.Parse(json)!.AsObject();
        Check(o["hk"]?.GetValue<string>() == B64u.Encode(FriendCrypto.KeyIdOf(g.HostKey)!), "\"hk\" is the host's key id, b64u");
        Check(o["name"]?.GetValue<string>() == "Hanna", "\"name\" is the host's");
        var back = Invite.Parse(json);
        Check(back != null && back.Party.HostKey == g.HostKey && back.Party.Code == party.Code && back.Party.Password == "hunter", "a guest's invite round-trips");
        Check(JoinGate.Decide(back!.Party, Prefix) is { CanJoin: true, Password: false } verdict && verdict.Code == party.Code,
            "it joins at once like a host's invite: the code, no password asked");
        // a host's invite carries no "hk"
        var own = party with { HostKey = "" };
        Check(JsonNode.Parse(Invite.Create(own, 1).ToJson())!.AsObject().ContainsKey("hk") == false, "a host's invite has no \"hk\"");
        // strict: a bad "hk" never falls back to the inviter's key; a guest's invite without the host's name is no invite
        foreach (var bad in new JsonNode?[] { "AAAA", 5, null, B64u.Encode(new byte[15]), B64u.Encode(new byte[17]) })
        {
            var copy = JsonNode.Parse(json)!.AsObject();
            copy["hk"] = bad;
            Check(Invite.Parse(Encoding.UTF8.GetBytes(copy.ToJsonString())) == null, "a bad \"hk\" drops the invite: " + (bad?.ToJsonString() ?? "null"));
        }
        var nameless = JsonNode.Parse(json)!.AsObject();
        nameless.Remove("name");
        Check(Invite.Parse(Encoding.UTF8.GetBytes(nameless.ToJsonString())) == null, "a guest's invite without the host's name: dropped");
        // a status (not an invite) with "hk" and no code keeps no key
        var status = JsonNode.Parse(json)!.AsObject();
        status.Remove("code");
        status.Remove("password");
        Check(FriendStatus.Parse(Encoding.UTF8.GetBytes(status.ToJsonString())) is { HostKey: "" }, "no code, no host key");
        // the come-along message still fits with a guest's party in it (a host that took a guest's invite brings its guests)
        var message = new BloodborneLauncher.Core.Online.Move.PartyMessage(BloodborneLauncher.Core.Online.Move.PartyMessageType.ComeAlong,
            new byte[16], "Ophelia_long_host_name_1", Target: "Hanna", Party: party with { Area = "Cathedral Ward", Mods = "nocturne@1.2" },
            TargetKey: FriendCrypto.KeyIdOf(g.HostKey));
        Check(BloodborneLauncher.Core.Online.Move.PartyMessages.MessageJson(message).Length <= BloodborneLauncher.Core.Online.Move.PartyMessages.MaxMessageBytes,
            "come along with a guest's party fits the mailbox");
    }

    // ---------------------------------------------------------------- the receiving side

    private static void Receiving()
    {
        var now = DateTimeOffset.FromUnixTimeMilliseconds(1_700_000_000_000);
        var g = Guest();
        var party = GuestInvites.Build(g, null, Prefix, "")!;
        var gus = Key("Gus");
        var book = new InviteBook();
        var pending = book.Receive(gus, "Gus", Invite.Create(party, now.ToUnixTimeMilliseconds()), now, InviteRoute.Popup, out _)!;
        Check(pending is { ViaGuest: true, HostName: "Hanna" } && pending.HostKeyId == g.HostKey && pending.From == gus,
            "a guest's invite: the join expects the host's key and names the host; the inviter stays the guest (mute, block)");
        Check(pending.Title.Contains("Gus") && pending.Title.Contains("Hanna"), "the title names both: " + pending.Title);
        Check(book.StatusChanged(gus, false, FriendState.InParty) == null && book.Current == pending, "the guest still in a party: the invite stays");
        Check(book.StatusChanged(Key("Olaf"), true, FriendState.Alone) == null, "another friend: nothing");
        Check(book.StatusChanged(gus, false, FriendState.Alone) == pending && book.Current == null, "the guest left the party: the invite goes");
        book = new InviteBook();
        pending = book.Receive(gus, "Gus", Invite.Create(party, now.ToUnixTimeMilliseconds()), now, InviteRoute.Popup, out _)!;
        Check(book.StatusChanged(g.HostKey, true, FriendState.Hosting) == null, "the host (a friend here too) still hosts: stays");
        Check(book.StatusChanged(g.HostKey, true, FriendState.Launcher) == pending, "the host stopped hosting: the invite goes");
        // a host's own invite: as before
        book = new InviteBook();
        var hanna = Key("Hanna");
        var own = book.Receive(hanna, "Hanna", Invite.Create(party with { HostKey = "" }, now.ToUnixTimeMilliseconds()), now, InviteRoute.Popup, out _)!;
        Check(own is { ViaGuest: false, HostName: "Hanna" } && own.HostKeyId == hanna && own.Title.Contains("Hanna") && !own.Title.Contains("Gus"),
            "a host's invite: its own key and name");
        Check(book.StatusChanged(hanna, true, FriendState.InParty) == own, "a host's invite goes when it stops hosting");
        // blocks and mutes are the inviting guest's
        book = new InviteBook();
        book.Block(gus);
        Check(book.Receive(gus, "Gus", Invite.Create(party, now.ToUnixTimeMilliseconds()), now, InviteRoute.Popup, out _) == null, "a blocked guest's invite: dropped");
        // the come-along target a host brings its guests to: the host's key, not the inviter's
        Check(FriendCrypto.KeyIdOf(pending.HostKeyId) is { } target && OnlineCrypto.Same(target, FriendCrypto.KeyIdOf(g.HostKey)!), "come along pins the host's key");
    }

    // ---------------------------------------------------------------- rows

    private static void Rows()
    {
        var friends = new List<Friend>
        {
            F("Hanna", new FriendStatus { State = FriendState.Hosting, Code = InternetCode(), Max = 4, Players = 2 }),
            F("Olaf", new FriendStatus { State = FriendState.Launcher }),
            F("Pim", new FriendStatus { State = FriendState.InParty, Host = "Hanna" }),
            F("Wren", null),
        };
        var guest = GuestInvites.Offer(new InviteInputs(true, "join", "guest", "joined", false, "join", Guest(Key("Hanna"))));
        var rows = FriendRows.Groups(friends, Prefix, guest).SelectMany(g => g.Rows).ToDictionary(r => r.Name);
        Check(rows["Olaf"].CanInvite && rows["Olaf"].InviteTip?.Contains("Hanna") == true, "a guest invites Olaf to Hanna's party");
        Check(!rows["Hanna"].CanInvite && rows["Hanna"].InviteTip == null, "not the host itself");
        Check(!rows["Pim"].CanInvite && !rows["Wren"].CanInvite, "not in-party or offline friends");
        var pasted = GuestInvites.Offer(new InviteInputs(true, "join", "guest", "joined", false, "join", Guest("")));
        var off = FriendRows.Groups(friends, Prefix, pasted).SelectMany(g => g.Rows).ToDictionary(r => r.Name);
        Check(!off["Olaf"].CanInvite && off["Olaf"].InviteTip == GuestInvites.Text(NoInvite.PastedCode), "pasted code: Invite off with the reason");
        Check(off["Wren"].InviteTip == null, "no reason on an offline row");

        var game = GameBridge.Rows(friends, guest).ToDictionary(r => r.Name);
        Check(game["Olaf"] is { CanInvite: true, Restart: false, Why: "" } && !game["Hanna"].CanInvite, "the game's page: a guest's invite");
        var restart = GuestInvites.Offer(new InviteInputs(true, "join", "guest", "connecting", false, "join", null));
        var gameRestart = GameBridge.Rows(friends, restart).ToDictionary(r => r.Name);
        Check(gameRestart["Olaf"] is { CanInvite: true, Restart: true } && gameRestart["Hanna"] is { CanInvite: true, Restart: true },
            "in nobody's party: Invite restarts as a host (any online friend not in a party)");
        var json = Encoding.UTF8.GetString(GameBridge.SerializeFriends(GameBridge.Rows(friends, pasted)));
        Check(json.Contains("\"can_invite\":false,\"why\":\"pasted\"") && !json.Contains("restart"), "the reason word in party_friends.json: " + json);
        var json2 = Encoding.UTF8.GetString(GameBridge.SerializeFriends(GameBridge.Rows(friends, restart)));
        Check(json2.Contains("\"can_invite\":true,\"restart\":true") && !json2.Contains("why"), "the restart flag in party_friends.json");
        Check(!Encoding.UTF8.GetString(GameBridge.SerializeFriends(GameBridge.Rows(friends, true))).Contains("restart"), "a host's rows as before");
    }

    // ---------------------------------------------------------------- the in-game question

    private static void Ask()
    {
        var ask = Encoding.UTF8.GetString(PartyCommandWriter.SerializeAsk("0123456789abcdef", "invite", "Hanna", "Bob", via: "Gus"));
        Check(ask == "{\"action\":\"ask\",\"id\":\"0123456789abcdef\",\"kind\":\"invite\",\"who\":\"Hanna\",\"target\":\"Bob\",\"count\":0,\"install\":false,\"via\":\"Gus\"}",
            "a guest's invite question names the host (who) and the guest (via): " + ask);
        var plain = Encoding.UTF8.GetString(PartyCommandWriter.SerializeAsk("0123456789abcdef", "invite", "Hanna"));
        Check(!plain.Contains("via"), "a host's invite has no via");
        Check(Encoding.UTF8.GetString(PartyCommandWriter.SerializeAsk("0123456789abcdef", "invite_host", "Hanna", "", 2, via: "Gus")).Contains("\"via\":\"Gus\""),
            "invite_host too");
        var refused = false;
        try { PartyCommandWriter.SerializeAsk("0123456789abcdef", "come_along", "Hanna", "Bob", via: "Gus"); }
        catch (ArgumentException) { refused = true; }
        Check(refused, "only an invite names a via");
        var clean = Encoding.UTF8.GetString(PartyCommandWriter.SerializeAsk("0123456789abcdef", "invite", "Hanna", via: "G‮us"));
        Check(clean.Contains("\"via\":\"Gus\""), "the via name is cleaned");
    }

    // ---------------------------------------------------------------- the "host first" wait

    private static void HostWait()
    {
        var now = DateTimeOffset.FromUnixTimeMilliseconds(1_700_000_000_000);
        var wait = new HostInvite(Key("Olaf"), "Olaf", now + GuestInvites.HostWait);
        Check(wait.Step(now, true, false) == HostInvite.Next.Wait, "the old game still runs (restart): wait");
        Check(wait.Step(now, true, true) == HostInvite.Next.Wait, "not started yet: never sent to an old game");
        Check(wait.Step(now, false, false) == HostInvite.Next.Wait, "between the games: wait");
        var started = wait with { Started = true };
        Check(started.Step(now, true, false) == HostInvite.Next.Wait, "the new game loads: wait");
        Check(started.Step(now, true, true) == HostInvite.Next.Send, "the party is open: send");
        Check(started.Step(now, false, false) == HostInvite.Next.Drop, "the new game ended first: drop");
        Check(started.Step(now + GuestInvites.HostWait, true, false) == HostInvite.Next.Drop, "the deadline: drop");
        Check(wait.Step(now + GuestInvites.HostWait, false, false) == HostInvite.Next.Drop, "never started by the deadline: drop");
    }
}
