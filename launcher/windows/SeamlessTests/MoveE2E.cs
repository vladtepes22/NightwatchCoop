using System.IO;
using System.Net;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Core.Online.Move;

/// <summary>--move-e2e &lt;http://127.0.0.1:port&gt;: come along (friends.md D) and a failed join's title word (friends-review
/// T1) end to end against a local Worker (`npm run dev` in tools/online-worker), with no game. Launcher identities run the
/// real OnlineService and PartyMoves in their own config folders; fake games write party_status.json / party_code.txt /
/// party_requests.json into temp user folders and read party_command.json as the game does; the game's close and join are
/// fakes (IMoveActions). Path: a host and its member (review S1: a member only by the host's game's word); a stale code
/// is never told live; a joining guest's title is told the host is live once; another host accepts an invite and its
/// member is asked in game, closes cleanly and joins the new party expecting the target host's key (review S4), while a
/// code holder the host's game does not have gets nothing. Prints outcomes only (no codes, keys or addresses).</summary>
internal static class MoveE2E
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

    /// <summary>One launcher's fake game: its user folder, the status it writes every second, the commands it took.</summary>
    private sealed class FakeGame
    {
        public readonly string UserDir;
        public volatile bool Running;
        public volatile string Role = "off", State = "off", GuestCode = "", Network = "", Reach = "";
        /// <summary>The members party_status.json lists (name, connected and in the world).</summary>
        public volatile string[] Members = Array.Empty<string>();
        /// <summary>A host's party as its game lists it: the address each connected member's link comes from (review S1).</summary>
        public readonly List<string> MemberAddrs = new();
        public readonly List<JsonObject> Commands = new();
        private int _seq;
        private readonly List<JsonObject> _requests = new();

        private readonly GameCommandFake _commands;

        public FakeGame(string root, string name)
        {
            UserDir = Path.Combine(root, name, "user");
            Directory.CreateDirectory(UserDir);
            _commands = new GameCommandFake(UserDir);
        }

        private readonly object _writeLock = new();

        /// <summary>Writes party_status.json as the game does (temp file, then a replace). The test thread and the fake games'
        /// loop both call it: one writer at a time (two on one temp file threw and the loop's throw stopped every fake game),
        /// and a replace refused while the launcher reads the file is skipped like the game skips it (the next write, at
        /// most a second later, carries the same state).</summary>
        public void Write()
        {
            var status = new JsonObject
            {
                ["role"] = Role, ["state"] = State, ["detail"] = "", ["network"] = Network, ["event"] = "", ["alert"] = "",
                ["guest_code"] = GuestCode, ["reach"] = Reach, ["members"] = MembersJson(),
            };
            lock (_commands) _commands.Ack(status);
            var path = Path.Combine(UserDir, "party_status.json");
            lock (_writeLock)
            {
                try
                {
                    File.WriteAllText(path + ".tmp", status.ToJsonString());
                    File.Move(path + ".tmp", path, true);
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
            }
        }

        /// <summary>The members party_status.json lists: one per address in <see cref="MemberAddrs"/> (S1), then the named ones
        /// of <see cref="Members"/> (connected, in the world, no address).</summary>
        private JsonArray MembersJson()
        {
            var list = new JsonArray();
            lock (MemberAddrs)
                foreach (var addr in MemberAddrs)
                    list.Add(new JsonObject { ["name"] = "M", ["connected"] = true, ["in_world"] = true, ["local"] = false, ["ping_ms"] = 30, ["area"] = "", ["addr"] = addr });
            foreach (var n in Members)
                list.Add(new JsonObject { ["name"] = n, ["connected"] = true, ["in_world"] = true, ["local"] = false, ["ping_ms"] = 40, ["area"] = "", ["addr"] = "" });
            return list;
        }

        /// <summary>Takes party_command.json as the game does (claimed, numbered, acked).</summary>
        public void Take()
        {
            List<JsonObject> taken;
            lock (_commands) taken = _commands.Poll();
            lock (Commands) Commands.AddRange(taken);
        }

        public JsonObject? Ask(string kind)
        {
            lock (Commands) return Commands.LastOrDefault(c => (string?)c["action"] == "ask" && (string?)c["kind"] == kind);
        }

        public int Asks(string kind)
        {
            lock (Commands) return Commands.Count(c => (string?)c["action"] == "ask" && (string?)c["kind"] == kind);
        }

        /// <summary>The launcher's word on this join's host (friends-review T1): the "online_host" commands' live values.</summary>
        public List<bool> HostWords()
        {
            lock (Commands) return Commands.Where(c => (string?)c["action"] == "online_host").Select(c => (bool)c["live"]!).ToList();
        }

        /// <summary>The player's answer, written as the game writes party_requests.json.</summary>
        public void Answer(string id, string kind, string answer) =>
            Add(new JsonObject { ["id"] = id, ["type"] = "answer", ["kind"] = kind, ["answer"] = answer });

        private void Add(JsonObject item)
        {
            _requests.Add(item);
            var file = new JsonObject { ["v"] = 1, ["seq"] = ++_seq, ["items"] = new JsonArray(_requests.Select(r => (JsonNode)r.DeepClone()).ToArray()) };
            var path = Path.Combine(UserDir, "party_requests.json");
            File.WriteAllText(path + ".tmp", file.ToJsonString());
            File.Move(path + ".tmp", path, true);
        }
    }

    /// <summary>The window's side, faked: the game closes by a flag, the join is noted.</summary>
    private sealed class FakeActions : IMoveActions
    {
        private readonly FakeGame _game;
        private readonly string _name;
        public OnlineService Service = null!;
        private readonly List<string> _steps = new();

        public FakeActions(FakeGame game, string name)
        {
            _game = game;
            _name = name;
        }

        private void Step(string what)
        {
            lock (_steps) _steps.Add(what);
        }

        public bool Did(string what)
        {
            lock (_steps) return _steps.Contains(what);
        }

        public string OwnName => _name;

        public Task CloseGameAsync(string userDir)
        {
            Step("close");
            _game.Running = false;
            _game.Role = "off";
            Service.Update(new GameView(false, _game.UserDir));
            return Task.CompletedTask;
        }

        /// <summary>The host key the last come-along join expects (review S4).</summary>
        public byte[]? JoinKey;

        public Task JoinPartyAsync(string hostName, FriendStatus party, byte[]? hostKeyId)
        {
            JoinKey = hostKeyId;
            Step("join-party");
            return Task.CompletedTask;
        }

        public void Notice(Notice notice, string text) => Step("notice:" + notice.Kind);
    }

    private static (OnlineService Service, FakeActions Actions) Launcher(Uri server, string root, string name, FakeGame game)
    {
        var config = Path.Combine(root, name, "config");
        Directory.CreateDirectory(config);
        var (primary, backup) = OnlineIdentity.Locations(config, true, root);
        var actions = new FakeActions(game, name[..1].ToUpperInvariant() + name[1..]);
        var service = new OnlineService(new OnlineOptions(server, true, false, config, primary, backup) { TestClientAddress = OnlineE2E.TestAddress() })
            { MoveActions = actions };
        actions.Service = service;
        return (service, actions);
    }

    internal static async Task<int> Run(string url)
    {
        var server = OnlineOptions.ParseServer(url, allowLocalHttp: true) ?? throw new ArgumentException("a local http server address is expected");
        var root = Path.Combine(Path.GetTempPath(), "nw-move-e2e-" + Guid.NewGuid().ToString("N")[..8]);
        Directory.CreateDirectory(root);
        var games = new List<FakeGame>();
        var services = new List<OnlineService>();
        using var stop = new CancellationTokenSource();
        var started = DateTime.UtcNow;
        // the fake games: status every second, commands taken every 300 ms
        var loop = Task.Run(async () =>
        {
            var tick = 0;
            while (!stop.IsCancellationRequested)
            {
                lock (games)
                    foreach (var g in games)
                    {
                        if (!g.Running) continue;
                        if (tick % 3 == 0) g.Write();
                        g.Take();
                    }
                tick++;
                try { await Task.Delay(300, stop.Token); } catch (OperationCanceledException) { }
            }
        });
        try
        {
            using var probe = new OnlineClient(server, OnlineIdentity.New());
            Report(await probe.SupportsAsync(CancellationToken.None) == true, "the Worker answers protocol version 1");

            // ---- the host: a public party code (never contacted), its game hosting
            var partyCode = PartyCodes.Encode(false, false, new byte[] { 8, 8, 8, 8 }, 9307, PartyCodes.FitSecret(null, false));
            var hostGame = new FakeGame(root, "host") { Role = "host", State = "hosting", Running = true };
            File.WriteAllText(Path.Combine(hostGame.UserDir, "party_code.txt"), "internet=" + partyCode + "\nlan=\n");
            hostGame.Write();
            lock (games) games.Add(hostGame);
            var (host, _) = Launcher(server, root, "host", hostGame);
            services.Add(host);
            host.SetRun(new PartyRun("host", "", "", 4, OnlineEnvelope.NowMs()));
            host.Update(new GameView(true, hostGame.UserDir));
            host.Start();
            Report(await Until(() => host.HostState == HostHelloState.Live, 30), "host: the hello is live");

            // ---- the member: joined, so the host knows its tag and key J
            var memberGame = new FakeGame(root, "member") { Role = "guest", State = "connecting", Running = true, GuestCode = GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.4"), 40000) };
            memberGame.Write();
            lock (games) games.Add(memberGame);
            var (member, _) = Launcher(server, root, "member", memberGame);
            services.Add(member);
            member.SetRun(new PartyRun("join", partyCode, "", 4, OnlineEnvelope.NowMs()));
            member.Update(new GameView(true, memberGame.UserDir));
            member.Start();
            Report(await Until(() => member.GuestState == GuestJoinState.Sent, 30), "member: its code reached the host");
            memberGame.State = "joined";
            memberGame.Network = "Connected over UDP (the host's NAT let us in or punched towards us). Your NAT is fine.";
            memberGame.Write();
            await Task.Delay(2000);
            Report(host.Host?.Members().Count == 0, "host: a guest that says it is in is no member until the host's game has it (review S1)");
            lock (hostGame.MemberAddrs) hostGame.MemberAddrs.Add("8.8.4.4");
            hostGame.Write();
            Report(await Until(() => host.Host?.Members().Count == 1, 30), "host: the member is known with its key J");

            // ---- T1: a stale code (nobody hosts it): no live host for the title, its yes asks nobody ("isn't hosting")
            var staleCode = PartyCodes.Encode(false, false, new byte[] { 8, 8, 8, 11 }, 9310, PartyCodes.FitSecret(null, false));
            var staleGame = new FakeGame(root, "stale") { Role = "guest", State = "connecting", Running = true, GuestCode = GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.9"), 40009) };
            staleGame.Write();
            lock (games) games.Add(staleGame);
            var (stale, _) = Launcher(server, root, "stale", staleGame);
            services.Add(stale);
            const string staleId = "5555666677778888";
            stale.SetRun(new PartyRun("join", staleCode, "", 4, OnlineEnvelope.NowMs()) { JoinId = staleId, HostName = "Old" });
            stale.Update(new GameView(true, staleGame.UserDir));
            stale.Start();
            await Task.Delay(5000);
            Report(stale.Guest?.Hello == null && staleGame.HostWords().Count == 0, "T1: a stale code: the title is never told the host is live (it says \"isn't hosting\")");
            // its mailbox polling would eat the shared address's request budget (all launchers here are 127.0.0.1)
            staleGame.Running = false;
            services.Remove(stale);
            await stale.DisposeAsync();

            // ---- T1: a guest joining a live host: its title is told so, once
            var joining = new FakeGame(root, "joining") { Role = "guest", State = "connecting", Running = true, GuestCode = GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.6"), 40002) };
            joining.Write();
            lock (games) games.Add(joining);
            var (joiner, _) = Launcher(server, root, "joining", joining);
            services.Add(joiner);
            joiner.SetRun(new PartyRun("join", partyCode, "", 4, OnlineEnvelope.NowMs()) { JoinId = "1111222233334444", HostName = "Host" });
            joiner.Update(new GameView(true, joining.UserDir));
            joiner.Start();
            Report(await Until(() => joiner.Guest?.Hello != null, 30), "guest: the host's hello is live");
            Report(await Until(() => joining.HostWords() is [true], 10), "T1: the title is told the host is live (online_host, once)");
            joining.Running = false;
            services.Remove(joiner);
            await joiner.DisposeAsync();

            // ---- come along: another host with a member accepts an invite; the member is asked and joins the new party
            var otherCode = PartyCodes.Encode(false, false, new byte[] { 8, 8, 8, 9 }, 9308, PartyCodes.FitSecret(null, false));
            var bringGame = new FakeGame(root, "bringer") { Role = "host", State = "hosting", Running = true };
            File.WriteAllText(Path.Combine(bringGame.UserDir, "party_code.txt"), "internet=" + otherCode + "\nlan=\n");
            bringGame.Write();
            lock (games) games.Add(bringGame);
            var (bringer, _) = Launcher(server, root, "bringer", bringGame);
            services.Add(bringer);
            bringer.SetRun(new PartyRun("host", "", "", 4, OnlineEnvelope.NowMs()));
            bringer.Update(new GameView(true, bringGame.UserDir));
            bringer.Start();
            var comeGame = new FakeGame(root, "comer") { Role = "guest", State = "connecting", Running = true, GuestCode = GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.7"), 40003) };
            comeGame.Write();
            lock (games) games.Add(comeGame);
            var (comer, comerActs) = Launcher(server, root, "comer", comeGame);
            services.Add(comer);
            comer.SetRun(new PartyRun("join", otherCode, "", 4, OnlineEnvelope.NowMs()));
            comer.Update(new GameView(true, comeGame.UserDir));
            comer.Start();
            Report(await Until(() => comer.GuestState == GuestJoinState.Sent, 30), "come along: the member's code reached its host");
            comeGame.State = "joined";
            comeGame.Write();
            lock (bringGame.MemberAddrs) bringGame.MemberAddrs.Add("8.8.4.7");
            bringGame.Write();
            Report(await Until(() => bringer.Host?.Members().Count == 1, 30), "come along: its host knows the member");
            // a code holder whose own game says it is in, but the host's game does not have it: nothing member-only (review S1)
            var fakeGame = new FakeGame(root, "faker") { Role = "guest", State = "connecting", Running = true, GuestCode = GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.8"), 40004) };
            fakeGame.Write();
            lock (games) games.Add(fakeGame);
            var (faker, fakerActs) = Launcher(server, root, "faker", fakeGame);
            services.Add(faker);
            faker.SetRun(new PartyRun("join", otherCode, "", 4, OnlineEnvelope.NowMs()));
            faker.Update(new GameView(true, fakeGame.UserDir));
            faker.Start();
            Report(await Until(() => faker.GuestState == GuestJoinState.Sent, 30), "fake member: its code reached the host");
            fakeGame.State = "joined";
            fakeGame.Write();
            Report(await Until(() => faker.Guest?.Posts >= 2, 20) && bringer.Host?.Members().Count == 1,
                "fake member: it posted as a member, the host still counts only the member its game has");
            var target = new FriendStatus
            {
                T = OnlineEnvelope.NowMs(), State = FriendState.Hosting, Name = "Target", Players = 1, Max = 4,
                Code = PartyCodes.Encode(false, false, new byte[] { 1, 1, 1, 1 }, 9307, PartyCodes.FitSecret(null, false)), Password = "",
            };
            var targetKey = OnlineIdentity.New().KeyId;
            var asked = await bringer.Moves!.BringGuestsAsync("Target", target, targetKey);
            Report(asked == 1, "come along: the host asks its one guest (the new party has seats)");
            Report(await Until(() => comeGame.Ask("come_along") != null, 20), "come along: the member is asked in game (come_along)");
            var come = comeGame.Ask("come_along")!;
            Report((string?)come["who"] == "Bringer" && (string?)come["target"] == "Target" && come["install"] == null, "come along: names both hosts");
            comeGame.Answer((string)come["id"]!, "come_along", "yes");
            Report(await Until(() => comerActs.Did("close") && comerActs.Did("join-party"), 20), "come along: yes -> closes cleanly, then joins the new party");
            Report(comerActs.JoinKey is { } pinned && pinned.AsSpan().SequenceEqual(targetKey), "come along: the join expects the target host's key (review S4)");
            await Task.Delay(2000);
            Report(fakeGame.Ask("come_along") == null && !fakerActs.Did("join-party"), "fake member: no come-along with the new party's code and password");
        }
        catch (Exception e)
        {
            Report(false, "unexpected " + e.GetType().Name + ": " + e.Message);
        }
        finally
        {
            stop.Cancel();
            await loop;
            foreach (var s in services) await s.DisposeAsync();
            try { Directory.Delete(root, true); } catch (IOException) { }
        }
        Console.WriteLine($"move-e2e {(_failures == 0 ? "passed" : $"failed ({_failures})")} in {(DateTime.UtcNow - started).TotalSeconds:0} s");
        return _failures == 0 ? 0 : 1;
    }
}
