using System.IO;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace BloodborneLauncher.Core.Online.Friends;

/// <summary>An entry of the game's request file (user\party_requests.json, engine online_ask_rules.h Requests): an Invite
/// pressed on the in-game Friends page (Type "invite", To = the friend's key id), the answer to a question (Type "answer",
/// Kind = the ask's kind, Answer "yes" / "no" / "closed"; the game asks no_traffic / drops itself, F2 rows 9 / 11), or a
/// connection signal (Type "signal", Kind "peer_lost": F2 row 10).</summary>
public sealed record GameRequest(string Id, string Type, string Kind, string Answer, string To);

/// <summary>A row of the in-game Friends page. <paramref name="Restart"/>: its Invite restarts the game as a host first
/// (<see cref="HostStep.Restart"/>); <paramref name="Why"/>: why Invite is off (<see cref="GuestInvites.GameWord"/>, "" none).</summary>
public sealed record GameFriend(string Id, string Name, string State, string Line, bool CanInvite, bool Restart = false, string Why = "");

/// <summary>
/// The launcher's side of the online files in the game's user folder (friends.md D "Inviting from inside the game"):
/// - party_friends.json, launcher -> game, while the game runs and only when it changed:
///   {"v":1,"friends":[{"id":"&lt;32 hex key id&gt;","name":"...","state":"online|hosting|in_party|offline","line":"...","can_invite":true
///   [,"restart":true][,"why":"pasted|route|host_only|reconnecting|no_coop"]}]}
///   online friends first, at most 50; written to a temp file and moved over the old one. The launcher decides Invite
///   (<see cref="GuestInvites.Offer"/>: a host, a guest, or a game that hosts first); "restart" and "why" only when set.
/// - party_requests.json, game -> launcher: {"v":1,"seq":n,"items":[...]}; each id is acted on once.
/// - questions in game: "ask" / "cancel_ask" (<see cref="PartyCommandWriter.SerializeAsk"/>) through the game's command
///   queue (<see cref="GameCommandQueue"/>), owned by this bridge: taken back when the game stops.
/// </summary>
public sealed class GameBridge
{
    public const string FriendsFile = "party_friends.json", RequestsFile = "party_requests.json";
    public const int MaxFriends = 50, MaxRequestsBytes = 64 * 1024;

    private readonly string _userDir;
    private byte[]? _written;
    private readonly HashSet<string> _handled = new(StringComparer.Ordinal);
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
    public static IReadOnlyList<GameFriend> Rows(IEnumerable<Friend> friends, bool selfHosting) =>
        Rows(friends, selfHosting ? InviteOffer.Hosting : InviteOffer.NotHosting);

    /// <summary>The rows with this player's Invite offer (as the column has it): Invite where <see cref="InviteOffer.For"/>
    /// says so, "restart" when pressing it restarts the game as a host, and a guest-side reason where it is off.</summary>
    public static IReadOnlyList<GameFriend> Rows(IEnumerable<Friend> friends, InviteOffer offer)
    {
        int Rank(FriendState s) => s switch { FriendState.Hosting => 0, FriendState.InParty => 1, FriendState.Launcher or FriendState.Alone => 2, _ => 3 };
        return friends.OrderBy(f => Rank(f.State)).ThenBy(f => f.Name, StringComparer.OrdinalIgnoreCase).ThenBy(f => f.KeyId, StringComparer.Ordinal)
            .Take(MaxFriends)
            .Select(f =>
            {
                var can = offer.For(f);
                return new GameFriend(f.KeyId, f.Name, GameState(f.State), FriendRows.Line(f.Status), can, can && offer.Restarts,
                    offer.ShowsWhy(f) ? GuestInvites.GameWord(offer.Why) : "");
            })
            .ToList();
    }

    /// <summary>The file's bytes (System.Text.Json, default escaping: non-ASCII as \uXXXX, which the game's parser reads).</summary>
    public static byte[] SerializeFriends(IEnumerable<GameFriend> rows)
    {
        var list = new JsonArray();
        foreach (var r in rows.Take(MaxFriends))
        {
            if (FriendCrypto.KeyIdOf(r.Id) == null) throw new ArgumentException("not a key id");
            var row = new JsonObject { ["id"] = r.Id, ["name"] = NameRules.Clean(r.Name), ["state"] = r.State, ["line"] = r.Line, ["can_invite"] = r.CanInvite };
            if (r.Restart) row["restart"] = true;
            if (r.Why.Length > 0) row["why"] = r.Why;
            list.Add(row);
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
        GameCommandQueue.For(_userDir).Clear(this);
        try { File.Delete(Path.Combine(_userDir, FriendsFile)); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }

    // ---------------------------------------------------------------- party_requests.json

    /// <summary>The valid entries of a request file, in order. An entry with a bad id, type, kind, answer or key id is skipped.</summary>
    public static IReadOnlyList<GameRequest> ParseRequests(ReadOnlySpan<byte> json)
    {
        var list = new List<GameRequest>();
        if (json.Length == 0 || json.Length > MaxRequestsBytes) return list;
        if (StrictJson.ParseNode(json, MaxRequestsBytes, 4) is not { } o || o["items"] is not JsonArray items) return list;
        static string S(JsonObject item, string key) => StrictJson.NodeStr(item[key]) ?? "";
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

    /// <summary>A YES / NO question in game, into the game's command queue.</summary>
    public void Ask(string id, string kind, string who, string target = "", int count = 0, bool install = false, string via = "") =>
        PartyCommandWriter.WriteBytes(_userDir, PartyCommandWriter.SerializeAsk(id, kind, who, target, count, install, via), this);

    public void CancelAsk(string id) => PartyCommandWriter.WriteBytes(_userDir, PartyCommandWriter.SerializeCancelAsk(id), this);

    /// <summary>Another command through the same queue (e.g. new_code); not the bridge's: it stays when the bridge stops.</summary>
    public void Command(PartyAction action) => PartyCommandWriter.Write(_userDir, action);

    /// <summary>The commands not acknowledged by the game yet (all writers').</summary>
    public int Queued => GameCommandQueue.For(_userDir).Count;

    /// <summary>Drops what the game acknowledged, sends again what it lost (the queue's timer does this too). True when it wrote.</summary>
    public bool Pump() => GameCommandQueue.For(_userDir).Pump();
}
