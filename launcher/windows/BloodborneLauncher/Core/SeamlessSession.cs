using System.Diagnostics;
using System.IO;
using System.Text.Json;

namespace BloodborneLauncher.Core;

public static class SeamlessSession
{
    /// <summary>One member of party_status.json; addr: on the host, the address a connected member's link comes from ("" for
    /// itself, a lost slot, or on a guest), the online features' member check (Online.MemberRules); chalice: on the local member in a
    /// Chalice Dungeon, the chalice's goods id when the game knows it (0: none or unknown).</summary>
    public sealed record Member(string name, bool connected, bool in_world, bool local, int ping_ms, string area, string addr = "", uint chalice = 0);
    /// <summary>party_status.json as the game writes it every 500 ms (seamless_launcher.cpp); reach: the host's hosting check
    /// (open / cone / hard / blocked, "" unknown); ng: the NG cycle of the world this player is in (0 = NG, 1..7 = NG+n, -1
    /// unknown; a guest in the host's world reads the host's). The relay of last resort (engine party/online_relay.h): path
    /// "relay" while it carries a guest's link; relay: a guest's outcome (off / unavailable / trying / worked / failed) or a
    /// host's state (off / unavailable / registering / registered / failed); relay_guests: a host's relayed guests now. max: the party's size limit, host included (a guest's from the host; 0 unknown).</summary>
    public sealed record Status(string role, string state, string detail, string network, string @event, string alert, string guest_code, Member[] members,
        string reach = "", int ng = -1, string path = "", string relay = "", int relay_guests = 0, int invaders = 0, int max = 0);

    public static Status? Read(LauncherSettings settings) => Read(GameEnvironment.UserDir(settings));

    /// <summary>The game's status in a user folder; null when there is none, it is older than 5 s, over 64 KiB or unreadable.</summary>
    public static Status? Read(string userDir)
    {
        var path = Path.Combine(userDir, "party_status.json");
        try
        {
            var info = new FileInfo(path);
            if (!info.Exists || info.Length > 64 * 1024 || DateTime.UtcNow - info.LastWriteTimeUtc > TimeSpan.FromSeconds(5)) return null;
            return JsonSerializer.Deserialize<Status>(File.ReadAllText(path));
        }
        catch (Exception) { return null; }  // any content: no status, never a throw (review T4)
    }

    public static void Command(LauncherSettings settings, string action, string name = "")
    {
        if (!Workspace.Current.Game.Running) throw new InvalidOperationException("Start the game first.");
        PostCommand(GameEnvironment.UserDir(settings), action, name);
    }

    /// <summary>party_command.json through <see cref="Online.PartyCommandWriter"/>: only the game's fixed action names. The
    /// pasted-code callers pass the clipboard text as before (the game picks the codes out of it).</summary>
    internal static void PostCommand(string user, string action, string name = "")
    {
        var known = Online.PartyCommandWriter.Parse(action) ?? throw new ArgumentException("unknown party command: " + action);
        Online.PartyCommandWriter.Write(user, known, name);
    }

    public static async Task<string> SaveTool(LauncherSettings settings, string action, params string[] extra)
    {
        var games = ProcessTree.GamesIn(Paths.EngineDir);
        var running = games.Length > 0;
        foreach (var game in games) game.Dispose();
        if (Workspace.Current.Game.Running || running)
            throw new InvalidOperationException("Stop the game before checking or changing saves.");
        return await RunSaveTool(GameEnvironment.UserDir(settings), action, extra);
    }

    /// <summary>Runs party_save_tool.py `action` on the user folder `user` (the game must not run).</summary>
    internal static Task<string> RunSaveTool(string user, string action, params string[] extra) =>
        RunScript("party_save_tool.py", user, action, extra);

    /// <summary>party_offline_tool.py `action` (list, copy): a party character into the single-player folder. The game must not run.</summary>
    public static async Task<string> OfflineTool(LauncherSettings settings, string action, params string[] extra)
    {
        var games = ProcessTree.GamesIn(Paths.EngineDir);
        var running = games.Length > 0;
        foreach (var game in games) game.Dispose();
        if (Workspace.Current.Game.Running || running)
            throw new InvalidOperationException("Stop the game before checking or changing saves.");
        return await RunScript("party_offline_tool.py", GameEnvironment.UserDir(settings), action, extra);
    }

    private static async Task<string> RunScript(string script, string user, string action, string[] extra)
    {
        var start = new ProcessStartInfo(Paths.SeamlessPython)
        {
            UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardOutput = true, RedirectStandardError = true,
            WorkingDirectory = Paths.PortDir
        };
        start.Environment["PYTHONUTF8"] = "1";
        start.ArgumentList.Add(Path.Combine(Paths.SeamlessScripts, script));
        start.ArgumentList.Add(action);
        start.ArgumentList.Add(user);
        foreach (var argument in extra) start.ArgumentList.Add(argument);
        using var process = Process.Start(start) ?? throw new IOException("Could not start the save tool.");
        var output = process.StandardOutput.ReadToEndAsync();
        var error = process.StandardError.ReadToEndAsync();
        await process.WaitForExitAsync();
        var text = await output;
        var failure = await error;
        if (process.ExitCode != 0) throw new IOException(failure.Trim());
        return text.Trim();
    }
}
