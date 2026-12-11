using System.Collections.Concurrent;
using System.IO;
using System.Net;
using System.Security.Cryptography;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Core.Online.Lobby;

/// <summary>--friends-e2e &lt;http://127.0.0.1:port&gt;: friends (step 5) and the public lobby end to end against a local Worker
/// (`npm run dev` in tools/online-worker), with no game. Two launcher identities in their own config folders run the real
/// OnlineService, LiveFriendsTransport and FriendsService (on one pumped thread, as the UI thread would run them): register,
/// request, accept, both online, a hosting status whose code and password arrive decrypted, "Friends can see and join my
/// party" off hides the code, "Appear offline" hides the player, an invite arrives, a join expects the friend's key (a hello
/// of another key is not trusted; the friend's is), a guest of that party invites its own friend (a third identity) to the
/// host's party and that join pins the host's key from the invite, remove renews the remover's party secret, block stops requests. Lobby:
/// the host posts a row, the guest lists it, asks and gets the sealed code; a passworded row refuses a wrong password and
/// releases with the right one. Prints outcomes only (no codes, keys or addresses). Exit code 0 = all passed.</summary>
internal static class FriendsE2E
{
    private static int _failures;

    private static void Report(bool ok, string what)
    {
        Console.WriteLine((ok ? "ok:   " : "FAIL: ") + what);
        if (!ok) _failures++;
    }

    private static async Task<bool> Until(Func<bool> condition, int seconds)
    {
        var until = DateTime.UtcNow.AddSeconds(seconds);
        while (DateTime.UtcNow < until)
        {
            if (condition()) return true;
            await Task.Delay(100);
        }
        return condition();
    }

    /// <summary>One thread for the friends services and the test, as the launcher's UI thread is: the services' events are
    /// posted here.</summary>
    private sealed class Pump : SynchronizationContext
    {
        private readonly BlockingCollection<(SendOrPostCallback Callback, object? State)> _queue = new();

        public override void Post(SendOrPostCallback d, object? state)
        {
            try { _queue.Add((d, state)); }
            catch (InvalidOperationException) { }  // after the run: late events are dropped
        }

        public override void Send(SendOrPostCallback d, object? state) => throw new NotSupportedException();

        public static int Run(Func<Task<int>> body)
        {
            var pump = new Pump();
            var previous = Current;
            SetSynchronizationContext(pump);
            try
            {
                var task = body();
                task.ContinueWith(_ => pump._queue.CompleteAdding(), TaskScheduler.Default);
                foreach (var (callback, state) in pump._queue.GetConsumingEnumerable()) callback(state);
                return task.GetAwaiter().GetResult();
            }
            finally { SetSynchronizationContext(previous); }
        }
    }

    internal static int Run(string url) => Pump.Run(() => RunAsync(url));

    /// <summary>--friends-pair &lt;url&gt; &lt;config A&gt; &lt;name A&gt; &lt;config B&gt; &lt;name B&gt; [&lt;config C&gt; &lt;name C&gt;]: for windowed looks of two
    /// launchers: the identities in those config folders (as BB_LAUNCHER_CONFIG_DIR gives them) become friends on the local
    /// Worker; a third one, if given, leaves a pending request to A. Prints outcomes only.</summary>
    internal static int Pair(string[] args) => Pump.Run(() => PairAsync(args));

