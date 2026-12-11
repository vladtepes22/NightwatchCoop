using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;

/// <summary>The relay of last resort, the launcher's side (RelayOption.cs, RelayTokens.cs; PROTOCOL.md 11): the player's
/// option and its variable, the Worker's grant, the token's way to the game through the command queue.</summary>
internal static class RelayTests
{
    private static void Check(bool ok, string what)
    {
        if (!ok) throw new InvalidOperationException("Relay: " + what);
    }

    internal static void Run()
    {
        Option();
        Grants();
        TokensAsync().GetAwaiter().GetResult();
        Lines();
        Console.WriteLine("PASS: relay of last resort (the option and BB_PARTY_SERVER_RELAY, grants, tokens to the game's queue, no relay, not owner)");
    }

    private static void Option()
    {
        var s = new LauncherSettings();
        s.Set(OnlineService.SettingKey, true);
        Check(RelayOption.On(s), "on by default with online features");
        s.Set(RelayOption.Key, "0");
        Check(!RelayOption.On(s), "the player's off");
        s.Set(RelayOption.Key, "1");
        Check(RelayOption.On(s), "the player's on");
        s.Set(OnlineService.SettingKey, false);
        Check(!RelayOption.On(s), "online features off turn the relay off");
        // the game gets the switch with every party start
        s.Set("party_mode", "join");
        var env = new Dictionary<string, string>();
        SeamlessSettings.Apply(s, env, forStart: false);
        Check(env.TryGetValue(RelayOption.Env, out var v) && v == "0", "BB_PARTY_SERVER_RELAY=0 while online features are off");
        s.Set(OnlineService.SettingKey, true);
        env.Clear();
        SeamlessSettings.Apply(s, env, forStart: false);
        Check(env[RelayOption.Env] == "1", "BB_PARTY_SERVER_RELAY=1");
        // the run remembers it: off, no token is fetched
        var run = PartyRun.From(new Dictionary<string, string?> { ["BB_PARTY"] = "join", [RelayOption.Env] = "0" });
        Check(run != null && !run.Relay, "a run started with the relay off");
        Check(PartyRun.From(new Dictionary<string, string?> { ["BB_PARTY"] = "host" })!.Relay, "older starts: on");
    }

    private static void Lines()
    {
        static SeamlessSession.Status S(string role, string path = "", string relay = "", int guests = 0) =>
            new(role, "joined", "", "", "", "", "", Array.Empty<SeamlessSession.Member>(), path: path, relay: relay, relay_guests: guests);
        Check(RelayLine.From(S("guest", "relay", "worked")) == new RelayLine(RelayLine.GuestRelayed), "a relayed guest");
        Check(RelayLine.From(S("guest", "", "worked")) == null, "a guest that went direct again: nothing to say");
        Check(RelayLine.From(S("guest", "", "failed")) == new RelayLine(RelayLine.GuestFailed), "a guest the relay failed");
        Check(RelayLine.From(S("guest", "", "unavailable")) == null && RelayLine.From(S("guest", "", "off")) == null, "not tried: nothing");
        Check(RelayLine.From(S("host", "", "registered", 2)) == new RelayLine(RelayLine.HostGuests, 2), "a host with relayed guests");
        Check(RelayLine.From(S("host", "", "registered")) == null, "a host on the relay, nobody through it");
        Check(RelayLine.From(S("host", "", "failed")) == new RelayLine(RelayLine.HostFailed), "a host the relay did not answer");
        var parsed = System.Text.Json.JsonSerializer.Deserialize<SeamlessSession.Status>(
            "{\"role\":\"guest\",\"state\":\"joined\",\"detail\":\"\",\"network\":\"\",\"event\":\"\",\"alert\":\"\",\"guest_code\":\"\",\"members\":[],\"path\":\"relay\",\"relay\":\"worked\",\"relay_guests\":0}");
        Check(parsed is { path: "relay", relay: "worked" }, "the game's status fields are read");
    }

    private static readonly string Token =
        "AQI0HO_H32VMNZZPUh3fIpraAAABoxhld8CueItvF5dwfNWqFHefoeYXYglxs6uZtLFChEUQszMHjwwwFx1BgR7tfs9L4jnMG-1riM7C_Ni7TjjPDIvS2RcI";

    private static StrictJson Body(string json) => StrictJson.Parse(json, 4096)!;

    private static void Grants()
    {
        var g = RelayGrant.Parse(Body($"{{\"relay\":{{\"addrs\":[\"relay.nightwatchlauncher.com:9410\"],\"token\":\"{Token}\",\"exp\":1800000600000}}}}"));
        Check(g != null && g.Addrs.Count == 1 && g.Token == Token && g.ExpMs == 1800000600000, "a grant");
        Check(RelayGrant.Parse(Body("{\"relay\":null}")) == null, "no relay");
        Check(RelayGrant.Parse(Body($"{{\"relay\":{{\"addrs\":[],\"token\":\"{Token}\",\"exp\":1}}}}")) == null, "no address");
        Check(RelayGrant.Parse(Body($"{{\"relay\":{{\"addrs\":[\"x:1\"],\"token\":\"AQI\",\"exp\":1}}}}")) == null, "a short token");
        Check(RelayGrant.Parse(Body($"{{\"relay\":{{\"addrs\":[\"http://x:1\"],\"token\":\"{Token}\",\"exp\":1}}}}")) == null, "a URL");
        Check(RelayGrant.Parse(Body($"{{\"relay\":{{\"addrs\":[\"a:1\",\"b:2\",\"c:3\",\"d:4\",\"e:5\"],\"token\":\"{Token}\",\"exp\":1}}}}")) == null,
            "too many addresses");
        Check(RelayGrant.SplitAddr("relay.example:9410") == ("relay.example", 9410), "split");
        Check(RelayGrant.SplitAddr("relay.example:0") == null && RelayGrant.SplitAddr("relay.example:+1") == null &&
              RelayGrant.SplitAddr(":1") == null && RelayGrant.SplitAddr("a b:1") == null, "bad addresses");
        var cmd = JsonNode.Parse(Encoding.UTF8.GetString(RelayTokens.Command(Token, "192.0.2.9:9410")))!;
        Check(cmd["action"]!.GetValue<string>() == "relay_token" && cmd["token"]!.GetValue<string>() == Token &&
              cmd["addr"]!.GetValue<string>() == "192.0.2.9:9410", "the game's command");
    }

