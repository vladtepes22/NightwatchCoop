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
}
