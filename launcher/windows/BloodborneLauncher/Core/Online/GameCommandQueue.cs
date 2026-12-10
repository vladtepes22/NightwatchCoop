using System.IO;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace BloodborneLauncher.Core.Online;

/// <summary>
/// The one launcher -> game command channel (review T2): every writer of party_command.json goes through the queue of its
/// game's user folder (<see cref="For"/>), never to the file itself. Each command gets the next sequence number of this queue;
/// the file always holds every command the game has not acknowledged yet:
///   {"v":2,"q":"&lt;16 hex, this queue&gt;","cmds":[{"seq":n,"action":...,...}, ...]}
/// written to a temp file and renamed over the old one, by this queue only (one writer, under one lock). The game claims the
/// file by renaming it before it reads it, applies the commands above its cursor in seq order (a re-sent seq is not applied
/// twice; another queue id starts its cursor again) and acknowledges in party_status.json ("cmd_q", "cmd_seq"; engine
/// party/online_commands_rules.h). The queue drops what was acknowledged, rewrites the file when its commands changed, and
/// sends them again when the file is gone for <see cref="ResendMs"/> without an ack (a game that claimed and closed). A game
/// that does not read (not in party mode) blocks nothing: later commands go into the same file. A new game run starts empty
/// (<see cref="GameRunChanged"/>); an owner takes back its own commands (<see cref="Clear"/>).
/// </summary>
public sealed class GameCommandQueue
{
    public const string StatusFile = "party_status.json";
    public const int MaxPending = 64;            // a game that never reads: the oldest go first
    public const int MaxFileBytes = 60 * 1024;   // the game reads files up to 64 KiB; the rest follow after the acks
    public static long ResendMs { get; set; } = 2000;

    private static readonly Dictionary<string, GameCommandQueue> Queues = new(StringComparer.OrdinalIgnoreCase);

    private readonly object _lock = new();
    private readonly string _dir;
    private readonly Func<long> _clock;
    private readonly List<Pending> _pending = new();
    private readonly Timer? _timer;
    private bool _timerOn, _dirty;
    private long _seq, _writtenAt;

    private sealed record Pending(long Seq, JsonObject Command, object? Owner);

    /// <summary>This queue's id in the file: a new one per launcher run, so a game's cursor never skips a new launcher's 1.</summary>
    public string Id { get; }

    /// <summary>A queue on <paramref name="userDir"/>; <paramref name="timer"/>: pump every 500 ms while commands wait (tests
    /// pump by hand).</summary>
    public GameCommandQueue(string userDir, Func<long>? clock = null, bool timer = true)
    {
        _dir = userDir;
        _clock = clock ?? (() => Environment.TickCount64);
        Id = Convert.ToHexString(RandomNumberGenerator.GetBytes(8)).ToLowerInvariant();
        if (timer) _timer = new Timer(_ => { try { Pump(); } catch (Exception) { /* the next tick tries again */ } });
    }

    /// <summary>The launcher's queue for a game's user folder.</summary>
    public static GameCommandQueue For(string userDir)
    {
        var key = Path.GetFullPath(userDir).TrimEnd('\\', '/');
        lock (Queues)
        {
            if (!Queues.TryGetValue(key, out var queue)) Queues[key] = queue = new GameCommandQueue(userDir);
            return queue;
        }
    }

    /// <summary>A game starts or ends (GameRunner): nothing queued for an earlier game reaches a later one.</summary>
    public static void GameRunChanged(string userDir) => For(userDir).Reset();

    public string UserDir => _dir;
    public int Count { get { lock (_lock) return _pending.Count; } }
    private string FilePath => Path.Combine(_dir, PartyCommandWriter.FileName);

