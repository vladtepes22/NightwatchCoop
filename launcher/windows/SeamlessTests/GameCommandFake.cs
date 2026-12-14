using System.IO;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core.Online;

/// <summary>The game's side of party_command.json as engine/gpu/shim/seamless_launcher.cpp and party/online_commands_rules.h
/// run it, for the launcher's tests and e2e fakes: the file is claimed by a rename before it is read (a write after the claim
/// lands in a new file), a queue file's commands above the cursor are taken in seq order (a re-sent seq is not taken twice; a
/// new queue id starts the cursor again), a legacy single command is taken as is, and the cursor is the ack the game writes
/// into party_status.json ("cmd_q", "cmd_seq").</summary>
internal sealed class GameCommandFake
{
    public const string ClaimedName = "party_command.claimed.json";
    private readonly string _dir;
    public string Queue { get; private set; } = "";
    public long Seq { get; private set; }

    public GameCommandFake(string dir) => _dir = dir;

    /// <summary>Renames the command file to the claimed name; false when there is none (or it is being replaced).</summary>
    public bool Claim()
    {
        try
        {
            var path = Path.Combine(_dir, PartyCommandWriter.FileName);
            if (!File.Exists(path)) return false;
            File.Move(path, Path.Combine(_dir, ClaimedName), true);
            return true;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }

    /// <summary>Reads and deletes the claimed file: the commands to apply now.</summary>
    public List<JsonObject> Finish()
    {
        var claimed = Path.Combine(_dir, ClaimedName);
        string text;
        try
        {
            text = File.ReadAllText(claimed);
            File.Delete(claimed);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return new(); }
        return Take(text);
    }

    /// <summary>One poll: claim, read, delete.</summary>
    public List<JsonObject> Poll() => Claim() ? Finish() : new();

    /// <summary>The commands of one file's text to apply now, moving the cursor (the engine's rules).</summary>
    public List<JsonObject> Take(string text)
    {
        var list = new List<JsonObject>();
        JsonNode? node;
        try { node = JsonNode.Parse(text); }
        catch (System.Text.Json.JsonException) { return list; }
        if (node is not JsonObject root) return list;
        if (!root.ContainsKey("cmds"))
        {
            if (root["action"] is JsonValue) list.Add(root);  // a legacy single command
            return list;
        }
        if (root["cmds"] is not JsonArray cmds) return list;
        var q = root["q"] is JsonValue qv && qv.TryGetValue<string>(out var qs) ? qs : "";
        if (q.Length is < 8 or > 32 || !q.All(c => c is >= '0' and <= '9' or >= 'a' and <= 'f')) return list;
        if (q != Queue) { Queue = q; Seq = 0; }
        var taken = new SortedDictionary<long, JsonObject>();
        foreach (var entry in cmds)
        {
            if (entry is not JsonObject o || o["seq"] is not JsonValue sv || !sv.TryGetValue<double>(out var s)) continue;
            if (s < 1 || s > 9007199254740991 || s != Math.Floor(s) || (long)s <= Seq || o["action"] is not JsonValue) continue;
            taken.TryAdd((long)s, (JsonObject)o.DeepClone());
        }
        foreach (var (s, o) in taken)
        {
            list.Add(o);
            Seq = s;
        }
        return list;
    }

    /// <summary>The ack, as the game's status carries it.</summary>
    public void Ack(JsonObject status)
    {
        status["cmd_q"] = Queue;
        status["cmd_seq"] = Seq;
    }

    /// <summary>A minimal party_status.json with the ack (tests that have no status of their own).</summary>
    public void WriteStatus(string role = "host")
    {
        var status = new JsonObject { ["role"] = role, ["state"] = "hosting" };
        Ack(status);
        var path = Path.Combine(_dir, "party_status.json");
        File.WriteAllText(path + ".tmp", status.ToJsonString());
        // As the game's write_text_file (party_runtime.cpp): a replace can fail while the launcher reads the old file
        // (Windows sharing: "Access to the path is denied"), so it is tried again; the CommandQueueTests.Threads flake.
        for (var attempt = 0; ; ++attempt)
        {
            try
            {
                File.Move(path + ".tmp", path, true);
                return;
            }
            catch (Exception e) when (attempt < 50 && e is IOException or UnauthorizedAccessException)
            {
                Thread.Sleep(2);
            }
        }
    }
}