    /// <summary>A Worker that answers every POST with one canned answer; the requests' paths and bodies are kept.</summary>
    private sealed class Worker : IDisposable
    {
        private readonly TcpListener _listener = new(IPAddress.Loopback, 0);
        public readonly List<string> Requests = new();
        public int Port { get; }
        public Worker(int status, string answer)
        {
            _listener.Start();
            Port = ((IPEndPoint)_listener.LocalEndpoint).Port;
            _ = Task.Run(async () =>
            {
                for (;;)
                {
                    TcpClient tcp;
                    try { tcp = await _listener.AcceptTcpClientAsync(); }
                    catch (Exception) { return; }
                    using (tcp)
                    {
                        try
                        {
                            var s = tcp.GetStream();
                            var head = new List<byte>();
                            var one = new byte[1];
                            while (!Encoding.ASCII.GetString(head.ToArray()).EndsWith("\r\n\r\n") && await s.ReadAsync(one) == 1) head.Add(one[0]);
                            var h = Encoding.ASCII.GetString(head.ToArray());
                            var len = h.Split("\r\n").FirstOrDefault(l => l.StartsWith("Content-Length:", StringComparison.OrdinalIgnoreCase)) is { } line
                                ? int.Parse(line[15..].Trim()) : 0;
                            var body = new byte[len];
                            for (var got = 0; got < len;) got += await s.ReadAsync(body.AsMemory(got));
                            lock (Requests) Requests.Add(h.Split(' ')[1] + " " + Encoding.UTF8.GetString(body));
                            var a = Encoding.UTF8.GetBytes(answer);
                            await s.WriteAsync(Encoding.ASCII.GetBytes(
                                $"HTTP/1.1 {status} X\r\nContent-Type: application/json\r\nContent-Length: {a.Length}\r\nConnection: close\r\n\r\n"));
                            await s.WriteAsync(a);
                        }
                        catch (Exception e) when (e is IOException or SocketException) { }
                    }
                }
            });
        }
        public void Dispose() => _listener.Stop();
    }

    private static async Task TokensAsync()
    {
        var dir = Path.Combine(Path.GetTempPath(), "nw-relay-test-" + Environment.ProcessId);
        Directory.CreateDirectory(dir);
        var identity = OnlineIdentity.New();
        var mbox = new byte[16];
        mbox[0] = 7;
        try
        {
            // a guest: the grant's address is resolved and the token goes to the game's queue
            using (var w = new Worker(200, $"{{\"relay\":{{\"addrs\":[\"127.0.0.1:9410\"],\"token\":\"{Token}\",\"exp\":1800000600000}}}}"))
            {
                using var client = new OnlineClient(new Uri($"http://127.0.0.1:{w.Port}"), identity);
                var t = new RelayTokens(client, mbox, false, dir);
                var wait = await t.OnceAsync(CancellationToken.None);
                Check(wait == RelayTokens.RefreshMs && t.Handed == 1, "a guest's token handed over");
                Check(w.Requests.Count == 1 && w.Requests[0].StartsWith("/v1/relay/guest {\"mbox\":\"") && !w.Requests[0].Contains("owner_pub"),
                    "the guest asks with its mailbox id only");
                var file = File.ReadAllText(Path.Combine(dir, "party_command.json"));
                Check(file.Contains("\"action\":\"relay_token\"") && file.Contains(Token) && file.Contains("\"addr\":\"127.0.0.1:9410\""),
                    "the command in the game's queue");
                await t.DisposeAsync();
            }
            // no relay: nothing for the game, asked again at the refresh
            GameCommandQueue.GameRunChanged(dir);
            File.Delete(Path.Combine(dir, "party_command.json"));
            using (var w = new Worker(200, "{\"relay\":null}"))
            {
                using var client = new OnlineClient(new Uri($"http://127.0.0.1:{w.Port}"), identity);
                var t = new RelayTokens(client, mbox, true, dir);
                Check(await t.OnceAsync(CancellationToken.None) == RelayTokens.RefreshMs && t.Handed == 0, "no relay");
                Check(w.Requests[0].StartsWith("/v1/relay/host ") && w.Requests[0].Contains("\"owner_pub\""), "the host signs as the owner");
                Check(!File.Exists(Path.Combine(dir, "party_command.json")), "nothing queued without a relay");
            }
            // the host before its hello: not the owner yet, asked again soon
            using (var w = new Worker(403, "{\"error\":\"not_owner\"}"))
            {
                using var client = new OnlineClient(new Uri($"http://127.0.0.1:{w.Port}"), identity);
                var t = new RelayTokens(client, mbox, true, dir);
                Check(await t.OnceAsync(CancellationToken.None) == RelayTokens.NotOwnerRetryMs && t.Handed == 0, "not owner");
            }
        }
        finally
        {
            GameCommandQueue.GameRunChanged(dir);
            try { Directory.Delete(dir, true); } catch (IOException) { }
        }
    }
}