    private static async Task<int> PairAsync(string[] args)
    {
        var server = OnlineOptions.ParseServer(args[1], allowLocalHttp: true) ?? throw new ArgumentException("a local http server address is expected");
        var people = new List<(OnlineService Service, FriendsService Friends, LiveFriendsTransport Transport, string Name)>();
        try
        {
            for (var i = 2; i + 1 < args.Length; i += 2)
            {
                Directory.CreateDirectory(args[i]);
                var (primary, backup) = OnlineIdentity.Locations(args[i], true, args[i]);
                var service = new OnlineService(new OnlineOptions(server, true, false, args[i], primary, backup) { TestClientAddress = OnlineE2E.TestAddress() });
                service.Start();
                var transport = new LiveFriendsTransport(new OnlineFriendsLink(service));
                var friends = new FriendsService(transport);
                friends.Start();
                people.Add((service, friends, transport, args[i + 1]));
            }
            Report(await Until(() => people.All(p => p.Friends.Connected), 30), "identities registered and connected");
            var (a, b) = (people[0], people[1]);
            if (a.Friends.Find(b.Transport.OwnKeyId) == null)
            {
                Report((await a.Friends.AddAsync(b.Friends.OwnCode, a.Name)).Error == null, "A asks B");
                Report(await Until(() => b.Friends.Incoming.Any(r => r.KeyId == a.Transport.OwnKeyId), 15), "B sees the request");
                Report(await b.Friends.AcceptAsync(b.Friends.Incoming.First(r => r.KeyId == a.Transport.OwnKeyId), b.Name) == null, "B accepts");
            }
            if (people.Count > 2)
                Report((await people[2].Friends.AddAsync(a.Friends.OwnCode, people[2].Name)).Error == null, "C asks A");
            Report(await Until(() => a.Friends.Find(b.Transport.OwnKeyId) != null && b.Friends.Find(a.Transport.OwnKeyId) != null, 15), "A and B are friends");
        }
        catch (Exception e) { Report(false, "unexpected " + e.GetType().Name + ": " + e.Message); }
        finally
        {
            foreach (var p in people)
            {
                p.Friends.Dispose();
                await p.Service.DisposeAsync();
            }
        }
        return _failures == 0 ? 0 : 1;
    }

