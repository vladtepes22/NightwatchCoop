using System.IO;
using System.Text.Json;

namespace BloodborneLauncher.Core.Online;

/// <summary>The commands the game takes from party_command.json (engine/gpu/shim/seamless_launcher.cpp Poll).</summary>
public enum PartyAction { Leave, Rejoin, Quit, Kick, AddGuestCode, AddRelayCode }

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

    /// <summary>Guest: a member's relay code that came from the network, already checked (<see cref="EndpointRules.AcceptRelayCode"/>).</summary>
    public static void AddRelayCode(string userDir, GuestEndpoint member)
    {
        if (member.Kind != CodeKind.Guest4) throw new ArgumentException("a relay code is a BBG1 code");
        Write(userDir, PartyAction.AddRelayCode, member.Code);
    }

    // property order and names are the file format: action first, then name
    private sealed record Command(string action, string name);
}
