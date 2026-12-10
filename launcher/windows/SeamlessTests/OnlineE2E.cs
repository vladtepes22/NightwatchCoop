using System.IO;
using System.Net;
using System.Net.Http;
using System.Net.Http.Headers;
using System.Security.Cryptography;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;

/// <summary>--online-e2e &lt;http://127.0.0.1:port&gt;: step 3 end to end against a local Worker (`npm run dev` in
/// tools/online-worker), with no game. Launcher identities in their own config folders (as separate BB_LAUNCHER_CONFIG_DIR
/// folders would give) run the real OnlineService: a fake "game" writes party_status.json / party_code.txt into temp user
/// folders and reads party_command.json the way the game does. Checks: the host's hello goes live; a guest whose pin names
/// another host is held back until trusted; the guest's sealed code reaches the host's party_command.json (add_guest_code)
/// with no paste; forged, wrong-kind, private-address and replayed blobs are refused; a member's code reaches a later guest
/// as a relay candidate (add_relay_code); a second identity on the same code gets slot_taken; the join statistics count the
/// direct join (with NW_STATS_TOKEN set; the statistics are private). Prints outcomes only (no codes, keys or addresses). Exit code 0 = all passed.</summary>
internal static class OnlineE2E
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

    /// <summary>The fake game of one launcher: its user folder and the status it writes every second.</summary>
    internal sealed class FakeGame
    {
        public readonly string UserDir;
        public volatile string Role = "off", State = "off", GuestCode = "", Network = "";
        /// <summary>A host's party as its game lists it: the address each connected member's link comes from (review S1).</summary>
        public readonly List<string> MemberAddrs = new();

        private readonly GameCommandFake _commands;
        private readonly Queue<(string Action, string Name)> _taken = new();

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
                ["guest_code"] = GuestCode, ["reach"] = "", ["members"] = Members(),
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

        private JsonArray Members()
        {
            var list = new JsonArray();
            lock (MemberAddrs)
                foreach (var addr in MemberAddrs)
                    list.Add(new JsonObject { ["name"] = "M", ["connected"] = true, ["in_world"] = true, ["local"] = false, ["ping_ms"] = 30, ["area"] = "", ["addr"] = addr });
            return list;
        }

        /// <summary>The next command the game takes from party_command.json (claimed, numbered, acked as the game does):
        /// (action, name) or null.</summary>
        public (string Action, string Name)? TakeCommand()
        {
            lock (_commands)
            {
                if (_taken.Count == 0)
                    foreach (var o in _commands.Poll()) _taken.Enqueue(((string)o["action"]!, (string?)o["name"] ?? ""));
                return _taken.Count > 0 ? _taken.Dequeue() : null;
            }
        }
    }

    private static int _addresses;

    /// <summary>Each test launcher its own client address (198.18.0.0/15, benchmarking) at a local Worker started with NW_DEV=1:
    /// real players call from their own addresses, and one shared address put every launcher of a test under one per-address
    /// budget (60 unsigned calls a minute), whose 429s dropped host-signed messages. Without NW_DEV=1 the Worker ignores it.</summary>
    internal static string TestAddress()
    {
        var n = Interlocked.Increment(ref _addresses);
        return $"198.18.{n / 250}.{n % 250 + 1}";
    }

    internal static OnlineService Launcher(Uri server, string root, string name)
    {
        var config = Path.Combine(root, name, "config");
        Directory.CreateDirectory(config);
        var (primary, backup) = OnlineIdentity.Locations(config, true, root);
        return new OnlineService(new OnlineOptions(server, true, false, config, primary, backup) { TestClientAddress = TestAddress() });
    }

    internal static async Task<int> Run(string url)
    {
        var server = OnlineOptions.ParseServer(url, allowLocalHttp: true) ?? throw new ArgumentException("a local http server address is expected");
        var root = Path.Combine(Path.GetTempPath(), "nw-online-e2e-" + Guid.NewGuid().ToString("N")[..8]);
        Directory.CreateDirectory(root);
        var games = new List<FakeGame>();
        var services = new List<OnlineService>();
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
            using var probe = new OnlineClient(server, OnlineIdentity.New());
            Report(await probe.SupportsAsync(CancellationToken.None) == true, "the Worker answers protocol version 1");

            // ---- the host: a public party code (never contacted: there is no game behind it)
            var secret = PartyCodes.FitSecret(null, false);
            var partyCode = PartyCodes.Encode(false, false, new byte[] { 8, 8, 8, 8 }, 9307, secret);
            var party = GuestCodes.DecodeParty(partyCode)!;
            var box = MailboxKeys.From(party, "");
            var hostGame = new FakeGame(root, "host") { Role = "host", State = "hosting" };
            File.WriteAllText(Path.Combine(hostGame.UserDir, "party_code.txt"), "internet=" + partyCode + "\nlan=\n");
            hostGame.Write();
            lock (games) games.Add(hostGame);
            var host = Launcher(server, root, "host");
            services.Add(host);
            host.SetRun(new PartyRun("host", "", "", 4, OnlineEnvelope.NowMs()));
            host.Update(new GameView(true, hostGame.UserDir));
            host.Start();
            Report(await Until(() => host.HostState == HostHelloState.Live, 30), "host: the signed hello is live on the mailbox socket");
            Report(host.Client?.Registered == true && File.Exists(Path.Combine(root, "host", "config", "online-registered.txt")), "host: registered once and remembered");

            // ---- guest A: its pin names another host, so nothing is sent until the player trusts the new one
            var guestA = Launcher(server, root, "guestA");
            services.Add(guestA);
            new HostPins(Path.Combine(root, "guestA", "config", "online-pins.json")).Set(box.Id, RandomNumberGenerator.GetBytes(16));
            var gameA = new FakeGame(root, "guestA") { Role = "guest", State = "connecting", GuestCode = GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.4"), 40000) };
            gameA.Write();
            lock (games) games.Add(gameA);
            guestA.SetRun(new PartyRun("join", partyCode, "", 4, OnlineEnvelope.NowMs()));
            guestA.Update(new GameView(true, gameA.UserDir));
            guestA.Start();
            Report(await Until(() => guestA.GuestState == GuestJoinState.HostChanged, 30), "guest A: a host identity other than the pinned one is reported");
            await Task.Delay(3000);
            Report(hostGame.TakeCommand() == null && guestA.Guest?.Posts == 0, "guest A: nothing sent to an untrusted host");
            guestA.TrustHost();
            (string Action, string Name)? command = null;
            Report(await Until(() => (command = hostGame.TakeCommand()) != null, 30) && command?.Action == "add_guest_code" && command?.Name == gameA.GuestCode,
                "host: guest A's sealed code arrived and was written as add_guest_code (no paste)");
            Report(await Until(() => guestA.GuestState == GuestJoinState.Sent, 10), "guest A: state Sent");

            // ---- blobs the host must refuse
            var mailbox = host.Host!;
            using var attacker = new OnlineClient(server, OnlineIdentity.New());
            var fetched = await attacker.PostAsync("/v1/mbox/fetch", new JsonObject { ["mbox"] = B64u.Encode(box.Id), ["tag"] = B64u.Encode(new byte[16]) }, CancellationToken.None);
            var helloBlob = fetched.Ok ? ServerFrames.FetchHello(fetched.Body!, out _, out _) : null;
            var hello = helloBlob is { } hb ? MailboxCrypto.OpenHello(box, hb.OwnerPub, hb.Blob, new ReplayGuard(), attacker.NowMs) : null;
            Report(hello != null && OnlineCrypto.Same(hello.KeyId, host.Identity!.KeyId), "a code holder sees the host's signed hello");
            var (_, joinPub) = P256.Current.NewKeyPair();
            async Task<bool> Put(byte[] blob) => (await attacker.PostAsync("/v1/mbox/put",
                new JsonObject { ["mbox"] = B64u.Encode(box.Id), ["to"] = "host", ["blob"] = B64u.Encode(blob) }, CancellationToken.None)).Ok;
            int Refused(BlobRefusal why) => mailbox.Refused.TryGetValue(why, out var n) ? n : 0;
            byte[] Sealed(string code, AeadKind kind) => MailboxCrypto.Outer(box, OnlineCrypto.Seal(hello!.SessPub, kind, box.Id, new byte[16],
                OnlineEnvelope.Wrap(new JsonObject { ["guest_code"] = code, ["j"] = B64u.Encode(joinPub) }, attacker.NowMs)));
            var handedBefore = mailbox.Handed;
            Report(await Put(RandomNumberGenerator.GetBytes(300)) && await Until(() => Refused(BlobRefusal.Outer) >= 1, 10), "host: a forged blob is refused");
            if (hello != null)
            {
                Report(await Put(Sealed(GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.4"), 40010), AeadKind.RelayCandidates)) &&
                       await Until(() => Refused(BlobRefusal.NotSealedToUs) >= 1, 10), "host: a wrong-kind blob is refused");
                Report(await Put(Sealed(GuestCodes.EncodeGuest4(IPAddress.Parse("192.168.1.20"), 40011), AeadKind.GuestCode)) &&
                       await Put(Sealed(GuestCodes.EncodeGuest4(IPAddress.Parse("203.0.113.7"), 40012), AeadKind.GuestCode)) &&
                       await Until(() => Refused(BlobRefusal.Code) >= 2, 10), "host: private- and documentation-address guest codes are refused");
                var valid = Sealed(GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.4"), 40013), AeadKind.GuestCode);
                Report(await Put(valid) && await Put(valid) && await Until(() => Refused(BlobRefusal.Replay) >= 1, 10) &&
                       await Until(() => mailbox.Handed == handedBefore + 1, 10), "host: a replayed blob is refused (the first copy counted once)");
                await Until(() => hostGame.TakeCommand() != null, 5);
            }
            await Task.Delay(1500);
            Report(hostGame.TakeCommand() == null && mailbox.Handed == handedBefore + 1, "host: nothing refused reached party_command.json");

            // ---- review T4: a sealed code with a lone surrogate or a key twice is refused on its own; the mailbox stays up
            if (hello != null)
            {
                var jsonBefore = Refused(BlobRefusal.Json);
                byte[] Raw(string plain) => MailboxCrypto.Outer(box, OnlineCrypto.Seal(hello.SessPub, AeadKind.GuestCode, box.Id, new byte[16], System.Text.Encoding.UTF8.GetBytes(plain)));
                var id = B64u.Encode(RandomNumberGenerator.GetBytes(16));
                Report(await Put(Raw($"{{\"t\":{attacker.NowMs},\"id\":\"{id}\",\"guest_code\":\"\\ud800\",\"j\":\"{B64u.Encode(joinPub)}\"}}")) &&
                       await Put(Raw($"{{\"t\":{attacker.NowMs},\"id\":\"{id}\",\"id\":\"{id}\",\"guest_code\":\"x\",\"j\":\"{B64u.Encode(joinPub)}\"}}")) &&
                       await Until(() => Refused(BlobRefusal.Json) >= jsonBefore + 2, 10), "host: a lone surrogate and a key twice are refused (review T4)");
                var after = Sealed(GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.4"), 40014), AeadKind.GuestCode);
                Report(await Put(after) && await Until(() => mailbox.Handed == handedBefore + 2, 10) && host.HostState == HostHelloState.Live,
                    "host: the mailbox still takes codes after them and is still live");
                await Until(() => hostGame.TakeCommand() != null, 5);
            }

            // ---- guest A is in: a member (relay candidate) and a direct join for the statistics
            gameA.State = "joined";
            gameA.Network = "Connected over UDP (the host's NAT let us in or punched towards us). Your NAT is fine.";
            gameA.Write();
            Report(await Until(() => guestA.LastOutcome == JoinOutcome.Direct, 15), "guest A: the join is counted as direct");
            Report(await Until(() => guestA.Guest?.Posts >= 2, 15), "guest A: posts its code once more as a member");
            Report(mailbox.Members().Count == 0, "host: guest A's own word makes it no member (review S1)");
            lock (hostGame.MemberAddrs) hostGame.MemberAddrs.Add("8.8.4.4");
            hostGame.Write();
            var tagA = B64u.Encode(guestA.Guest!.Tag);
            Report(await Until(() => mailbox.Members().Count == 1, 10) && B64u.Encode(mailbox.Members()[0].Tag) == tagA, "host: guest A is a member once the host's game has it");

            // ---- review S1: code holders that say "member" get nothing member-only
            if (hello != null)
            {
                byte[] Fake(string code, byte[] j) => MailboxCrypto.Outer(box, OnlineCrypto.Seal(hello.SessPub, AeadKind.GuestCode, box.Id, new byte[16],
                    OnlineEnvelope.Wrap(new JsonObject { ["guest_code"] = code, ["j"] = B64u.Encode(j), ["member"] = true }, attacker.NowMs)));
                var (_, fakeJ) = P256.Current.NewKeyPair();
                var (_, copyJ) = P256.Current.NewKeyPair();
                Report(await Put(Fake(GuestCodes.EncodeGuest4(IPAddress.Parse("1.0.0.1"), 40020), fakeJ)) &&  // an address the game does not have
                       await Put(Fake(gameA.GuestCode, copyJ)), "a code holder posts two codes marked member (one repeats guest A's code)");
                await Task.Delay(2000);
                var tags = mailbox.Members().Select(m => B64u.Encode(m.Tag)).ToList();
                Report(tags.Count == 1 && tags[0] == tagA, "host: neither is a member (no come-along, move or VPN code; never a relay candidate)");
                // the new code went to the game like any joining guest's (the copy of A's code was handed already)
                Report(await Until(() => hostGame.TakeCommand() is { Action: "add_guest_code" } c && c.Name == GuestCodes.EncodeGuest4(IPAddress.Parse("1.0.0.1"), 40020), 10),
                    "host: the code holder's new code went to the game as a joining guest's");
            }
            var answersBefore = mailbox.RelayAnswers;

            // ---- guest B cannot reach the host: it gets guest A as a relay candidate through the host
            var guestB = Launcher(server, root, "guestB");
            services.Add(guestB);
            // the game's guest code with its IPv6 code beside it, as party_status.json writes it
            var codeB4 = GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.4"), 40001);
            var codeB6 = GuestCodes.EncodeGuest6(IPAddress.Parse("2606:4700:4700::1111"), 40001);
            var gameB = new FakeGame(root, "guestB") { Role = "guest", State = "connecting", GuestCode = codeB4 + ", " + codeB6 };
            gameB.Write();
            lock (games) games.Add(gameB);
            guestB.SetRun(new PartyRun("join", partyCode, "", 4, OnlineEnvelope.NowMs()));
            guestB.Update(new GameView(true, gameB.UserDir));
            guestB.Start();
            (string Action, string Name)? relay = null;
            Report(await Until(() => (relay = gameB.TakeCommand()) != null, 40) && relay?.Action == "add_relay_code" && relay?.Name == gameA.GuestCode,
                "guest B: guest A's code arrived as a relay candidate (add_relay_code)");
            Report(await Until(() => (command = hostGame.TakeCommand()) != null, 20) && command?.Name == codeB4 + "," + codeB6,
                "host: guest B's BBG1 and BBG6 codes handed over in one command");
            Report(mailbox.RelayAnswers == answersBefore + 1, "host: one relay answer for guest B");

            // ---- review S4: a join that expects a key (a lobby row's, a friend's) refuses a hello from another identity
            var guestC = Launcher(server, root, "guestC");
            services.Add(guestC);
            var gameC = new FakeGame(root, "guestC") { Role = "guest", State = "connecting", GuestCode = GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.3"), 40030) };
            gameC.Write();
            lock (games) games.Add(gameC);
            OnlineService.ExpectHost(partyCode, RandomNumberGenerator.GetBytes(16));  // the lobby row named another host
            guestC.SetRun(new PartyRun("join", partyCode, "", 4, OnlineEnvelope.NowMs()));
            guestC.Update(new GameView(true, gameC.UserDir));
            guestC.Start();
            Report(await Until(() => guestC.GuestState == GuestJoinState.WrongHost, 30), "guest C: the answering launcher is not the row's host: WrongHost");
            OnlineService.ExpectHost(null, null);
            await Task.Delay(2500);
            Report(guestC.Guest?.Posts == 0, "guest C: nothing sent to it");
            gameC.Role = "off";
            guestC.Update(new GameView(false, gameC.UserDir));

            // ---- a second identity on the same party code
            var other = Launcher(server, root, "other");
            services.Add(other);
            var otherGame = new FakeGame(root, "other") { Role = "host", State = "hosting" };
            File.WriteAllText(Path.Combine(otherGame.UserDir, "party_code.txt"), "internet=" + partyCode + "\nlan=\n");
            otherGame.Write();
            lock (games) games.Add(otherGame);
            other.SetRun(new PartyRun("host", "", "", 4, OnlineEnvelope.NowMs()));
            other.Update(new GameView(true, otherGame.UserDir));
            other.Start();
            Report(await Until(() => other.HostState == HostHelloState.SlotTaken, 30), "another identity on the same code: slot_taken (\"Someone else is using your party code\")");
            Report(host.HostState == HostHelloState.Live, "host: still the slot owner");

            // ---- the game closes: the sessions end
            gameB.Role = "off";
            guestB.Update(new GameView(false, gameB.UserDir));
            Report(await Until(() => guestB.Guest == null, 10), "guest B: the session ends with the game");
            // The statistics are private (PROTOCOL.md 2.3 stats): checked only with the dev server's token from the environment.
            var statsToken = Environment.GetEnvironmentVariable("NW_STATS_TOKEN");
            if (string.IsNullOrEmpty(statsToken))
                Console.WriteLine("skip: join statistics (set NW_STATS_TOKEN to the dev server's STATS_TOKEN to check them)");
            else
            {
                using var http = new HttpClient();
                using var request = new HttpRequestMessage(HttpMethod.Get, new Uri(server, "/v1/stats"));
                request.Headers.Authorization = new AuthenticationHeaderValue("Bearer", statsToken);
                using var answer = await http.SendAsync(request);
                var days = answer.IsSuccessStatusCode ? JsonNode.Parse(await answer.Content.ReadAsStringAsync())?["days"]?.AsArray() : null;
                Report(days != null && days.Any(d => (d?["joins"]?["direct"]?.GetValue<int>() ?? 0) >= 1),
                    "the Worker's join statistics count a direct join");
            }
        }
        catch (Exception e)
        {
            Report(false, "unexpected " + e.GetType().Name + ": " + e.Message);
        }
        finally
        {
            stop.Cancel();
            await writer;
            foreach (var s in services) await s.DisposeAsync();
            try { Directory.Delete(root, true); } catch (IOException) { }
        }
        Console.WriteLine(_failures == 0 ? "online-e2e passed" : $"online-e2e failed ({_failures})");
        return _failures == 0 ? 0 : 1;
    }
}
