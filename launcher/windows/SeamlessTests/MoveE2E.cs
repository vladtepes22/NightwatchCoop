using System.IO;
using System.Net;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Core.Online.Move;

/// <summary>--move-e2e &lt;http://127.0.0.1:port&gt;: piece F end to end against a local Worker (`npm run dev` in
/// tools/online-worker), with no game and no VPN. Three launcher identities (host, member, failed guest) run the real
/// OnlineService and PartyMoves in their own config folders; fake games write party_status.json / party_code.txt /
/// party_requests.json into temp user folders and read party_command.json as the game does; the VPN and the game starts are
/// fakes (IMoveActions). Path: the guest's title "yes" -> its join request -> the host's in-game question -> "yes" -> the
/// member's question -> "yes" -> both close cleanly, the VPN "connects", the guests restart on their code files, the host
/// restarts hosting on a tunnel code -> the host-signed VPN code reaches the guest's and the member's code files. The
/// guest's restarted game waits on its title (the engine's 60 s, scaled to 6 s here), then plays alone and re-sends its
/// request until the host answers; the host's yes then reaches it in the world: "join now?" in game, its YES a clean close and the restart
/// into the join. Keep playing: the waiting game plays alone and is not quit. Also: a move signed by another key is dropped
/// at the member; come along; F2 rows 11 (a member's "drops" yes: it keeps playing until the host's yes, then is asked to
/// join) and 10 (another member's "peer_lost" signal naming the member nobody hears) bundled into one host question, the
/// reporter asked as a member, no network mark while members play in the host's world; friends-review T1 (the title is told
/// the host is live; a stale code gets "isn't hosting", no request) and S2 (a code holder the host's game never got a code
/// from is not heard; a guest the host said NO to is muted). Prints outcomes only (no codes, keys or addresses).</summary>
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
        /// <summary>The player's answer to "join now?" (kind moved).</summary>
        public volatile string MovedAnswer = "yes";
        /// <summary>A host's party as its game lists it: the address each connected member's link comes from (review S1).</summary>
        public readonly List<string> MemberAddrs = new();
        public readonly List<JsonObject> Commands = new();
        /// <summary>The engine's code-file wait (party_runtime.cpp guest_code / code_wait_alone), its seconds times this.</summary>
        public double WaitScale = 1.0;
        private string _codeFile = "", _aloneId = "";
        private DateTime? _waitUntil;
        public volatile bool TookCode;
        public volatile int AloneReports;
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

        /// <summary>Takes party_command.json as the game does (claimed, numbered, acked). "Join now?" (kind moved) is answered
        /// at once (<see cref="MovedAnswer"/>).</summary>
        public void Take()
        {
            List<JsonObject> taken;
            lock (_commands) taken = _commands.Poll();
            foreach (var o in taken)
            {
                lock (Commands) Commands.Add(o);
                if ((string?)o["action"] == "ask" && (string?)o["kind"] == "moved") Answer((string)o["id"]!, "moved", MovedAnswer);
            }
        }

        /// <summary>A restart on a code file: waits as the engine does (BB_PARTY_CODE_WAIT, scaled).</summary>
        public void WaitForCode(IReadOnlyDictionary<string, string> env)
        {
            _codeFile = env["BB_PARTY_CODE_FILE"];
            _aloneId = env["BB_PARTY_CODE_ALONE"];
            TookCode = false;
            _waitUntil = DateTime.UtcNow.AddSeconds(int.Parse(env["BB_PARTY_CODE_WAIT"]) * WaitScale);
        }

        public void StopWaiting() => _waitUntil = null;

        /// <summary>The engine's loop over the code file: a code -> the join; "alone" or the wait over -> plays alone and says so.</summary>
        public void Wait()
        {
            if (_waitUntil is not { } until) return;
            var text = "";
            try { text = File.Exists(_codeFile) ? File.ReadAllText(_codeFile) : ""; }
            catch (IOException) { }
            if (text.StartsWith("internet=", StringComparison.Ordinal))
            {
                _waitUntil = null;
                TookCode = true;
                State = "joined";
                return;
            }
            if (text.StartsWith("alone", StringComparison.Ordinal) || DateTime.UtcNow >= until)
            {
                _waitUntil = null;
                AloneReports++;
                State = "starting";
                Answer(_aloneId, "code_wait", "closed");
            }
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

        /// <summary>A connection signal, as the game writes it (F2 row 10: "peer_lost").</summary>
        public void Signal(string id, string kind, string to = "") =>
            Add(to.Length > 0 ? new JsonObject { ["id"] = id, ["type"] = "signal", ["kind"] = kind, ["to"] = to } : new JsonObject { ["id"] = id, ["type"] = "signal", ["kind"] = kind });

        private void Add(JsonObject item)
        {
            _requests.Add(item);
            var file = new JsonObject { ["v"] = 1, ["seq"] = ++_seq, ["items"] = new JsonArray(_requests.Select(r => (JsonNode)r.DeepClone()).ToArray()) };
            var path = Path.Combine(UserDir, "party_requests.json");
            File.WriteAllText(path + ".tmp", file.ToJsonString());
            File.Move(path + ".tmp", path, true);
        }
    }

    /// <summary>The window's side, faked: the game closes and starts by flags, the VPN "connects" at once.</summary>
    private sealed class FakeActions : IMoveActions
    {
        private readonly FakeGame _game;
        private readonly string _name;
        private readonly string? _tunnelCode;
        public OnlineService Service = null!;
        public readonly List<string> Steps = new();
        public string CodeFile = "";

        public readonly List<IReadOnlyDictionary<string, string>> Starts = new();

        public FakeActions(FakeGame game, string name, string? tunnelCode = null)
        {
            _game = game;
            _name = name;
            _tunnelCode = tunnelCode;
        }

        private void Step(string what)
        {
            lock (Steps) Steps.Add(what);
        }

        public bool Did(string what)
        {
            lock (Steps) return Steps.Contains(what);
        }

        public int Count(string what)
        {
            lock (Steps) return Steps.Count(s => s == what);
        }

        public bool VpnInstalled => false;
        public string OwnName => _name;

        public Task CloseGameAsync(string userDir)
        {
            Step("close");
            _game.Running = false;
            _game.StopWaiting();
            _game.Role = "off";
            Service.Update(new GameView(false, _game.UserDir));
            return Task.CompletedTask;
        }

        public async Task<VpnOutcome> ConnectVpnAsync()
        {
            Step("vpn");
            await Task.Delay(300);
            return new VpnOutcome(true, "");
        }

        public Task<bool> StartGuestAsync(string joinCode, string password, IReadOnlyDictionary<string, string> restart)
        {
            Step("start-guest");
            CodeFile = restart["BB_PARTY_CODE_FILE"];
            lock (Starts) Starts.Add(restart);
            var env = new Dictionary<string, string>(restart);
            env["BB_PARTY"] = "join";
            env["BB_PARTY_PASSWORD"] = password;
            Service.SetRun(PartyRun.From(env.ToDictionary(e => e.Key, e => (string?)e.Value)));
            _game.Role = "guest";
            _game.State = "connecting";
            _game.WaitForCode(restart);
            _game.Running = true;
            _game.Write();
            Service.Update(new GameView(true, _game.UserDir));
            return Task.FromResult(true);
        }

        public IReadOnlyDictionary<string, string>? LastStart()
        {
            lock (Starts) return Starts.LastOrDefault();
        }

        public Task<bool> StartHostAsync()
        {
            Step("start-host");
            File.WriteAllText(Path.Combine(_game.UserDir, "party_code.txt"), "internet=" + _tunnelCode + "\nlan=\n");
            Service.SetRun(new PartyRun("host", "", "", 4, OnlineEnvelope.NowMs()));
            _game.Role = "host";
            _game.State = "hosting";
            _game.Running = true;
            _game.Write();
            Service.Update(new GameView(true, _game.UserDir));
            return Task.FromResult(true);
        }

        /// <summary>The host key the last come-along join expects (review S4).</summary>
        public byte[]? JoinKey;

        public Task JoinPartyAsync(string hostName, FriendStatus party, byte[]? hostKeyId)
        {
            JoinKey = hostKeyId;
            Step("join-party");
            return Task.CompletedTask;
        }

        public void Notice(Notice notice, string text, bool final) => Step("notice:" + notice.Kind);
        public void NoteFailedHost(byte[] hostKeyId) => Step("note-host");
        public void MarkNetworkFailed() => Step("mark-network");
        public void ClearNetworkMark() => Step("clear-mark");
    }

    private static (OnlineService Service, FakeActions Actions) Launcher(Uri server, string root, string name, FakeGame game, string? tunnelCode = null)
    {
        var config = Path.Combine(root, name, "config");
        Directory.CreateDirectory(config);
        var (primary, backup) = OnlineIdentity.Locations(config, true, root);
        var actions = new FakeActions(game, name[..1].ToUpperInvariant() + name[1..], tunnelCode);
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
                        g.Wait();
                    }
                tick++;
                try { await Task.Delay(300, stop.Token); } catch (OperationCanceledException) { }
            }
        });
        var saved = (PartyMoves.FetchEvery, PartyMoves.FetchEveryAlone, MailboxGuest.FetchEvery, FollowFlow.AloneRepostMs, HostMoveFlow.QuietMs);
        PartyMoves.FetchEvery = PartyMoves.FetchEveryAlone = TimeSpan.FromSeconds(2);
        FollowFlow.AloneRepostMs = 3_000;  // 30 s in the launcher
        HostMoveFlow.QuietMs = 5_000;      // 10 minutes in the launcher
        try
        {
            using var probe = new OnlineClient(server, OnlineIdentity.New());
            Report(await probe.SupportsAsync(CancellationToken.None) == true, "the Worker answers protocol version 1");

            // ---- the host: a public party code (never contacted), its game hosting
            var partyCode = PartyCodes.Encode(false, false, new byte[] { 8, 8, 8, 8 }, 9307, PartyCodes.FitSecret(null, false));
            var tunnelCode = PartyCodes.Encode(false, false, new byte[] { 10, 8, 1, 9 }, 9307, PartyCodes.FitSecret(null, false));
            var hostGame = new FakeGame(root, "host") { Role = "host", State = "hosting", Running = true };
            File.WriteAllText(Path.Combine(hostGame.UserDir, "party_code.txt"), "internet=" + partyCode + "\nlan=\n");
            hostGame.Write();
            lock (games) games.Add(hostGame);
            var (host, hostActs) = Launcher(server, root, "host", hostGame, tunnelCode);
            services.Add(host);
            host.SetRun(new PartyRun("host", "", "", 4, OnlineEnvelope.NowMs()));
            host.Update(new GameView(true, hostGame.UserDir));
            host.Start();
            Report(await Until(() => host.HostState == HostHelloState.Live, 30), "host: the hello is live");

            // ---- the member: joined, so the host knows its tag and key J
            var memberGame = new FakeGame(root, "member") { Role = "guest", State = "connecting", Running = true, GuestCode = GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.4"), 40000) };
            memberGame.Write();
            lock (games) games.Add(memberGame);
            var (member, memberActs) = Launcher(server, root, "member", memberGame);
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

            // ---- a forged move (another key) at the member's tag: dropped, never asked
            var box = host.Host!.Box;
            var (_, memberJ) = member.Guest!.JoinKeyCopy();
            var attacker = OnlineIdentity.New();
            using (var forger = new OnlineClient(server, attacker))
            {
                var forged = PartyMessages.PartyBlob(box, attacker, memberJ, new PartyMessage(PartyMessageType.Move, new byte[16], "Mallory"), forger.NowMs);
                var put = await forger.PostAsync("/v1/mbox/put", new JsonObject
                {
                    ["mbox"] = B64u.Encode(box.Id), ["to"] = B64u.Encode(OnlineCrypto.Tag(memberJ)), ["blob"] = B64u.Encode(forged),
                }, CancellationToken.None);
                Report(put.Ok && await Until(() => member.Moves?.Refused.GetValueOrDefault(PartyRefusal.Signature) >= 1, 20) && memberGame.Asks("move_member") == 0,
                    "member: a move signed by another key is dropped and never asked");
            }

            // ---- S2: a code holder the host's game never got a guest code from asks for a move: not heard
            using (var holder = new OnlineClient(server, OnlineIdentity.New()))
            {
                var (_, strangerJ) = P256.Current.NewKeyPair();
                var hello = member.Guest!.Hello!;
                var request = PartyMessages.ToHostBlob(box, hello.SessPub, ToHostType.Join, new byte[16], "Mallory", strangerJ, holder.NowMs);
                var put = await holder.PostAsync("/v1/mbox/put", new JsonObject
                {
                    ["mbox"] = B64u.Encode(box.Id), ["to"] = "host", ["blob"] = B64u.Encode(request), ["slot"] = B64u.Encode(new byte[16]),
                }, CancellationToken.None);
                await Task.Delay(4000);
                Report(put.Ok && hostGame.Asks("move_host") == 0 && host.Moves?.HostFlow?.Waiting == 0,
                    "S2: a code holder whose guest code never reached the host's game is not asked about");
            }

            // ---- T1: a stale code (nobody hosts it): no live host for the title, its yes asks nobody ("isn't hosting")
            var staleCode = PartyCodes.Encode(false, false, new byte[] { 8, 8, 8, 11 }, 9310, PartyCodes.FitSecret(null, false));
            var staleGame = new FakeGame(root, "stale") { Role = "guest", State = "connecting", Running = true, GuestCode = GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.9"), 40009) };
            staleGame.Write();
            lock (games) games.Add(staleGame);
            var (stale, staleActs) = Launcher(server, root, "stale", staleGame);
            services.Add(stale);
            const string staleId = "5555666677778888";
            stale.SetRun(new PartyRun("join", staleCode, "", 4, OnlineEnvelope.NowMs()) { JoinId = staleId, HostName = "Old" });
            stale.Update(new GameView(true, staleGame.UserDir));
            stale.Start();
            await Task.Delay(5000);
            Report(stale.Guest?.Hello == null && staleGame.HostWords().Count == 0, "T1: a stale code: the title is never told the host is live (it says \"isn't hosting\")");
            staleGame.Answer(staleId, "unreachable", "yes");
            Report(await Until(() => staleActs.Did("notice:HostNotHosting"), 10) && !staleActs.Did("close") && !staleActs.Did("note-host") &&
                   stale.Moves?.Follow == null, "T1: a yes there asks nobody, closes nothing: \"<host> isn't hosting right now\"");
            // its mailbox polling would eat the shared address's request budget (all launchers here are 127.0.0.1)
            staleGame.Running = false;
            services.Remove(stale);
            await stale.DisposeAsync();

            // ---- Keep playing: a guest's request, the host says no; the guest's waiting game plays alone (not quit)
            var staying = new FakeGame(root, "staying") { Role = "guest", State = "connecting", Running = true, GuestCode = GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.6"), 40002) };
            staying.Write();
            lock (games) games.Add(staying);
            var (stayer, stayerActs) = Launcher(server, root, "staying", staying);
            services.Add(stayer);
            const string stayId = "1111222233334444";
            stayer.SetRun(new PartyRun("join", partyCode, "", 4, OnlineEnvelope.NowMs()) { JoinId = stayId, HostName = "Host" });
            stayer.Update(new GameView(true, staying.UserDir));
            stayer.Start();
            Report(await Until(() => stayer.Guest?.Hello != null, 30), "guest 2: the host's hello is live");
            Report(await Until(() => staying.HostWords() is [true], 10), "T1: the title is told the host is live (online_host, once)");
            var stayerTag = stayer.Guest!.Tag;  // its request goes under this session's join key
            await Task.Delay(1500);
            staying.Answer(stayId, "unreachable", "yes");
            Report(await Until(() => hostGame.Asks("move_host") == 1 && stayerActs.Did("start-guest"), 30), "guest 2: its request became the host's question; it waits on its code file");
            var first = stayerActs.LastStart()!;
            Report(first["BB_PARTY_CODE_WAIT"] == "60" && first["BB_PARTY_LOGIN_WAIT"] == "90" && first["BB_PARTY_AUTOCONTINUE"] == "1" &&
                   first["BB_PARTY_CODE_ALONE"] == stayer.Moves?.Follow?.WaitId, "guest 2: the restart waits 60 s on the title, then plays alone (its id)");
            hostGame.Answer((string)hostGame.Ask("move_host")!["id"]!, "move_host", "no");
            Report(await Until(() => stayerActs.Did("notice:HostStaying") && staying.AloneReports == 1, 20),
                "guest 2: Keep playing -> \"<host> is staying on this connection\", the title goes on alone (the code file said alone)");
            Report(stayerActs.Count("close") == 1 && staying.Running && File.ReadAllText(stayerActs.CodeFile) == MoveEnv.AloneFileText &&
                   stayer.Moves?.Follow?.Phase == FollowPhase.Stayed, "guest 2: its game is not quit; the request stopped");
            var stayerPosts = stayer.Moves!.Follow!.Posts;
            Report(!hostActs.Did("notice:HostMoving") && host.Moves?.HostFlow?.Phase == HostPhase.Idle, "host: no -> nothing moves");
            Report(host.Moves!.HostFlow!.Muted(stayerTag, host.Client!.NowMs), "S2: the guest the host said NO to is muted");

            // ---- the guest: its join fails; the title asks; the player says yes
            var guestGame = new FakeGame(root, "guest") { Role = "guest", State = "connecting", Running = true, GuestCode = GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.5"), 40001), WaitScale = 0.1 };
            guestGame.Write();
            lock (games) games.Add(guestGame);
            var (guest, guestActs) = Launcher(server, root, "guest", guestGame);
            services.Add(guest);
            const string joinId = "0123456789abcdef";
            guest.SetRun(new PartyRun("join", partyCode, "", 4, OnlineEnvelope.NowMs()) { JoinId = joinId, HostName = "Host" });
            guest.Update(new GameView(true, guestGame.UserDir));
            guest.Start();
            Report(await Until(() => guest.GuestState == GuestJoinState.Sent && guest.Guest?.Hello != null, 30), "guest: the host's hello is live (a move can be asked for)");
            await Task.Delay(1500);
            guestGame.Answer(joinId, "unreachable", "yes");
            Report(await Until(() => guestActs.Did("close") && guestActs.Did("note-host"), 15), "guest: title yes -> its game closes cleanly, the host is noted for the network mark");
            Report(await Until(() => guestActs.Did("start-guest"), 15), "guest: the VPN connects and the game restarts on its code file");
            Report(await Until(() => guest.Moves?.Follow?.Phase == FollowPhase.Alone && guestGame.AloneReports == 1, 20),
                "guest: no answer during the title's wait (60 s, scaled to 6 s) -> it plays alone, the request still open");
            var alonePosts = guest.Moves!.Follow!.Posts;
            Report(await Until(() => guest.Moves!.Follow!.Posts >= alonePosts + 2, 15), "guest: re-sends its request while playing alone (every 30 s, 3 s here)");

            // ---- the host is asked in game, bundled; says yes
            Report(await Until(() => hostGame.Asks("move_host") == 2, 45), "host: the in-game question was written (move_host; 30 s after the last one)");
            Report(host.Moves?.HostFlow?.Waiting == 1 && guest.Moves!.Follow!.Posts > alonePosts + 1, "host: the re-sent request is one request (asked once, bundled once)");
            var hostAsk = hostGame.Ask("move_host")!;
            Report((string?)hostAsk["who"] == "Guest" && (bool?)hostAsk["install"] == true, "host: the question names the guest and says the VPN is installed first");
            hostGame.Answer((string)hostAsk["id"]!, "move_host", "yes");
            Report(await Until(() => hostActs.Did("notice:HostMoving"), 15) && !hostActs.Did("mark-network"),
                "host: yes -> the members are asked; no network mark (its member plays in its world over the Internet, T5)");
            Report(await Until(() => guestActs.Did("notice:Moving"), 20), "guest: hears that the host said yes");
            Report(await Until(() => guestGame.Ask("moved") is { } moved && (string?)moved["who"] == "Host", 15),
                "guest: playing alone, it is asked in game \"Host is moving the party to the Nightwatch VPN. Join now?\" (YES: it does)");
            var acceptedPosts = guest.Moves!.Follow!.Posts;

            // ---- the member is asked in its game; says yes
            Report(await Until(() => memberGame.Ask("move_member") != null, 20), "member: the host-signed move became the in-game question (move_member)");
            var memberAsk = memberGame.Ask("move_member")!;
            Report((string?)memberAsk["who"] == "Host" && memberGame.Asks("move_member") == 1, "member: asked once, naming the host");
            memberGame.Answer((string)memberAsk["id"]!, "move_member", "yes");
            Report(await Until(() => memberActs.Did("close") && memberActs.Did("start-guest"), 20), "member: yes -> closes cleanly, VPN, restarts on its code file");

            // ---- the host follows its members' answers, moves, hosts on the tunnel
            Report(await Until(() => hostActs.Did("close") && hostActs.Did("vpn") && hostActs.Did("start-host"), 30), "host: closes cleanly, VPN, hosts again on the VPN route");
            Report(host.Moves?.HostFlow?.Phase == HostPhase.Hosting || await Until(() => host.Moves?.HostFlow?.Phase == HostPhase.Hosting, 15), "host: hosting on the tunnel address");

            // ---- the VPN code reaches both
            var expected = MoveEnv.CodeFileText(GuestCodes.DecodeParty(tunnelCode)!.Code);
            string Read(string? file)
            {
                try { return file is { Length: > 0 } && File.Exists(file) ? File.ReadAllText(file) : ""; }
                catch (IOException) { return ""; }  // the launcher is replacing it right now
            }
            Report(await Until(() => guestActs.Count("close") == 2 && guestActs.Count("start-guest") == 2, 30),
                "guest: its YES closes its game cleanly and starts it again, waiting for the code");
            Report(await Until(() => Read(guestActs.CodeFile) == expected, 30), "guest: the host-signed VPN code is in its code file");
            Report(await Until(() => guest.Moves?.Follow?.Phase == FollowPhase.Joined, 30), "guest: joined with the code");
            Report(await Until(() => guestGame.TookCode, 10) && guestActs.LastStart()!["BB_PARTY_CODE_WAIT"] == "600",
                "guest: the restarted game took the code from its file with no input");
            Report(guest.Moves!.Follow!.Posts == acceptedPosts, "guest: no re-sends after the host's yes");
            Report(stayer.Moves!.Follow!.Posts == stayerPosts, "guest 2: no re-sends after Keep playing");
            Report(await Until(() => Read(memberActs.CodeFile) == expected, 30), "member: the host-signed VPN code is in its code file");
            // the launcher is "joined" when the code is in the file; the waiting game takes it at its next look
            Report(await Until(() => member.Moves?.Follow?.Phase == FollowPhase.Joined && memberGame.TookCode, 10), "member: joined (the code went to its waiting game)");
            Report(guestActs.Did("notice:CodeArrived") && memberActs.Did("notice:CodeArrived"), "both are told the party is on the VPN");
            Report(hostGame.Running && host.Moves?.HostFlow?.Moving == true, "host: still serving the code (posted again every 30 s)");
            Report(!guestActs.Did("notice:VpnFailed") && !hostActs.Did("notice:VpnFailed") && !memberActs.Did("notice:VpnFailed"), "no VPN failure anywhere");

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
                T = OnlineEnvelope.NowMs(), State = FriendState.Hosting, Name = "Target", Players = 1, Max = 4, Route = PartyRoute.Direct,
                Code = PartyCodes.Encode(false, false, new byte[] { 1, 1, 1, 1 }, 9307, PartyCodes.FitSecret(null, false)), Password = "",
            };
            var targetKey = OnlineIdentity.New().KeyId;
            var asked = await bringer.Moves!.BringGuestsAsync("Target", target, targetKey);
            Report(asked == 1, "come along: the host asks its one guest (the new party has seats)");
            Report(await Until(() => comeGame.Ask("come_along") != null, 20), "come along: the member is asked in game (come_along)");
            var come = comeGame.Ask("come_along")!;
            Report((string?)come["who"] == "Bringer" && (string?)come["target"] == "Target" && (bool?)come["install"] == false, "come along: names both hosts; a direct party needs no VPN");
            comeGame.Answer((string)come["id"]!, "come_along", "yes");
            Report(await Until(() => comerActs.Did("close") && comerActs.Did("join-party"), 20), "come along: yes -> closes cleanly, then joins the new party");
            Report(comerActs.JoinKey is { } pinned && pinned.AsSpan().SequenceEqual(targetKey), "come along: the join expects the target host's key (review S4)");
            await Task.Delay(2000);
            Report(fakeGame.Ask("come_along") == null && !fakerActs.Did("join-party"), "fake member: no come-along with the new party's code and password");

            // ---- F2 rows 11 and 10 inside a party: two members of a third host; one's game says the connection keeps dropping
            // (its own question, yes), the other's game says a party member is heard on no path (no question there)
            var thirdCode = PartyCodes.Encode(false, false, new byte[] { 8, 8, 8, 10 }, 9309, PartyCodes.FitSecret(null, false));
            var thirdGame = new FakeGame(root, "third") { Role = "host", State = "hosting", Running = true, Reach = "cone", Members = new[] { "Dropper", "Reporter", "Cara" } };
            File.WriteAllText(Path.Combine(thirdGame.UserDir, "party_code.txt"), "internet=" + thirdCode + "\nlan=\n");
            thirdGame.Write();
            lock (games) games.Add(thirdGame);
            var (third, thirdActs) = Launcher(server, root, "third", thirdGame, tunnelCode);
            services.Add(third);
            third.SetRun(new PartyRun("host", "", "", 4, OnlineEnvelope.NowMs()));
            third.Update(new GameView(true, thirdGame.UserDir));
            third.Start();
            Report(await Until(() => third.HostState == HostHelloState.Live, 30), "rows 10 / 11: the third host's hello is live");
            async Task<(OnlineService, FakeActions, FakeGame)> Member(string name, byte last)
            {
                var g = new FakeGame(root, name) { Role = "guest", State = "connecting", Running = true, GuestCode = GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.5." + last), 40010 + last) };
                g.Write();
                lock (games) games.Add(g);
                var (svc, acts) = Launcher(server, root, name, g);
                services.Add(svc);
                svc.SetRun(new PartyRun("join", thirdCode, "", 4, OnlineEnvelope.NowMs()) { JoinId = AskIds.New(), HostName = "Third" });
                svc.Update(new GameView(true, g.UserDir));
                svc.Start();
                await Until(() => svc.GuestState == GuestJoinState.Sent && svc.Guest?.Hello != null, 30);
                g.State = "joined";
                g.Write();
                lock (thirdGame.MemberAddrs) thirdGame.MemberAddrs.Add("8.8.5." + last);
                thirdGame.Write();
                return (svc, acts, g);
            }
            var (dropper, dropActs, dropGame) = await Member("dropper", 1);
            var (lostSvc, lostActs, lostGame) = await Member("reporter", 2);
            Report(await Until(() => third.Host?.Members().Count == 2, 30), "rows 10 / 11: the host knows both members");
            await Task.Delay(1500);
            Report(await Until(() => thirdActs.Did("clear-mark"), 10), "T5: a host over the Internet with members in its world: the network mark goes");
            lostGame.Signal(AskIds.New(), "peer_lost", "Cara");
            lostGame.Signal(AskIds.New(), "peer_lost", "Cara");  // a second signal in the same run is not sent again
            Report(await Until(() => thirdGame.Asks("move_host") == 1, 20) && (string?)thirdGame.Ask("move_host")!["who"] == "Cara",
                "row 10: the report became the host's question, naming the member nobody hears (not the reporter)");
            await Task.Delay(1500);
            dropGame.Answer(AskIds.New(), "drops", "yes");
            Report(await Until(() => dropActs.Did("note-host") && dropper.Moves?.Follow is { FromWorld: true, Phase: FollowPhase.Alone }, 15) && !dropActs.Did("close"),
                "row 11: yes in game -> its request goes out, it keeps playing (no close before the host's yes)");
            Report(await Until(() => third.Moves?.HostFlow?.Waiting == 2, 20), "row 11: its request joined the open question");
            await Task.Delay(2000);
            Report(lostGame.Asks("move_member") == 0 && !lostActs.Did("close") && !dropActs.Did("close"), "rows 10 / 11: nobody asked yet, both keep playing");
            thirdGame.Answer((string)thirdGame.Ask("move_host")!["id"]!, "move_host", "yes");
            Report(await Until(() => thirdActs.Did("notice:HostMoving"), 15), "rows 10 / 11: the host said yes, the party moves");
            Report(!thirdActs.Did("mark-network"), "T5: members play in the host's world: no network mark");
            Report(await Until(() => lostGame.Ask("move_member") != null, 20) && lostGame.Asks("move_member") == 1,
                "row 10: the reporting member gets the host's move on its own join key and is asked once (move_member)");
            Report(await Until(() => dropActs.Did("notice:Moving") && dropGame.Ask("moved") != null, 20), "row 11: the guest that asked hears the host said yes and is asked to join");
            Report(await Until(() => dropActs.Did("close") && dropActs.Did("vpn") && dropActs.Did("start-guest"), 20), "row 11: its YES: clean close, VPN, restart into the join");
            Report(third.Moves?.HostFlow is { Moving: true } && thirdGame.Asks("move_host") == 1, "rows 10 / 11: one question at the host for both");
            _ = lostSvc;
        }
        catch (Exception e)
        {
            Report(false, "unexpected " + e.GetType().Name + ": " + e.Message);
        }
        finally
        {
            (PartyMoves.FetchEvery, PartyMoves.FetchEveryAlone, MailboxGuest.FetchEvery, FollowFlow.AloneRepostMs, HostMoveFlow.QuietMs) = saved;
            stop.Cancel();
            await loop;
            foreach (var s in services) await s.DisposeAsync();
            try { Directory.Delete(root, true); } catch (IOException) { }
        }
        Console.WriteLine($"move-e2e {(_failures == 0 ? "passed" : $"failed ({_failures})")} in {(DateTime.UtcNow - started).TotalSeconds:0} s");
        return _failures == 0 ? 0 : 1;
    }
}