    /// <summary>Queues one command (the bytes of a {"action":...} object from <see cref="PartyCommandWriter"/>) and writes the
    /// file at once. Returns its seq.</summary>
    public long Enqueue(byte[] command, object? owner = null)
    {
        if (command.Length > PartyCommandWriter.MaxBytes) throw new ArgumentException("the command is too long for the game to read");
        if (JsonNode.Parse(command) is not JsonObject o || o["action"] is not JsonValue || o.ContainsKey("seq"))
            throw new ArgumentException("not a command");
        long seq;
        lock (_lock)
        {
            seq = ++_seq;
            _pending.Add(new Pending(seq, o, owner));
            if (_pending.Count > MaxPending) _pending.RemoveAt(0);
            _dirty = true;
            if (_timer != null && !_timerOn)
            {
                _timer.Change(500, 500);
                _timerOn = true;
            }
        }
        Pump();
        return seq;
    }

    /// <summary>Takes back the commands of one owner not acknowledged yet (its game went, or its feature stopped).</summary>
    public void Clear(object owner)
    {
        lock (_lock)
        {
            if (_pending.RemoveAll(p => ReferenceEquals(p.Owner, owner)) > 0) _dirty = true;
        }
        Pump();
    }

    /// <summary>Drops every command and the file (a new game run).</summary>
    public void Reset()
    {
        lock (_lock)
        {
            _pending.Clear();
            _dirty = false;
            Delete();
        }
    }

    /// <summary>Drops what the game acknowledged, then writes the file when its commands changed or it is gone without an ack
    /// for <see cref="ResendMs"/>; deletes it once everything is acknowledged. True when it wrote.</summary>
    public bool Pump()
    {
        lock (_lock)
        {
            if (ReadAck(_dir) is { } ack && ack.Queue == Id && _pending.RemoveAll(p => p.Seq <= ack.Seq) > 0) _dirty = true;
            if (_pending.Count == 0)
            {
                if (_dirty) Delete();
                _dirty = false;
                if (_timerOn)
                {
                    _timer!.Change(Timeout.Infinite, Timeout.Infinite);
                    _timerOn = false;
                }
                return false;
            }
            var now = _clock();
            bool gone;
            try { gone = !File.Exists(FilePath); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
            if (!_dirty && !(gone && now - _writtenAt >= ResendMs)) return false;
            try
            {
                var temp = FilePath + ".tmp";
                File.WriteAllBytes(temp, Serialize(Id, _pending.Select(p => (p.Seq, p.Command))));
                File.Move(temp, FilePath, true);
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }  // the timer tries again
            _dirty = false;
            _writtenAt = now;
            return true;
        }
    }

    private void Delete()
    {
        try { File.Delete(FilePath); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }

    /// <summary>The file's bytes: the commands in order, as many as fit in <see cref="MaxFileBytes"/> (at least one).</summary>
    public static byte[] Serialize(string queueId, IEnumerable<(long Seq, JsonObject Command)> commands)
    {
        var list = new JsonArray();
        var size = 40;
        foreach (var (seq, command) in commands)
        {
            var item = new JsonObject { ["seq"] = seq };
            foreach (var (key, value) in command) item[key] = value?.DeepClone();
            var bytes = JsonSerializer.SerializeToUtf8Bytes(item).Length + 1;
            if (list.Count > 0 && size + bytes > MaxFileBytes) break;
            size += bytes;
            list.Add(item);
        }
        return JsonSerializer.SerializeToUtf8Bytes(new JsonObject { ["v"] = 2, ["q"] = queueId, ["cmds"] = list });
    }

    /// <summary>The game's ack in party_status.json ("cmd_q", "cmd_seq"); null without one. Any age: a seq of this queue the
    /// game applied stays applied.</summary>
    public static (string Queue, long Seq)? ReadAck(string userDir)
    {
        try
        {
            var path = Path.Combine(userDir, StatusFile);
            var info = new FileInfo(path);
            if (!info.Exists || info.Length > 64 * 1024) return null;
            using var doc = JsonDocument.Parse(File.ReadAllBytes(path));
            if (doc.RootElement.ValueKind != JsonValueKind.Object) return null;
            if (!doc.RootElement.TryGetProperty("cmd_q", out var q) || q.ValueKind != JsonValueKind.String) return null;
            if (!doc.RootElement.TryGetProperty("cmd_seq", out var s) || s.ValueKind != JsonValueKind.Number || !s.TryGetInt64(out var seq)) return null;
            return (q.GetString()!, seq);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException) { return null; }
    }
}
