using System.IO;
using System.Text.Json;

namespace BloodborneLauncher.Core.Online;

/// <summary>The commands the game takes from party_command.json (engine/gpu/shim/seamless_launcher.cpp Poll).</summary>
public enum PartyAction { Leave, Rejoin, Quit, Kick, AddGuestCode, AddRelayCode, NewCode }

/// <summary>Writes party_command.json, the launcher -> game command file: {"action": fixed name, "name": value}, serialised by
/// System.Text.Json (never built from strings), written to a temp file and renamed over the old one so the game never reads
/// half a file. The game reads it at most every 500 ms, ignores a file of 4096 bytes or more and deletes it after reading.
///
/// Values that came from the network go through the typed methods only (<see cref="AddGuestCode"/>, <see cref="AddRelayCode"/>):
/// they take an endpoint that already passed <see cref="EndpointRules"/> and write its canonical code, never the text it
/// arrived as. Never a path, URL, file name or command line.</summary>
public static class PartyCommandWriter
{
    public const string FileName = "party_command.json";
    public const int MaxBytes = 4095;  // the game reads files below 4096 bytes

    public static string ActionName(PartyAction action) => action switch
    {
        PartyAction.Leave => "leave",
        PartyAction.Rejoin => "rejoin",
        PartyAction.Quit => "quit",
        PartyAction.Kick => "kick",
        PartyAction.AddGuestCode => "add_guest_code",
        PartyAction.AddRelayCode => "add_relay_code",
        PartyAction.NewCode => "new_code",
        _ => throw new ArgumentOutOfRangeException(nameof(action)),
    };

    /// <summary>The action for a name the launcher used before this class existed; null for anything else.</summary>
    public static PartyAction? Parse(string action) =>
        Enum.GetValues<PartyAction>().Cast<PartyAction?>().FirstOrDefault(a => ActionName(a!.Value) == action);

    /// <summary>The file's bytes: {"action":"...","name":"..."} (System.Text.Json's default escaping, as before).</summary>
    public static byte[] Serialize(PartyAction action, string name)
    {
        var bytes = JsonSerializer.SerializeToUtf8Bytes(new Command(ActionName(action), name));
        if (bytes.Length > MaxBytes) throw new ArgumentException("the command is too long for the game to read");
        return bytes;
    }

    /// <summary>Writes the command into the game's user folder.</summary>
    public static void Write(string userDir, PartyAction action, string name = "")
    {
        var bytes = Serialize(action, name);
        var path = Path.Combine(userDir, FileName);
        var temp = path + ".tmp";
        File.WriteAllBytes(temp, bytes);
        File.Move(temp, path, true);
    }

    /// <summary>Host: a guest code that came from the network, already checked (<see cref="EndpointRules.AcceptGuestCode"/>).</summary>
    public static void AddGuestCode(string userDir, GuestEndpoint guest)
    {
        if (guest.Kind is not (CodeKind.Guest4 or CodeKind.Guest6)) throw new ArgumentException("not a guest code");
        Write(userDir, PartyAction.AddGuestCode, guest.Code);
    }

    /// <summary>Host: several checked guest codes in one command (the game splits the value at commas,
    /// party_runtime.cpp add_guest_code_text), so codes that arrive together are not lost to the one-file slot: the game
    /// reads the file at most every 500 ms and a second write before that replaces the first. Duplicates are dropped; at
    /// most <see cref="MaxCodesPerCommand"/> codes.</summary>
    public static void AddGuestCodes(string userDir, IEnumerable<GuestEndpoint> guests)
    {
        var codes = new List<string>();
        foreach (var guest in guests)
        {
            if (guest.Kind is not (CodeKind.Guest4 or CodeKind.Guest6)) throw new ArgumentException("not a guest code");
            if (!codes.Contains(guest.Code)) codes.Add(guest.Code);
        }
        if (codes.Count == 0) return;
        if (codes.Count > MaxCodesPerCommand) throw new ArgumentException("too many guest codes for one command");
        Write(userDir, PartyAction.AddGuestCode, string.Join(",", codes));
    }

    public const int MaxCodesPerCommand = 32;

    /// <summary>Guest: a member's relay code that came from the network, already checked (<see cref="EndpointRules.AcceptRelayCode"/>).</summary>
    public static void AddRelayCode(string userDir, GuestEndpoint member)
    {
        if (member.Kind != CodeKind.Guest4) throw new ArgumentException("a relay code is a BBG1 code");
        Write(userDir, PartyAction.AddRelayCode, member.Code);
    }

