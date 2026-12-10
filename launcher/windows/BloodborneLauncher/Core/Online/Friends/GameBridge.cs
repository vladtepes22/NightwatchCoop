using System.IO;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace BloodborneLauncher.Core.Online.Friends;

/// <summary>An entry of the game's request file (user\party_requests.json, engine online_ask_rules.h Requests): an Invite
/// pressed on the in-game Friends page (Type "invite", To = the friend's key id), the answer to a question (Type "answer",
/// Kind = the ask's kind, Answer "yes" / "no" / "closed"; the game asks no_traffic / drops itself, F2 rows 9 / 11), or a
/// connection signal (Type "signal", Kind "peer_lost": F2 row 10).</summary>
public sealed record GameRequest(string Id, string Type, string Kind, string Answer, string To);

/// <summary>A row of the in-game Friends page.</summary>
public sealed record GameFriend(string Id, string Name, string State, string Line, bool CanInvite);

/// <summary>
/// The launcher's side of the online files in the game's user folder (friends.md D "Inviting from inside the game"):
/// - party_friends.json, launcher -> game, while the game runs and only when it changed:
///   {"v":1,"friends":[{"id":"&lt;32 hex key id&gt;","name":"...","state":"online|hosting|in_party|offline","line":"...","can_invite":true}]}
///   online friends first, at most 50; written to a temp file and moved over the old one.
/// - party_requests.json, game -> launcher: {"v":1,"seq":n,"items":[...]}; each id is acted on once.
/// - questions in game: party_command.json "ask" / "cancel_ask" (<see cref="PartyCommandWriter.SerializeAsk"/>), queued
///   while the game has not taken the previous command yet (the file is one slot: a second write before the game reads it
///   would replace the first).
/// </summary>
public sealed class GameBridge
{
    public const string FriendsFile = "party_friends.json", RequestsFile = "party_requests.json";
    public const int MaxFriends = 50, MaxRequestsBytes = 64 * 1024;

    private readonly string _userDir;
    private byte[]? _written;
    private readonly HashSet<string> _handled = new(StringComparer.Ordinal);
    private readonly Queue<byte[]> _commands = new();
    private DateTime _requestsStamp;

    public GameBridge(string userDir) => _userDir = userDir;

    // ---------------------------------------------------------------- party_friends.json

    public static string GameState(FriendState state) => state switch
    {
        FriendState.Hosting => "hosting",
        FriendState.InParty => "in_party",
        FriendState.Launcher or FriendState.Alone => "online",
        _ => "offline",
    };

    /// <summary>The page's rows from the column's: hosting, in a party, online, then offline (each by name), at most 50.
    /// Invite only while this player hosts, to an online friend not in a party.</summary>
    public static IReadOnlyList<GameFriend> Rows(IEnumerable<Friend> friends, bool selfHosting)
    {
        int Rank(FriendState s) => s switch { FriendState.Hosting => 0, FriendState.InParty => 1, FriendState.Launcher or FriendState.Alone => 2, _ => 3 };
        return friends.OrderBy(f => Rank(f.State)).ThenBy(f => f.Name, StringComparer.OrdinalIgnoreCase).ThenBy(f => f.KeyId, StringComparer.Ordinal)
            .Take(MaxFriends)
            .Select(f => new GameFriend(f.KeyId, f.Name, GameState(f.State), FriendRows.Line(f.Status),
                selfHosting && f.Online && f.State != FriendState.InParty))
            .ToList();
    }

    /// <summary>The file's bytes (System.Text.Json, default escaping: non-ASCII as \uXXXX, which the game's parser reads).</summary>
    public static byte[] SerializeFriends(IEnumerable<GameFriend> rows)
    {
        var list = new JsonArray();
        foreach (var r in rows.Take(MaxFriends))
        {
            if (FriendCrypto.KeyIdOf(r.Id) == null) throw new ArgumentException("not a key id");
            list.Add(new JsonObject { ["id"] = r.Id, ["name"] = NameRules.Clean(r.Name), ["state"] = r.State, ["line"] = r.Line, ["can_invite"] = r.CanInvite });
        }
        return JsonSerializer.SerializeToUtf8Bytes(new JsonObject { ["v"] = 1, ["friends"] = list });
    }

