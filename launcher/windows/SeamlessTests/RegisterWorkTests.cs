using System.Diagnostics;
using System.Net;
using System.Net.Http;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core.Online;

/// <summary>Registration work (PROTOCOL.md 1.13): the counter search, the refusal a launcher reads, the client's register
/// loop against a scripted server, and the bound on the clock taken from the server.</summary>
internal static class RegisterWorkTests
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException(message);
    }

    internal static void Run()
    {
        Rules();
        Search().GetAwaiter().GetResult();
        Client().GetAwaiter().GetResult();
        Clock().GetAwaiter().GetResult();
        Console.WriteLine("PASS: registration work: counter rule and search, refusals read, the register loop (old server, more work asked, lost answer, too much asked, one at a time), server clock bound");
    }

    private const long Day = 20797;

    private static void Rules()
    {
        Check(RegisterWork.ZeroBits(new byte[] { 0x80, 0 }) == 0 && RegisterWork.ZeroBits(new byte[] { 0x01, 0xff }) == 7 &&
              RegisterWork.ZeroBits(new byte[] { 0, 0, 0x20 }) == 18 && RegisterWork.ZeroBits(new byte[32]) == 256, "zero bits");
        var key = OnlineVectors.OnlineIdentityFor(1, 2).KeyId;
        var message = RegisterWork.Message(key, Day, new byte[] { 1, 2, 3, 4, 5, 6, 7, 8 });
        Check(message.Length == 37 && Encoding.ASCII.GetString(message, 0, 9) == "nw-pow-v1" && message.AsSpan(9, 16).SequenceEqual(key) &&
              message.AsSpan(25, 4).SequenceEqual(new byte[] { 0, 0, 0x51, 0x3d }) && message.AsSpan(29).SequenceEqual(new byte[] { 1, 2, 3, 4, 5, 6, 7, 8 }), "message layout");
        foreach (var bad in new Action[]
                 {
                     () => RegisterWork.Message(key[..15], Day, new byte[8]), () => RegisterWork.Message(key, Day, new byte[7]),
                     () => RegisterWork.Message(key, -1, new byte[8]), () => RegisterWork.Message(key, 1L << 32, new byte[8]),
                 })
        {
            var threw = false;
            try { bad(); } catch (ArgumentException) { threw = true; }
            Check(threw, "a wrong key id, counter or day made a message");
        }

        static RegisterWork.Asked? Read(string json) => RegisterWork.Read(StrictJson.Parse(json, 4096));
        Check(Read("{\"error\":\"pow_required\",\"pow\":{\"bits\":18,\"day\":20797}}") == new RegisterWork.Asked(18, 20797), "a refusal is read");
        Check(Read("{\"error\":\"pow_required\",\"pow\":{\"bits\":32,\"day\":4294967295,\"later\":1}}") == new RegisterWork.Asked(32, 4294967295), "the largest values, an unknown field ignored");
        foreach (var bad in new[]
                 {
                     "{\"error\":\"pow_required\"}", "{\"pow\":18}", "{\"pow\":[18,20797]}", "{\"pow\":{\"bits\":18}}", "{\"pow\":{\"day\":20797}}",
                     "{\"pow\":{\"bits\":33,\"day\":20797}}", "{\"pow\":{\"bits\":-1,\"day\":20797}}", "{\"pow\":{\"bits\":\"18\",\"day\":20797}}",
                     "{\"pow\":{\"bits\":18.5,\"day\":20797}}", "{\"pow\":{\"bits\":18,\"day\":-1}}", "{\"pow\":{\"bits\":18,\"day\":4294967296}}",
                     "{\"pow\":{\"bits\":18,\"day\":null}}",
                 })
            Check(Read(bad) == null, "a bad refusal was read: " + bad);
        Check(RegisterWork.Read(null) == null, "no answer read as a refusal");
    }

    private static async Task Search()
    {
        var a = OnlineVectors.OnlineIdentityFor(1, 2).KeyId;
        // the first counter: proves the bits, and no lower counter does
        var first = RegisterWork.First(a, Day, 12);
        Check(RegisterWork.Bits(a, Day, first) >= 12, "the first counter does not prove its bits");
        var value = System.Buffers.Binary.BinaryPrimitives.ReadUInt64BigEndian(first);
        var lower = new byte[8];
        for (ulong n = 0; n < value; n++)
        {
            System.Buffers.Binary.BinaryPrimitives.WriteUInt64BigEndian(lower, n);
            Check(RegisterWork.Bits(a, Day, lower) < 12, "a lower counter proves the bits too");
        }
        foreach (var threads in new[] { 1, 3, 0 })
        {
            long hashes = 0;
            var found = await RegisterWork.SolveAsync(a, Day, 14, CancellationToken.None, threads, n => hashes = n);
            Check(found is { Day: Day, Bits: 14, Counter.Length: 8 } && RegisterWork.Bits(a, Day, found.Counter) >= 14 && hashes > 0, "search with " + threads + " threads");
        }
        Check(await RegisterWork.SolveAsync(a, Day, 0, CancellationToken.None) is { Counter.Length: 8 }, "no bits asked");
        // the search never runs on the caller's thread: a search that takes minutes returns at once, and ends when cancelled
        using var cancel = new CancellationTokenSource();
        var watch = Stopwatch.StartNew();
        var long_ = RegisterWork.SolveAsync(a, Day, RegisterWork.MaxBits, cancel.Token, 2);
        Check(watch.ElapsedMilliseconds < 500 && !long_.IsCompleted, "a long search held its caller");
        cancel.CancelAfter(150);
        Check(await long_.WaitAsync(TimeSpan.FromSeconds(5)) == null, "a cancelled search gave a counter");
        var refused = false;
        try { await RegisterWork.SolveAsync(a, Day, RegisterWork.MaxBits + 1, CancellationToken.None); }
        catch (ArgumentOutOfRangeException) { refused = true; }
        Check(refused, "more than the launcher's most was searched");
    }

    /// <summary>A scripted server: answers the n-th register call from its body.</summary>
    private sealed class Script : HttpMessageHandler
    {
        private readonly Func<int, JsonObject, (int Status, string Body)> _answer;
        public readonly List<JsonObject> Bodies = new();
        public int Delay { get; init; }

        public Script(Func<int, JsonObject, (int Status, string Body)> answer) => _answer = answer;

        protected override async Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken cancel)
        {
            var body = JsonNode.Parse(await request.Content!.ReadAsStringAsync(cancel))!.AsObject();
            int n;
            lock (Bodies)
            {
                Bodies.Add(body);
                n = Bodies.Count;
            }
            if (Delay > 0) await Task.Delay(Delay, cancel);
            var (status, text) = _answer(n, body);
            if (status == 0) throw new HttpRequestException("lost");
            return new HttpResponseMessage((HttpStatusCode)status) { Content = new StringContent(text, Encoding.UTF8, "application/json") };
        }
    }

    private static string Ask(int bits, long day = Day) => "{\"error\":\"pow_required\",\"pow\":{\"bits\":" + bits + ",\"day\":" + day + "}}";

    private static string Done(OnlineIdentity id, bool existing = false) =>
        new JsonObject { ["key_id"] = B64u.Encode(id.KeyId), ["code"] = id.FriendCode, ["existing"] = existing }.ToJsonString();

    /// <summary>The bits the body's work proves for the identity on <paramref name="day"/>; -1 without work.</summary>
    private static int Proven(OnlineIdentity id, JsonObject body, long day = Day)
    {
        if (body["pow"] is not JsonObject pow) return -1;
        if (pow.Count != 2 || pow["day"]!.GetValue<long>() != day) return -2;
        return B64u.Decode(pow["n"]!.GetValue<string>(), 8) is { } n ? RegisterWork.Bits(id.KeyId, day, n) : -2;
    }

    private static OnlineClient ClientFor(OnlineIdentity id, Script script) => new(new Uri("http://127.0.0.1:9"), id, script) { WorkThreads = 2 };

    private static async Task Client()
    {
        var id = OnlineIdentity.New();

        // a server that asks for work: the first call carries none, the second proves it for this key and day
        var asking = new Script((n, body) => Proven(id, body) >= 12 ? (201, Done(id)) : (428, Ask(12)));
        using (var client = ClientFor(id, asking))
        {
            Check(await client.RegisterAsync(CancellationToken.None) == RegisterResult.Registered && client.Registered, "registration with work failed");
            Check(asking.Bodies.Count == 2 && client.WorkSearches == 1, "calls: " + asking.Bodies.Count + ", searches: " + client.WorkSearches);
            Check(asking.Bodies[0].Count == 2 && asking.Bodies[0].ContainsKey("dh_pub") && asking.Bodies[0].ContainsKey("dh_sig"), "the first call carried more than the two keys");
            Check(asking.Bodies[1].Count == 3 && Proven(id, asking.Bodies[1]) >= 12, "the second call's work");
            // registered: a second caller makes no call
            Check(await client.RegisterAsync(CancellationToken.None) == RegisterResult.Registered && asking.Bodies.Count == 2, "a registered client called again");
        }

        // a server that knows nothing of work (an older Worker), and a key it already knows: one call, no search
        foreach (var existing in new[] { false, true })
        {
            var plain = new Script((_, _) => (existing ? 200 : 201, Done(id, existing)));
            using var client = ClientFor(id, plain);
            Check(await client.RegisterAsync(CancellationToken.None) == RegisterResult.Registered && plain.Bodies.Count == 1 && client.WorkSearches == 0 &&
                  !plain.Bodies[0].ContainsKey("pow"), "a server without work (existing " + existing + ")");
        }

        // the server asks more on the second call (a busy day): searched again, registered on the third
        var rising = new Script((n, body) => Proven(id, body) >= (n < 3 ? 99 : 14) ? (201, Done(id)) : (428, Ask(n == 1 ? 10 : 14)));
        using (var client = ClientFor(id, rising))
            Check(await client.RegisterAsync(CancellationToken.None) == RegisterResult.Registered && rising.Bodies.Count == 3 && client.WorkSearches == 2 &&
                  Proven(id, rising.Bodies[2]) >= 14, "more work asked on the way");

        // a server that never accepts: three searches, then the launcher gives up for now
        var never = new Script((_, _) => (428, Ask(8)));
        using (var client = ClientFor(id, never))
            Check(await client.RegisterAsync(CancellationToken.None) == RegisterResult.Failed && never.Bodies.Count == 4 && client.WorkSearches == 3 && !client.Registered,
                "a server that never accepts: " + never.Bodies.Count + " calls");

        // more than the launcher does, or a refusal without the numbers: no search
        foreach (var answer in new[] { Ask(RegisterWork.MaxBits + 1), "{\"error\":\"pow_required\"}", "{\"error\":\"pow_required\",\"pow\":{\"bits\":12,\"day\":-5}}" })
        {
            var odd = new Script((_, _) => (428, answer));
            using var client = ClientFor(id, odd);
            Check(await client.RegisterAsync(CancellationToken.None) == RegisterResult.Failed && odd.Bodies.Count == 1 && client.WorkSearches == 0, "searched for: " + answer);
        }

        // the limits still read as before
        var limit = new Script((_, _) => (429, "{\"error\":\"register_limit\"}"));
        using (var client = ClientFor(id, limit))
            Check(await client.RegisterAsync(CancellationToken.None) == RegisterResult.Limit && client.WorkSearches == 0, "register_limit");

        // the answer to the call with work is lost: the next try sends the same work again without searching
        var lost = new Script((n, body) => n == 2 ? (0, "") : Proven(id, body) >= 12 ? (201, Done(id)) : (428, Ask(12)));
        using (var client = ClientFor(id, lost))
        {
            Check(await client.RegisterAsync(CancellationToken.None) == RegisterResult.Failed && lost.Bodies.Count == 2 && client.WorkSearches == 1, "a lost answer");
            Check(await client.RegisterAsync(CancellationToken.None) == RegisterResult.Registered && lost.Bodies.Count == 4 && client.WorkSearches == 1, "the kept work was not used");
            Check(lost.Bodies[3]["pow"]!.ToJsonString() == lost.Bodies[1]["pow"]!.ToJsonString() && !lost.Bodies[2].ContainsKey("pow"), "the retry's calls");
        }
        // ... but not when the server has moved to another day or asks more by then
        foreach (var (bits, day) in new[] { (12, Day + 1), (13, Day) })
        {
            var moved = new Script((n, body) => n == 2 ? (0, "") : n < 2 ? (428, Ask(12)) : Proven(id, body, day) >= bits ? (201, Done(id)) : (428, Ask(bits, day)));
            using var client = ClientFor(id, moved);
            Check(await client.RegisterAsync(CancellationToken.None) == RegisterResult.Failed, "a lost answer (2)");
            Check(await client.RegisterAsync(CancellationToken.None) == RegisterResult.Registered && client.WorkSearches == 2, "old work sent for day " + day + ", bits " + bits);
        }

        // two callers at once: one registration, the other waits and takes its result
        var slow = new Script((n, body) => Proven(id, body) >= 12 ? (201, Done(id)) : (428, Ask(12))) { Delay = 100 };
        using (var client = ClientFor(id, slow))
        {
            var both = await Task.WhenAll(client.RegisterAsync(CancellationToken.None), client.RegisterAsync(CancellationToken.None));
            Check(both.All(r => r == RegisterResult.Registered) && slow.Bodies.Count == 2 && client.WorkSearches == 1, "two callers registered twice");
        }

        // cancelled during the search: the caller gets the cancellation, not a result
        var hard = new Script((_, _) => (428, Ask(RegisterWork.MaxBits)));
        using (var client = ClientFor(id, hard))
        {
            using var cancel = new CancellationTokenSource(300);
            var cancelled = false;
            try { await client.RegisterAsync(cancel.Token); }
            catch (OperationCanceledException) { cancelled = true; }
            Check(cancelled && !client.Registered, "a cancelled registration ended otherwise");
        }
    }

    private static async Task Clock()
    {
        var id = OnlineIdentity.New();
        foreach (var (offset, taken) in new[] { (600_000L, true), (-OnlineClient.MaxClockOffsetMs + 60_000, true), (OnlineClient.MaxClockOffsetMs + 60_000, false), (-400L * 86_400_000, false) })
        {
            var script = new Script((n, _) => n == 1 ? (401, "{\"error\":\"stale\",\"server_ms\":" + (OnlineEnvelope.NowMs() + offset) + "}") : (200, "{}"));
            using var client = ClientFor(id, script);
            var refused = 0;
            client.ClockRefused += () => refused++;
            var answer = await client.SignedAsync("/v1/friends/list", new JsonObject(), CancellationToken.None);
            if (taken)
                Check(answer.Ok && script.Bodies.Count == 2 && Math.Abs(client.NowMs - OnlineEnvelope.NowMs() - offset) < 5000 && refused == 0, "a clock " + offset + " ms off was not taken");
            else
            {
                Check(answer.Status == 401 && answer.Error == "stale" && script.Bodies.Count == 1 && Math.Abs(client.NowMs - OnlineEnvelope.NowMs()) < 5000 && refused == 1,
                    "a clock " + offset + " ms off was taken");
                await client.SignedAsync("/v1/friends/list", new JsonObject(), CancellationToken.None);
                Check(refused == 1, "the clock notice came twice");
            }
        }
    }

    /// <summary>--work-bench: this PC's hash rate and solve times (random key ids, so every run is a new search).</summary>
    internal static void Bench(int bits, int runs, int threads)
    {
        var used = threads > 0 ? threads : RegisterWork.DefaultThreads;
        Console.WriteLine($"registration work: {bits} bits, {runs} runs, {used} thread(s) of {Environment.ProcessorCount} logical processors");
        foreach (var t in used == 1 ? new[] { 1 } : new[] { 1, used })
        {
            long hashes = 0;
            var watch = Stopwatch.StartNew();
            RegisterWork.SolveAsync(RandomNumberGenerator.GetBytes(16), Day, 24, CancellationToken.None, t, n => hashes = n).GetAwaiter().GetResult();
            Console.WriteLine($"  rate with {t} thread(s): {hashes / watch.Elapsed.TotalSeconds / 1e6:0.00} M hashes/s");
        }
        var times = new List<double>();
        for (var i = 0; i < runs; i++)
        {
            var watch = Stopwatch.StartNew();
            RegisterWork.SolveAsync(RandomNumberGenerator.GetBytes(16), Day, bits, CancellationToken.None, threads).GetAwaiter().GetResult();
            times.Add(watch.Elapsed.TotalMilliseconds);
        }
        times.Sort();
        Console.WriteLine($"  solve: median {times[times.Count / 2]:0} ms, 90% under {times[(int)(times.Count * 0.9)]:0} ms, worst {times[^1]:0} ms, mean {times.Average():0} ms");
    }
}