    private static async Task<int> RunAsync(string url)
    {
        var server = OnlineOptions.ParseServer(url, allowLocalHttp: true) ?? throw new ArgumentException("a local http server address is expected");
        var root = Path.Combine(Path.GetTempPath(), "nw-friends-e2e-" + Guid.NewGuid().ToString("N")[..8]);
        Directory.CreateDirectory(root);
        var services = new List<OnlineService>();
        var friends = new List<FriendsService>();
        var lobbies = new List<IDisposable>();
        var games = new List<OnlineE2E.FakeGame>();
        using var stop = new CancellationTokenSource();
        var writer = Task.Run(async () =>
        {
            while (!stop.IsCancellationRequested)
            {
                lock (games) foreach (var g in games) if (g.Role != "off") g.Write();
                try { await Task.Delay(1000, stop.Token); } catch (OperationCanceledException) { }
            }
        });
        try
        {
            var prefix = PartyDiscovery.BuildPrefix(Updater.ReleaseVersion());
            var build = prefix + "e2e";
            var a = OnlineE2E.Launcher(server, root, "alder");
            var b = OnlineE2E.Launcher(server, root, "birch");
            services.Add(a);
            services.Add(b);
            a.Start();
            b.Start();
            Report(await Until(() => a.Client?.Registered == true && b.Client?.Registered == true, 30), "two identities in their own config folders are registered");

            var ta = new LiveFriendsTransport(new OnlineFriendsLink(a));
            var tb = new LiveFriendsTransport(new OnlineFriendsLink(b));
            var fa = new FriendsService(ta);
            var fb = new FriendsService(tb);
            friends.Add(fa);
            friends.Add(fb);
            fa.Start();
            fb.Start();
            Report(await Until(() => fa.Connected && fb.Connected, 30), "both presence sockets are ready");
            OwnState Launcher(string name) => new(false, "", "", 1, 4, -1, build, "", "", PartyRoute.Direct, "", "", true, "", name);
            await fa.UpdateOwnAsync(Launcher("Alder"));
            await fb.UpdateOwnAsync(Launcher("Birch"));

            // ---- request, accept
            var (error, made) = await fa.AddAsync(fb.OwnCode, "Alder");
            Report(error == null && !made && fa.Outgoing.Any(o => o.KeyId == tb.OwnKeyId), "Alder's request to Birch's friend code is pending");
            Report(await Until(() => fb.Incoming.Any(r => r.KeyId == ta.OwnKeyId && r.Name == "Alder"), 15),
                "Birch sees the request (friends_changed), with the name from its sealed note");
            Report(await fb.AcceptAsync(fb.Incoming.First(r => r.KeyId == ta.OwnKeyId), "Birch") == null, "Birch accepts");
            Report(await Until(() => fa.Find(tb.OwnKeyId) is { Online: true, Name: "Birch" } && fb.Find(ta.OwnKeyId) is { Online: true, Name: "Alder" }, 20),
                "both see each other online, by name");

            // ---- a hosting status with the party code
            var code = PartyCodes.Encode(false, true, DemoLobbyTransport.RandomPublic(), GuestCodes.DefaultPort, RandomNumberGenerator.GetBytes(4));
            var hosting = new OwnState(true, "host", "Old Town", 1, 4, -1, build, "", "", PartyRoute.Direct, code, "hunter", true, "", "Birch");
            await fb.UpdateOwnAsync(hosting);
            // A password (user, 10 Dec): friends type it too, so the status carries only the lock.
            Report(await Until(() => fa.Find(tb.OwnKeyId)?.Status is { State: FriendState.Hosting, Locked: true, Code: "", Password: "" }, 15),
                "Birch's passworded party: the status arrives with the lock, no code and no password");
            var verdict = JoinGate.Decide(fa.Find(tb.OwnKeyId)?.Status, prefix);
            Report(verdict is { CanJoin: true, Code: null, Password: true }, "Join is offered and asks the password (through Birch's lobby row)");
            var openCode = PartyCodes.Encode(false, false, DemoLobbyTransport.RandomPublic(), GuestCodes.DefaultPort, RandomNumberGenerator.GetBytes(6));
            await fb.UpdateOwnAsync(hosting with { Code = openCode, Password = "" });
            Report(await Until(() => fa.Find(tb.OwnKeyId)?.Status is { State: FriendState.Hosting, Locked: false, Password: "" } s && s.Code == openCode, 15),
                "no password: the status carries the code");
            Report(JoinGate.Decide(fa.Find(tb.OwnKeyId)?.Status, prefix) is { CanJoin: true, Password: false } openVerdict && openVerdict.Code == openCode, "Join at once with the code");
            await fb.UpdateOwnAsync(hosting with { OpenToFriends = false });
            Report(await Until(() => fa.Find(tb.OwnKeyId)?.Status is { State: FriendState.Hosting, Code: "", Password: "", Locked: false }, 15),
                "VPN / LAN's \"Friends can see and join my party\" off: hosting without code or lock");
            await fb.UpdateOwnAsync(hosting);
            Report(await Until(() => fa.Find(tb.OwnKeyId)?.Status?.Locked == true, 15), "on again: the lock is back");

            // ---- appear offline
            await fb.SetHiddenAsync(true);
            Report(await Until(() => fa.Find(tb.OwnKeyId) is { Online: false }, 15), "Appear offline: Birch shows offline to Alder");
            await fb.SetHiddenAsync(false);
            Report(await Until(() => fa.Find(tb.OwnKeyId) is { Online: true, State: FriendState.Hosting }, 15), "back online: hosting again");

            // ---- a rename while offline: the friend's list holds the new name (a note from Birch), not the one from the accept
            await fb.SetHiddenAsync(true);
            Report(await Until(() => fa.Find(tb.OwnKeyId) is { Online: false }, 15), "Birch appears offline again");
            await fb.UpdateOwnAsync(Launcher("Birch-II"));
            var renamedAt = DateTime.UtcNow.AddSeconds(25);
            while (DateTime.UtcNow < renamedAt && fa.Find(tb.OwnKeyId)?.Name != "Birch-II") { await fa.RefreshAsync(); await Task.Delay(1500); }  // the list may be cached up to 10 s
            Report(fa.Find(tb.OwnKeyId) is { Online: false, Name: "Birch-II" },
                "Birch renamed while offline: Alder's offline row shows the new name (a new note, no status)");
            await fb.UpdateOwnAsync(Launcher("Birch"));
            await fb.SetHiddenAsync(false);
            Report(await Until(() => fa.Find(tb.OwnKeyId) is { Online: true, Name: "Birch" }, 15), "back online: the status's name");
            await fb.UpdateOwnAsync(hosting);

            // ---- an invite
            PendingInvite? invite = null;
            fa.InviteArrived += p => invite = p;
            var inviteError = await fb.InviteAsync(ta.OwnKeyId, OwnStatus.BuildInvite(hosting));
            Report(inviteError == null && await Until(() => invite != null, 15) && invite!.From == tb.OwnKeyId && invite.Invite.Party.Code == code &&
                   invite.Invite.Party.Password == "hunter", "Birch's invite reaches Alder with the code and the password");
            Report(JoinGate.Decide(invite?.Invite.Party, prefix) is { CanJoin: true, Password: false } invited && invited.Code == code,
                "the invite joins at once: its code, no password asked");

            // ---- a join from the friends list expects the friend's key as the host
            var hostGame = new OnlineE2E.FakeGame(root, "birch") { Role = "host", State = "hosting" };
            File.WriteAllText(Path.Combine(hostGame.UserDir, "party_code.txt"), "internet=" + code + "\nlan=\n");
            hostGame.Write();
            var guestGame = new OnlineE2E.FakeGame(root, "alder") { Role = "guest", State = "connecting", GuestCode = GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.4"), 40000) };
            guestGame.Write();
            lock (games) { games.Add(hostGame); games.Add(guestGame); }
            b.SetRun(new PartyRun("host", "", "hunter", 4, OnlineEnvelope.NowMs()));
            b.Update(new GameView(true, hostGame.UserDir));
            Report(await Until(() => b.HostState == HostHelloState.Live, 30), "Birch's launcher answers for its party code");
            OnlineService.ExpectHost(code, RandomNumberGenerator.GetBytes(16));
            a.SetRun(new PartyRun("join", code, "hunter", 4, OnlineEnvelope.NowMs()));
            a.Update(new GameView(true, guestGame.UserDir));
            Report(await Until(() => a.GuestState == GuestJoinState.WrongHost, 30), "a join that expects another friend's key: the hello is not trusted");
            await Task.Delay(2500);
            Report(hostGame.TakeCommand() == null && a.Guest?.Posts == 0, "nothing is sent to a host that is not the friend");
            OnlineService.ExpectHost(code, FriendCrypto.KeyIdOf(tb.OwnKeyId));
            a.SetRun(new PartyRun("join", code, "hunter", 4, OnlineEnvelope.NowMs()));
            (string Action, string Name)? command = null;
            Report(await Until(() => (command = hostGame.TakeCommand()) != null, 30) && command?.Action == "add_guest_code" && command?.Name == guestGame.GuestCode,
                "a join that expects Birch's key: the connection code reaches Birch's game");

            // ---- a guest's invite (user, 11 Dec 2026): Alder, in Birch's party, invites Dogwood (Alder's friend, not Birch's) to
            //      Birch's party; Dogwood's join pins Birch's key, which Alder's invite names (Alder's own join pinned it)
            var d = OnlineE2E.Launcher(server, root, "dogwood");
            services.Add(d);
            d.Start();
            Report(await Until(() => d.Client?.Registered == true, 30), "guest invite: a third identity (Alder's friend, not Birch's) is registered");
            var td = new LiveFriendsTransport(new OnlineFriendsLink(d));
            var fd = new FriendsService(td);
            friends.Add(fd);
            fd.Start();
            Report(await Until(() => fd.Connected, 30), "guest invite: its presence socket is ready");
            await fd.UpdateOwnAsync(Launcher("Dogwood"));
            Report((await fd.AddAsync(fa.OwnCode, "Dogwood")).Error == null && await Until(() => fa.Incoming.Any(r => r.KeyId == td.OwnKeyId), 15) &&
                   await fa.AcceptAsync(fa.Incoming.First(r => r.KeyId == td.OwnKeyId), "Alder") == null, "guest invite: Dogwood and Alder become friends");
            Report(await Until(() => fa.Find(td.OwnKeyId) is { Online: true } && fd.Find(ta.OwnKeyId) is { Online: true }, 20) && fd.Find(tb.OwnKeyId) == null,
                "guest invite: Alder and Dogwood see each other online; Dogwood and Birch are no friends");
            guestGame.State = "joined";
            guestGame.Write();
            var guestParty = a.GuestParty;
            Report(guestParty is { Mailbox: true } gp && gp.HostKey == tb.OwnKeyId, "guest invite: Alder's join pinned Birch's key, so Alder can vouch for it");
            var offer = GuestInvites.Offer(new InviteInputs(true, "join", "guest", "joined", false, "join", guestParty));
            Report(offer.Way == InviteWay.Guest && offer.For(fa.Find(td.OwnKeyId)!) && !offer.For(fa.Find(tb.OwnKeyId)!),
                "guest invite: Alder's Invite is offered for Dogwood, not for Birch (the host)");
            PendingInvite? viaGuest = null;
            fd.InviteArrived += p => viaGuest = p;
            var guestInvite = guestParty == null ? null : GuestInvites.Build(guestParty with { HostName = "Birch" }, SeamlessSession.Read(guestGame.UserDir), build, "");
            var sent = guestInvite == null ? "no party" : await fa.InviteAsync(td.OwnKeyId, guestInvite);
            Report(sent == null && await Until(() => viaGuest != null, 15) && viaGuest!.From == ta.OwnKeyId && viaGuest.ViaGuest && viaGuest.HostKeyId == tb.OwnKeyId &&
                   viaGuest.HostName == "Birch" && viaGuest.Invite.Party.Code == code && viaGuest.Invite.Party.Password == "hunter",
                "guest invite: Alder's invite reaches Dogwood with Birch's party (code, password) and Birch's key");
            Report(JoinGate.Decide(viaGuest?.Invite.Party, prefix) is { CanJoin: true, Password: false }, "guest invite: it joins at once, no password asked");
            var thirdGame = new OnlineE2E.FakeGame(root, "dogwood") { Role = "guest", State = "connecting", GuestCode = GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.8.8"), 40001) };
            thirdGame.Write();
            lock (games) games.Add(thirdGame);
            // pinning the inviter instead (what a launcher without guest invites does): Alder's launcher does not answer Birch's mailbox
            OnlineService.ExpectHost(code, FriendCrypto.KeyIdOf(ta.OwnKeyId));
            d.SetRun(new PartyRun("join", code, "hunter", 4, OnlineEnvelope.NowMs()));
            d.Update(new GameView(true, thirdGame.UserDir));
            Report(await Until(() => d.GuestState == GuestJoinState.WrongHost, 30) && d.Guest?.Posts == 0,
                "guest invite: a join pinning the inviting guest's key is refused by the hello and sends nothing");
            OnlineService.ExpectHost(code, FriendCrypto.KeyIdOf(viaGuest?.HostKeyId));
            d.SetRun(new PartyRun("join", code, "hunter", 4, OnlineEnvelope.NowMs()));
            Report(await Until(() => hostGame.TakeCommand() is { Action: "add_guest_code" } t && t.Name == thirdGame.GuestCode, 30),
                "guest invite: the invite's host key (Birch's) pinned: Dogwood's connection code reaches Birch's game");
            thirdGame.Role = "off";
            d.Update(new GameView(false, thirdGame.UserDir));
            OnlineService.ExpectHost(null, null);
            hostGame.Role = guestGame.Role = "off";
            a.Update(new GameView(false, guestGame.UserDir));
            b.Update(new GameView(false, hostGame.UserDir));
            Report(await Until(() => a.Guest == null && b.HostState == null, 10), "the sessions end with the games");

            // ---- the public lobby
            var la = new OnlineLobbyTransport(a);
            var lb = new OnlineLobbyTransport(b);
            lobbies.Add(la);
            lobbies.Add(lb);
            la.Start();
            lb.Start();
            Report(await Until(() => la.Connected && lb.Connected, 15), "lobby: both transports ride the presence sockets");
            // The Hub keeps rows in memory, which an idle object loses (hibernation after ~10 s quiet, PROTOCOL 3.1 resync), and
            // the cached list can hold the Hub quiet for 10 s: a signed call every 3 s keeps it awake while the lobby is tested
            // here; what a quiet Hub does is checked at the end of this part.
            using var awake = new CancellationTokenSource();
            var keepAwake = Task.Run(async () =>
            {
                while (!awake.IsCancellationRequested)
                {
                    await a.Client!.SignedAsync("/v1/friends/list", new System.Text.Json.Nodes.JsonObject(), CancellationToken.None, LiveFriendsTransport.ListAnswerMax);
                    try { await Task.Delay(3000, awake.Token); } catch (OperationCanceledException) { }
                }
            });
            var host = new LobbyHost(lb, b.Identity!);
            var guest = new LobbyGuest(la, a.Identity!);
            lobbies.Add(host);
            lobbies.Add(guest);
            var open = new LobbyOffer(LobbyRoute.Internet, PartyCodes.Encode(false, false, DemoLobbyTransport.RandomPublic(), GuestCodes.DefaultPort,
                RandomNumberGenerator.GetBytes(6)), "", null, 1, 4, build, "", "Birch", new[] { 1, 2, 3, 5 }, 0x0101, 3, 1);
            await host.UpdateAsync(open);
            // The Worker's list may be up to 10 s old (PROTOCOL 2.3): fetched again until the row shows.
            async Task<LobbyRow?> Listed(byte[]? rowId)
            {
                for (var until = DateTime.UtcNow.AddSeconds(30); rowId != null && DateTime.UtcNow < until; await Task.Delay(1000))
                {
                    var body = await la.FetchListAsync(CancellationToken.None);
                    if (LobbyRows.ParseList(body)?.Rows.FirstOrDefault(r => OnlineCrypto.Same(r.RowId, rowId)) is { } found) return found;
                }
                return null;
            }
            var row = await Listed(host.RowId);
            Report(row != null && host.RowError == null && !row.Password && row.Name == "Birch", "lobby: Birch's row is posted and Alder lists it");
            if (row != null)
            {
                var result = await guest.RequestAsync(row, "");
                Report(result.Release?.Code == open.Code, "lobby: Alder asks and gets the sealed party code");
            }
            var locked = open with
            {
                Code = PartyCodes.Encode(false, true, DemoLobbyTransport.RandomPublic(), GuestCodes.DefaultPort, RandomNumberGenerator.GetBytes(4)),
                Password = "lantern",
            };
            await host.UpdateAsync(locked);
            var row2 = await Listed(host.RowId);
            Report(row2 is { Password: true } && row != null && !OnlineCrypto.Same(row2.RowId, row.RowId), "lobby: the passworded party is a new row with its gate");
            if (row2 != null)
            {
                var wrong = await guest.RequestAsync(row2, "not it");
                Report(wrong.Release == null && wrong.Refusal == LobbyRefusal.WrongPassword && host.WrongAnswers == 1, "lobby: a wrong password is refused");
                var right = await guest.RequestAsync(row2, "lantern");
                Report(right.Release is { Password: "lantern" } r && r.Code == locked.Code, "lobby: the right password releases the code and password");
            }
            // A friend's passworded party (friends column Join): the friend's own row, found by its key id, and the same gate.
            // Alder is Birch's friend, so the wrong / right password asks above are already a friend's; one more right one here
            // (the Worker lets one address ask one host 4 times an hour: ASKS_PER_SRC_HOST_HOUR).
            var rows = LobbyRows.ParseList(await la.FetchListAsync(CancellationToken.None))?.Rows ?? new List<LobbyRow>();
            var friendRow = LobbyList.OfHost(rows, FriendCrypto.KeyIdOf(tb.OwnKeyId));
            Report(friendRow is { Password: true } && row2 != null && OnlineCrypto.Same(friendRow.RowId, row2.RowId), "friend join: Birch's row is found by Birch's friend key");
            if (friendRow != null)
            {
                var right = await guest.RequestAsync(friendRow, "lantern");
                Report(right.Release is { Password: "lantern" } r && r.Code == locked.Code && OnlineCrypto.Same(friendRow.Host, FriendCrypto.KeyIdOf(tb.OwnKeyId)!),
                    "friend join: through that row the password joins (a wrong one was refused above), pinned to Birch's key");
            }
            // A stranger (no friend of Birch) meets the same gate.
            var c = OnlineE2E.Launcher(server, root, "cedar");
            services.Add(c);
            c.Start();
            Report(await Until(() => c.Client?.Registered == true, 30), "a stranger's identity is registered");
            var lc = new OnlineLobbyTransport(c);
            lobbies.Add(lc);
            lc.Start();
            Report(await Until(() => lc.Connected, 15), "the stranger's lobby transport is ready");
            var stranger = new LobbyGuest(lc, c.Identity!);
            lobbies.Add(stranger);
            if (row2 != null)
            {
                var none = await stranger.RequestAsync(row2, "");
                Report(none.Release == null, "a stranger without the password gets no code");
                var right = await stranger.RequestAsync(row2, "lantern");
                Report(right.Release is { } r && r.Code == locked.Code, "a stranger with the password joins");
            }
            await host.UpdateAsync(open);
            awake.Cancel();
            await keepAwake;
            var quietRow = host.RowId;
            Report(await Listed(quietRow) != null, "lobby: the open row again");
            // A quiet Hub: nothing reaches it for 20 s (the list's 10 s cache included), then the list is fetched once.
            await Task.Delay(20_000);
            var quiet = LobbyRows.ParseList(await la.FetchListAsync(CancellationToken.None))?.Rows.Any(r => quietRow != null && OnlineCrypto.Same(r.RowId, quietRow));
            Console.WriteLine(quiet == true ? "info: a row survives 20 s of a quiet Hub"
                : "info (Worker finding): after 20 s with no traffic the Hub lost its rows; the host posts again on resync, but this list came back without it");
            await host.UpdateAsync(null);
            Report(!host.Listed, "lobby: the row is removed when hosting stops");

            // ---- remove renews the remover's party secret; block stops requests
            var renewed = 0;
            var secretFile = Path.Combine(guestGame.UserDir, "party_secret.txt");
            var before = File.Exists(secretFile) ? File.ReadAllText(secretFile) : "";
            fa.SecretRenewalNeeded += () => { renewed++; a.NewPartyCode(guestGame.UserDir, gameRunning: false, password: false); };
            Report(await fa.RemoveAsync(tb.OwnKeyId) == null && renewed == 1 && File.Exists(secretFile) && File.ReadAllText(secretFile) != before,
                "remove: the remover's party secret is renewed");
            Report(await Until(() => fb.Find(ta.OwnKeyId) == null && fa.Find(tb.OwnKeyId) == null, 15), "remove: both lists drop the friendship");
            Report(await fb.BlockAsync(ta.OwnKeyId) == null && await Until(() => fb.Blocked.Contains(ta.OwnKeyId), 10), "Birch blocks Alder");
            var (again, _) = await fa.AddAsync(fb.OwnCode, "Alder");
            await Task.Delay(3000);
            await fb.RefreshAsync();
            Report(again == null && fb.Incoming.Count == 0, "block: Alder's new request never reaches Birch (the Worker answers as if pending)");
        }
        catch (Exception e)
        {
            Report(false, "unexpected " + e.GetType().Name + ": " + e.Message);
        }
        finally
        {
            stop.Cancel();
            await writer;
            foreach (var l in lobbies) l.Dispose();
            foreach (var f in friends) f.Dispose();
            foreach (var s in services) await s.DisposeAsync();
            try { Directory.Delete(root, true); } catch (IOException) { }
        }
        Console.WriteLine(_failures == 0 ? "friends-e2e passed" : $"friends-e2e failed ({_failures})");
        return _failures == 0 ? 0 : 1;
    }
}