    /// <summary>Writes party_friends.json when its bytes changed since the last write. True when it wrote.</summary>
    public bool WriteFriends(IEnumerable<GameFriend> rows)
    {
        var bytes = SerializeFriends(rows);
        if (_written != null && _written.AsSpan().SequenceEqual(bytes)) return false;
        try
        {
            var path = Path.Combine(_userDir, FriendsFile);
            var temp = path + ".tmp";
            File.WriteAllBytes(temp, bytes);
            File.Move(temp, path, true);
            _written = bytes;
            return true;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }

    /// <summary>The game stopped: the next start writes the list again; the file is removed so a later game does not read
    /// an old list before the launcher writes a new one.</summary>
    public void GameStopped()
    {
        _written = null;
        _commands.Clear();
        try { File.Delete(Path.Combine(_userDir, FriendsFile)); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }

    // ---------------------------------------------------------------- party_requests.json

    /// <summary>The valid entries of a request file, in order. An entry with a bad id, type, kind, answer or key id is skipped.</summary>
    public static IReadOnlyList<GameRequest> ParseRequests(ReadOnlySpan<byte> json)
    {
        var list = new List<GameRequest>();
        if (json.Length == 0 || json.Length > MaxRequestsBytes) return list;
        JsonNode? node;
        try { node = JsonNode.Parse(json.ToArray(), documentOptions: new JsonDocumentOptions { MaxDepth = 4 }); }
        catch (JsonException) { return list; }
        if (node is not JsonObject o || o["items"] is not JsonArray items) return list;
        static string S(JsonObject item, string key) =>
            item[key] is JsonValue v && v.GetValueKind() == JsonValueKind.String ? v.GetValue<string>() : "";
        foreach (var entry in items)
        {
            if (entry is not JsonObject item) continue;
            var id = S(item, "id");
            if (!PartyCommandWriter.ValidAskId(id)) continue;
            switch (S(item, "type"))
            {
                case "invite":
                    if (FriendCrypto.KeyIdOf(S(item, "to")) != null) list.Add(new GameRequest(id, "invite", "", "", S(item, "to")));
                    break;
                case "answer":
                    var kind = S(item, "kind");
                    var answer = S(item, "answer");
                    if (PartyCommandWriter.AnswerKinds.Contains(kind) && answer is "yes" or "no" or "closed")
                        list.Add(new GameRequest(id, "answer", kind, answer, ""));
                    break;
                case "signal":
                    // peer_lost: "to" = the member nobody hears (its game name; the host's question names it)
                    if (S(item, "kind") is Move.GameSignals.PeerLost)
                        list.Add(new GameRequest(id, "signal", Move.GameSignals.PeerLost, "", S(item, "to").Length > 0 ? NameRules.Clean(S(item, "to")) : ""));
                    break;
            }
        }
        return list;
    }

    /// <summary>The entries of party_requests.json not acted on yet (each id once), when the file changed.</summary>
    public IReadOnlyList<GameRequest> ReadNewRequests()
    {
        try
        {
            var path = Path.Combine(_userDir, RequestsFile);
            if (!File.Exists(path)) return Array.Empty<GameRequest>();
            var stamp = File.GetLastWriteTimeUtc(path);
            if (stamp == _requestsStamp) return Array.Empty<GameRequest>();
            if (new FileInfo(path).Length > MaxRequestsBytes) return Array.Empty<GameRequest>();
            var fresh = TakeNew(ParseRequests(File.ReadAllBytes(path)));
            _requestsStamp = stamp;
            return fresh;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return Array.Empty<GameRequest>(); }
    }

    /// <summary>The entries whose id was not seen before (and marks them seen).</summary>
    public IReadOnlyList<GameRequest> TakeNew(IEnumerable<GameRequest> entries) => entries.Where(e => _handled.Add(e.Id)).ToList();

    /// <summary>At game start: the entries already in the file belong to an earlier game; never act on them.</summary>
    public void SkipExisting()
    {
        try
        {
            var path = Path.Combine(_userDir, RequestsFile);
            if (!File.Exists(path)) return;
            _requestsStamp = File.GetLastWriteTimeUtc(path);
            if (new FileInfo(path).Length <= MaxRequestsBytes) TakeNew(ParseRequests(File.ReadAllBytes(path)));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }

    // ---------------------------------------------------------------- questions

    /// <summary>Queues a YES / NO question in game (written by <see cref="Pump"/>).</summary>
    public void Ask(string id, string kind, string who, string target = "", int count = 0, bool install = false) =>
        _commands.Enqueue(PartyCommandWriter.SerializeAsk(id, kind, who, target, count, install));

    public void CancelAsk(string id) => _commands.Enqueue(PartyCommandWriter.SerializeCancelAsk(id));

    /// <summary>Queues another command for the same slot (e.g. new_code), so it never overwrites a question not read yet.</summary>
    public void Command(PartyAction action) => _commands.Enqueue(PartyCommandWriter.Serialize(action, ""));

    public int Queued => _commands.Count;

    /// <summary>Writes the next queued command when the game has taken the last one (the file is gone). True when it wrote.</summary>
    public bool Pump()
    {
        if (_commands.Count == 0) return false;
        try
        {
            if (File.Exists(Path.Combine(_userDir, PartyCommandWriter.FileName))) return false;
            PartyCommandWriter.WriteBytes(_userDir, _commands.Peek());
            _commands.Dequeue();
            return true;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }
}