    /// <summary>Host: a new party secret now (party_runtime.cpp new_code_impl: the new code is live at once, party_secret.txt
    /// rewritten). Remove / block of a friend and the Host tab's "New party code" (friends-security.md 4 D).</summary>
    public static void NewCode(string userDir) => Write(userDir, PartyAction.NewCode);

    // ---------------------------------------------------------------- in-game questions (online features)

    /// <summary>The ask kinds the game knows (engine/gpu/shim/party/online_ask_rules.h ParseAskKind).</summary>
    public static readonly string[] AskKinds = { "move_host", "move_member", "invite", "invite_host", "come_along", "unreachable", "moved", "no_traffic", "drops" };

    /// <summary>The kinds an answer in party_requests.json may carry: the asks', plus the game's own "code_wait" (a restarted
    /// guest's wait for its code file ended without a code: it plays alone, party_runtime.cpp code_wait_alone).</summary>
    public static readonly string[] AnswerKinds = AskKinds.Append("code_wait").ToArray();

    /// <summary>A request id the game accepts and echoes: 8 to 32 characters of [0-9a-f] (online_ask_rules.h ValidId).</summary>
    public static bool ValidAskId(string? id) => id is { Length: >= 8 and <= 32 } && id.All(c => c is >= '0' and <= '9' or >= 'a' and <= 'f');

    /// <summary>{"action":"ask","id","kind","who","target","count","install"}: a YES / NO question in game, answered in
    /// party_requests.json. Names are the cleaned display names (the game cleans them again, at most 24 bytes).</summary>
    public static byte[] SerializeAsk(string id, string kind, string who, string target = "", int count = 0, bool install = false)
    {
        if (!ValidAskId(id)) throw new ArgumentException("not an ask id");
        if (!AskKinds.Contains(kind)) throw new ArgumentException("not an ask kind");
        if (count is < 0 or > 8) throw new ArgumentOutOfRangeException(nameof(count));
        var bytes = JsonSerializer.SerializeToUtf8Bytes(new AskCommand("ask", id, kind, NameRules.Clean(who), target.Length == 0 ? "" : NameRules.Clean(target), count, install));
        if (bytes.Length > MaxBytes) throw new ArgumentException("the command is too long for the game to read");
        return bytes;
    }

    /// <summary>{"action":"cancel_ask","id"}: the question goes away (an invite expired or was taken elsewhere).</summary>
    public static byte[] SerializeCancelAsk(string id)
    {
        if (!ValidAskId(id)) throw new ArgumentException("not an ask id");
        return JsonSerializer.SerializeToUtf8Bytes(new CancelCommand("cancel_ask", id));
    }

    /// <summary>{"action":"online_host","id","live"}: what the launcher sees of this join's host (friends-review T1): live =
    /// its hello is live, so the title's login dialog may offer the Nightwatch VPN; not live = "isn't hosting", and a login
    /// held for a move is released. <paramref name="joinId"/> is the run's BB_ONLINE_JOIN_ID.</summary>
    public static byte[] SerializeOnlineHost(string joinId, bool live)
    {
        if (!ValidAskId(joinId)) throw new ArgumentException("not an ask id");
        return JsonSerializer.SerializeToUtf8Bytes(new OnlineHostCommand("online_host", joinId, live));
    }

    /// <summary>Writes prepared command bytes (an ask or a cancel) the same atomic way.</summary>
    public static void WriteBytes(string userDir, byte[] bytes)
    {
        if (bytes.Length > MaxBytes) throw new ArgumentException("the command is too long for the game to read");
        var path = Path.Combine(userDir, FileName);
        var temp = path + ".tmp";
        File.WriteAllBytes(temp, bytes);
        File.Move(temp, path, true);
    }

    /// <summary>Guest: several checked relay codes in one command (the game splits the value at commas,
    /// party_netroute.cpp AddRelayText). Duplicates dropped; BBG1 only; at most <see cref="MaxCodesPerCommand"/>.</summary>
    public static void AddRelayCodes(string userDir, IEnumerable<GuestEndpoint> members)
    {
        var codes = new List<string>();
        foreach (var member in members)
        {
            if (member.Kind != CodeKind.Guest4) throw new ArgumentException("a relay code is a BBG1 code");
            if (!codes.Contains(member.Code)) codes.Add(member.Code);
        }
        if (codes.Count == 0) return;
        if (codes.Count > MaxCodesPerCommand) throw new ArgumentException("too many relay codes for one command");
        Write(userDir, PartyAction.AddRelayCode, string.Join(",", codes));
    }

    // property order and names are the file format: action first, then name
    private sealed record Command(string action, string name);
    private sealed record AskCommand(string action, string id, string kind, string who, string target, int count, bool install);
    private sealed record CancelCommand(string action, string id);
    private sealed record OnlineHostCommand(string action, string id, bool live);
}
