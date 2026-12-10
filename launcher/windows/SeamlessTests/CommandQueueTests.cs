using System.IO;
using System.Text;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;

/// <summary>The launcher -> game command channel (party_command.json, review T2 / T3): one queue per game, numbered
/// commands, the game claims the file by rename and acknowledges, the queue sends again what was not acknowledged, a re-sent
/// command is not applied twice, a game that does not read blocks nothing. The game side is <see cref="GameCommandFake"/>
/// (the engine's own test: party-online-commands-test).</summary>
internal static class CommandQueueTests
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException("commands: " + message);
    }

    internal static void Run()
    {
        LostWrite();
        ClaimRace();
        NotReading();
        AckAndResend();
        ClaimedThenClosed();
        NewQueue();
        Owners();
        Caps();
        Threads();
        Console.WriteLine("PASS: commands: no lost write (overwrite, claim race), ack, re-send, idempotent, owners, caps, threads, a game that does not read");
    }

    private static string Dir()
    {
        var dir = Path.Combine(Path.GetTempPath(), "nw-cmdq-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(dir);
        return dir;
    }

    private static void With(Action<string> test)
    {
        var dir = Dir();
        try { test(dir); }
        finally
        {
            GameCommandQueue.GameRunChanged(dir);  // the shared queue of this folder stops its timer
            Directory.Delete(dir, true);
        }
    }

    private static string Actions(IEnumerable<JsonObject> commands) =>
        string.Join(",", commands.Select(c => (string?)c["action"] + ((string?)c["name"] is { Length: > 0 } n ? ":" + n : "")));

    private static byte[] Kick(string name) => PartyCommandWriter.Serialize(PartyAction.Kick, name);

    /// <summary>T2: a question in game, then a writer that does not wait (OnlineService's new_code): the game sees both.
    /// Before the queue the second write replaced the first ("the game got new_code").</summary>
    private static void LostWrite() => With(dir =>
    {
        var game = new GameCommandFake(dir);
        var bridge = new GameBridge(dir);
        bridge.Ask("0123456789abcdef", "invite", "Ann");
        bridge.Pump();
        PartyCommandWriter.NewCode(dir);
        var got = Actions(game.Poll());
        Check(got == "ask,new_code", "a command was lost: the game got " + got);
    });

    /// <summary>T2: a write while the game holds the file. The game used to read, close, then delete the path, which took a
    /// command written in between with it; it now claims the file by rename first, so a later write is a new file.</summary>
    private static void ClaimRace() => With(dir =>
    {
        var game = new GameCommandFake(dir);
        PartyCommandWriter.Write(dir, PartyAction.Kick, "A");
        Check(game.Claim(), "the game claims the file");
        PartyCommandWriter.Write(dir, PartyAction.Kick, "B");
        var first = Actions(game.Finish());
        var second = Actions(game.Poll());
        Check(first == "kick:A" && second == "kick:B", "claim race: " + first + " / " + second);
    });

    /// <summary>T3: a game that never reads (not in party mode) jams nothing: every later command goes into the same file,
    /// in order, and a game that reads takes them all.</summary>
    private static void NotReading() => With(dir =>
    {
        var bridge = new GameBridge(dir);
        bridge.Ask("0123456789abcdef", "invite", "Ann");
        var code = EndpointRules.AcceptGuestCode("bbg1-0208-0g29-rg4a", EndpointScope.Internet)!;
        PartyCommandWriter.AddGuestCodes(dir, new[] { code });
        PartyCommandWriter.NewCode(dir);
        PartyCommandWriter.Write(dir, PartyAction.Quit);
        var text = File.ReadAllText(Path.Combine(dir, PartyCommandWriter.FileName));
        Check(text.StartsWith("{\"v\":2,\"q\":\"") && text.Contains("\"cmds\":[{\"seq\":1,\"action\":\"ask\""), "the file format: " + text);
        var got = Actions(new GameCommandFake(dir).Poll());
        Check(got == "ask,add_guest_code:BBG1-0208-0G29-RG4A,new_code,quit", "all four, in order: " + got);
    });

    /// <summary>The ack drops what the game applied; a file the game took without an ack yet is sent again after
    /// ResendMs, and the game does not apply it twice; once all is acknowledged the file goes.</summary>
    private static void AckAndResend() => With(dir =>
    {
        long now = 0;
        var queue = new GameCommandQueue(dir, () => now, timer: false);
        var game = new GameCommandFake(dir);
        queue.Enqueue(Kick("A"));
        queue.Enqueue(Kick("B"));
        Check(Actions(game.Poll()) == "kick:A,kick:B", "both taken");
        now += GameCommandQueue.ResendMs - 1;
        Check(!queue.Pump() && queue.Count == 2, "no re-send before ResendMs");
        now += 1;
        Check(queue.Pump() && game.Poll().Count == 0, "re-sent without an ack, not applied twice");
        game.WriteStatus();
        Check(!queue.Pump() && queue.Count == 0 && !File.Exists(Path.Combine(dir, PartyCommandWriter.FileName)), "acked: dropped, file gone");
        // a partial ack: only what is above it stays, and the file is rewritten at once
        queue.Enqueue(Kick("C"));
        queue.Enqueue(Kick("D"));
        File.WriteAllText(Path.Combine(dir, GameCommandQueue.StatusFile), "{\"role\":\"host\",\"cmd_q\":\"" + queue.Id + "\",\"cmd_seq\":3}");
        Check(queue.Pump() && queue.Count == 1 && Actions(game.Take(File.ReadAllText(Path.Combine(dir, PartyCommandWriter.FileName)))) == "kick:D",
            "a partial ack leaves the rest");
        // another queue's ack (an earlier launcher run) drops nothing
        File.WriteAllText(Path.Combine(dir, GameCommandQueue.StatusFile), "{\"cmd_q\":\"ffffffffffffffff\",\"cmd_seq\":99}");
        queue.Pump();
        Check(queue.Count == 1, "another queue's ack is not ours");
    });

    /// <summary>The game claimed the file and closed before it applied it (a crash restart of the party loop): the queue sends
    /// it again and the new game process applies it.</summary>
    private static void ClaimedThenClosed() => With(dir =>
    {
        long now = 0;
        var queue = new GameCommandQueue(dir, () => now, timer: false);
        queue.Enqueue(Kick("A"));
        Check(new GameCommandFake(dir).Claim(), "claimed");
        File.Delete(Path.Combine(dir, GameCommandFake.ClaimedName));  // gone with the game
        now += GameCommandQueue.ResendMs;
        Check(queue.Pump(), "sent again");
        Check(Actions(new GameCommandFake(dir).Poll()) == "kick:A", "the next game takes it");
    });

    /// <summary>A new launcher run (a new queue id) starts at seq 1: the game's cursor starts again for it.</summary>
    private static void NewQueue() => With(dir =>
    {
        var game = new GameCommandFake(dir);
        var first = new GameCommandQueue(dir, timer: false);
        first.Enqueue(Kick("A"));
        first.Enqueue(Kick("B"));
        game.Poll();
        var second = new GameCommandQueue(dir, timer: false);
        Check(second.Id != first.Id && second.Id.Length == 16, "a new id per queue");
        second.Enqueue(Kick("C"));
        Check(Actions(game.Poll()) == "kick:C" && game.Seq == 1, "seq 1 of a new queue is applied");
        // a legacy single command (tools/smoke-game.py's quit) is applied as is
        File.WriteAllText(Path.Combine(dir, PartyCommandWriter.FileName), "{\"action\":\"quit\"}");
        Check(Actions(game.Poll()) == "quit", "legacy command");
    });

    /// <summary>An owner takes back only its own commands; the file goes when nothing is left; a new game run starts empty.</summary>
    private static void Owners() => With(dir =>
    {
        var queue = new GameCommandQueue(dir, timer: false);
        object a = new(), b = new();
        queue.Enqueue(Kick("A1"), a);
        queue.Enqueue(Kick("B1"), b);
        queue.Enqueue(Kick("N"));
        queue.Clear(a);
        Check(Actions(new GameCommandFake(dir).Take(File.ReadAllText(Path.Combine(dir, PartyCommandWriter.FileName)))) == "kick:B1,kick:N", "only a's taken back");
        queue.Clear(b);
        queue.Reset();
        Check(queue.Count == 0 && !File.Exists(Path.Combine(dir, PartyCommandWriter.FileName)), "reset: nothing left");
        var threw = false;
        try { queue.Enqueue(Encoding.UTF8.GetBytes("{\"seq\":5,\"action\":\"quit\"}")); } catch (ArgumentException) { threw = true; }
        Check(threw, "a command with its own seq is refused");
    });

    /// <summary>At most MaxPending wait (the oldest go: a game that never reads); a file stays below MaxFileBytes and the rest
    /// follow the acks.</summary>
    private static void Caps() => With(dir =>
    {
        var queue = new GameCommandQueue(dir, timer: false);
        for (var i = 0; i < GameCommandQueue.MaxPending + 6; i++) queue.Enqueue(Kick("K" + i));
        var game = new GameCommandFake(dir);
        var all = game.Poll();
        Check(queue.Count == GameCommandQueue.MaxPending && all.Count == GameCommandQueue.MaxPending && (string?)all[0]["name"] == "K6", "the oldest went");
        game.WriteStatus();
        queue.Pump();
        var big = new string('x', 3000);
        for (var i = 0; i < 30; i++) queue.Enqueue(PartyCommandWriter.Serialize(PartyAction.AddGuestCode, big + i));
        var size = new FileInfo(Path.Combine(dir, PartyCommandWriter.FileName)).Length;
        var part = game.Poll();
        Check(size <= GameCommandQueue.MaxFileBytes && part.Count is > 0 and < 30, "one file below the cap: " + size + " bytes, " + part.Count);
        var total = part.Count;
        for (var round = 0; round < 5 && total < 30; round++)
        {
            game.WriteStatus();
            queue.Pump();
            total += game.Poll().Count;
        }
        Check(total == 30 && queue.Pump() == false, "the rest after the acks: " + total);
    });

    /// <summary>Writers on several threads while the game takes and acknowledges: every command exactly once, each writer's in
    /// its order.</summary>
    private static void Threads() => With(dir =>
    {
        var queue = new GameCommandQueue(dir, timer: false);
        var game = new GameCommandFake(dir);
        var got = new List<string>();
        var done = 0;
        var writers = Enumerable.Range(0, 6).Select(t => Task.Run(() =>
        {
            for (var i = 0; i < 10; i++)
            {
                queue.Enqueue(Kick(t + "." + i));
                Thread.Sleep(1);
            }
            Interlocked.Increment(ref done);
        })).ToArray();
        var reader = Task.Run(() =>
        {
            var idle = 0;
            while (idle < 50)
            {
                var taken = game.Poll();
                got.AddRange(taken.Select(c => (string)c["name"]!));
                game.WriteStatus();
                queue.Pump();
                idle = Volatile.Read(ref done) == 6 && taken.Count == 0 && queue.Count == 0 ? idle + 1 : 0;
                Thread.Sleep(1);
            }
        });
        Task.WaitAll(writers);
        Check(reader.Wait(TimeSpan.FromSeconds(30)), "the reader finished");
        Check(got.Count == 60 && got.Distinct().Count() == 60, "every command exactly once: " + got.Count);
        for (var t = 0; t < 6; t++)
        {
            var mine = got.Where(n => n.StartsWith(t + ".")).ToList();
            Check(mine.SequenceEqual(Enumerable.Range(0, 10).Select(i => t + "." + i)), "writer " + t + " in order");
        }
    });
}
