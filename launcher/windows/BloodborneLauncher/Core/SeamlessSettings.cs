using System.IO;
using System.Text.RegularExpressions;

namespace BloodborneLauncher.Core;

public static partial class SeamlessSettings
{
    /// <summary>The launcher's own co-op switches (settings.json; bb-start reads them, not the game).</summary>
    public static readonly (string Key, string Environment, string Label)[] Switches =
    {
        ("party_restart", "BB_PARTY_RESTART", L.T("Restart and rejoin after a crash")),
    };

    /// <summary>The game's co-op switches. They live in bbport.ini, where the game's own menu
    /// (System > Party rules / My party) changes them too, and the game reads them from there. Until
    /// 0.2.2 beta 2 the launcher kept them in settings.json and passed them as BB_PARTY_* variables,
    /// which win over the ini: a change made in the game was undone at the next start.</summary>
    public static readonly (string Key, string Label)[] GameSwitches =
    {
        ("party_grant_bells", L.T("Grant co-op bells")),
        ("party_open_world", L.T("Remove multiplayer barriers")),
        ("party_guest_respawn", L.T("Guest respawn")),
        ("party_guest_refill", L.T("Refill guest supplies")),
        ("party_chalice_rejoin", L.T("Stay in Chalice Dungeons")),
        ("party_guest_mark", L.T("Guests can use Hunter's Mark")),
        ("party_full_rewards", L.T("Full Blood Echo rewards")),
        ("party_items", L.T("Key items for every player")),
        ("party_progress", L.T("Shared progression")),
        ("party_progress_npc", L.T("Shared NPC quest choices")),
        ("party_story", L.T("Shared story and endings")),
        ("party_story_mirror", L.T("Cutscenes for every player")),
    };

    /// <summary>The game's own switches that stay each player's own choice (bbport.ini): what reaches your own
    /// save or items. The rest of <see cref="GameSwitches"/> are the host's rules (session rules the host decides
    /// for the party, 0.7.5); a guest follows the host's values, sent on connect.</summary>
    public static readonly string[] OwnSwitches =
    {
        "party_grant_bells", "party_progress", "party_progress_npc", "party_story",
    };

    /// <summary>The start-up rules the host compares with every guest's: the game reads them once at start, and the
    /// host refuses a guest whose values differ ("set X like the host"); a refused guest takes the host's (TakeHostStartupRules).
    /// Key, default; party_start is the launcher's own variable (BB_PARTY_START), the others live in bbport.ini.</summary>
    public static readonly (string Key, string Default)[] StartupRules =
    {
        ("party_guest_lamps", "1"), ("party_guest_mark", "1"), ("party_full_rewards", "1"),
        ("party_guest_insight", "parity"), ("party_start", "prologue_solo"), ("party_items", "1"),
    };

    /// <summary>A start-up rule's name as the launcher shows it (StartupRows).</summary>
    public static string StartupRuleLabel(string key) => key switch
    {
        "party_guest_lamps" => L.T("Guests use lamps"),
        "party_guest_mark" => L.T("Guests can use Hunter's Mark"),
        "party_full_rewards" => L.T("Full Blood Echo rewards"),
        "party_guest_insight" => L.T("Insight for bosses"),
        "party_start" => L.T("Party starts"),
        "party_items" => L.T("Key items for every player"),
        _ => key,
    };

    /// <summary>The host's start-up rules named in its refusal text (identity_mismatch in party_link.cpp, names and values
    /// from JoinRulesTag in party_balance_rules.cpp: change both together): key -> value as stored. Empty when none.</summary>
    public static Dictionary<string, string> StartupRulesFromRefusal(string? text)
    {
        var rules = new Dictionary<string, string>();
        foreach (Match match in Regex.Matches(text ?? "", "set \"([^\"]+)\" like the host \\(host: (.+?), yours: "))
        {
            var key = match.Groups[1].Value switch
            {
                "Guests use lamps" => "party_guest_lamps",
                "Guests can use Hunter's Mark" => "party_guest_mark",
                "Full rewards for guests" => "party_full_rewards",
                "Insight for bosses" => "party_guest_insight",
                "Party starts" => "party_start",
                "Key items for every player" => "party_items",
                _ => "",
            };
            var value = (key, match.Groups[2].Value) switch
            {
                ("party_guest_lamps" or "party_guest_mark" or "party_full_rewards" or "party_items", "on") => "1",
                ("party_guest_lamps" or "party_guest_mark" or "party_full_rewards" or "party_items", "off") => "0",
                ("party_guest_insight", "Same as the host") => "parity",
                ("party_guest_insight", "Full bonus") => "full",
                ("party_guest_insight", "Game's own (+1)") => "0",
                ("party_start", "Right away") => "immediate",
                ("party_start", "After the prologue") => "prologue_solo",
                _ => "",
            };
            if (value.Length > 0) rules[key] = value;
        }
        return rules;
    }

    /// <summary>A guest the host refused for its start-up rules: stores the host's values named in the refusal (party
    /// status detail and alert). True when one changed, so the game has to restart to join.</summary>
    public static List<string> TakeHostStartupRules(LauncherSettings s, IniFile ini, SeamlessSession.Status? status)
    {
        var changed = new List<string>();
        if (status is not { role: "guest" } || s.Str("party_mode") != "join") return changed;
        foreach (var (key, value) in StartupRulesFromRefusal(status.detail + "\n" + status.alert))
        {
            if (StartupValue(key, key == "party_start" ? s.Str(key) : ini.Get(key, "")) == value) continue;
            if (key == "party_start") s.Set(key, value);
            else ini.Set(key, value);
            changed.Add(key);
        }
        return changed;
    }

    /// <summary>One start-up rule's value as the host compares it: a switch is "1" or "0", Insight "parity", "full" or
    /// "0", the party start "prologue_solo" or "immediate"; anything else counts as the default.</summary>
    public static string StartupValue(string key, string? raw)
    {
        var value = (raw ?? "").Trim();
        return key switch
        {
            "party_guest_insight" => value is "full" or "0" ? value : "parity",
            "party_start" => value == "immediate" ? "immediate" : "prologue_solo",
            _ => value is "0" or "false" or "off" ? "0" : "1",
        };
    }

    /// <summary>Carries an older launcher's choices for <see cref="GameSwitches"/>, the DHT rendezvous
    /// and the guest Insight mode from settings.json into bbport.ini, once (only keys the ini doesn't have yet).
    /// True when something moved.</summary>
    public static bool MoveToIni(LauncherSettings s, IniFile ini)
    {
        var moved = false;
        foreach (var (key, _) in GameSwitches)
        {
            if (ini.Raw(key) != null || !s.All.Any(item => item.Key == key)) continue;
            ini.Set(key, s.Bool(key) ? "1" : "0");
            moved = true;
        }
        // The DHT rendezvous (System > Party network "Find via public DHT"), off by default.
        if (ini.Raw("party_rendezvous") == null && s.All.Any(item => item.Key == "party_rendezvous"))
        {
            ini.Set("party_rendezvous", s.Bool("party_rendezvous") ? "1" : "0");
            moved = true;
        }
        if (ini.Raw("party_guest_insight") == null && s.Str("party_guest_insight") is "full" or "0")
        {
            ini.Set("party_guest_insight", s.Str("party_guest_insight"));
            moved = true;
        }
        return moved;
    }

    public static bool Enabled(LauncherSettings s) => s.Str("party_mode") is "host" or "join";
    public static bool Flag(LauncherSettings s, string key, bool fallback = true) =>
        s.All.Any(item => item.Key == key) ? s.Bool(key) : fallback;

    public static string SanitizeName(string value) => Regex.Replace(value, "[^A-Za-z0-9_-]", "_")[..Math.Min(16, value.Length)];

    /// <summary>A name needs a Latin letter or digit: underscores and hyphens alone (what a name in other scripts
    /// becomes) say nothing to the other players.</summary>
    public static bool HasLatin(string value) => Regex.IsMatch(value, "[A-Za-z0-9]");

    public static string HunterName() => "hunter_" + Random.Shared.Next(10000).ToString("D4");

    /// <summary>The name a player gets before picking one. Never the Windows user name: the lobby and the friends
    /// column show hosts under the party name.</summary>
    public static string DefaultName() => "Hunter-" + Random.Shared.Next(0x10000).ToString("x4");

    /// <summary>A stored name that 0.3.2 and earlier made from the Windows user name (11 characters + '-' + 4 hex
    /// digits): it counts as unset.</summary>
    public static bool IsUserDerivedName(string name, string user)
    {
        var stem = SanitizeName(user);
        stem = stem[..Math.Min(11, stem.Length)];
        return stem.Length > 0 && stem != "Hunter" && Regex.IsMatch(name, "^" + Regex.Escape(stem) + "-[0-9a-f]{4}$");
    }

    /// <summary>No name of the player's own is stored: the next read makes a default one.</summary>
    public static bool NameIsUnset(LauncherSettings s) =>
        SanitizeName(s.Str("party_name")).Length == 0 || IsUserDerivedName(s.Str("party_name"), Environment.UserName);

    public static string Name(LauncherSettings s)
    {
        var name = NameIsUnset(s) ? "" : s.Str("party_name");
        var clean = SanitizeName(name);
        if (clean.Length > 0)
        {
            if (!HasLatin(clean)) clean = HunterName();
            if (clean != name) s.Set("party_name", clean);
            return clean;
        }
        name = DefaultName();
        s.Set("party_name", name);
        return name;
    }

    /// <summary>0.3.4 took 9308 as a party port, and its own "Move" fix saved it when 9307 was busy; it is the discovery
    /// port and is refused now (<see cref="Validate"/>). A saved one is changed once to the default, as the engine reads it;
    /// one typed afterwards gets the message. True when the port was changed.</summary>
    public static bool MoveDiscoveryPort(LauncherSettings s)
    {
        if (s.Bool(DiscoveryPortMarker)) return false;
        s.Set(DiscoveryPortMarker, true);
        if (!int.TryParse(s.Str("party_port"), out var port) || port != PartyDiscovery.Port) return false;
        s.Set("party_port", NetworkRoute.DefaultPort.ToString());
        return true;
    }

    private const string DiscoveryPortMarker = "party_port_9308_moved";

    /// <summary>The password is optional for everyone: a host without one is joined by its party code, or by plain address
    /// when it shows the party (bbport.ini party_open). Only a password of nothing but spaces is refused.</summary>
    public static string? Validate(LauncherSettings s)
    {
        if (!Enabled(s)) return null;
        if (!Regex.IsMatch(Name(s), "^[A-Za-z0-9_-]{1,16}$"))
            return L.T("Your name must contain 1–16 letters, numbers, underscores or hyphens.");
        if (s.Str("party_mode") != "join" && Password(s).Length > 0 && Password(s).Trim().Length == 0)
            return L.T("Set a party password first: the host and every guest use the same one.");
        if (s.Str("party_port").Length > 0 &&
            (!int.TryParse(s.Str("party_port"), out var port) || port is < 1 or > 65535))
            return L.T("Party port must be between 1 and 65535.");
        if (int.TryParse(s.Str("party_port"), out var taken) && taken == PartyDiscovery.Port)
            return L.F($"Port {PartyDiscovery.Port} is used to find parties on your network. Choose another party port.");
        if (s.Str("party_mode") == "join" && Code(s).Trim().Length == 0)
            return L.T("Enter the host's party code or address before joining.");
        var code = Code(s);
        if (code.Any(char.IsControl) || code.Length > 512)
            return L.T("The party code or address contains invalid characters.");
        return null;
    }

    /// <summary>A join the launcher starts with a code of its own, for the one start it is set around: the code and the
    /// password stay in memory and go to the game's environment, never into the saved settings.</summary>
    public static (string Code, string Password)? PendingJoin { get; set; }
    public static JoinOverrides PendingOff { get; set; }

    /// <summary>The start PendingJoin is set around joins as an invader (visy 0.7.8 invasions, docs/party/invasions.md): the
    /// game gets BB_PARTY_INVADE=1 and no password (an invader never sends one; the host's Allow invaders admits it).</summary>
    public static bool PendingInvade { get; set; }
    /// <summary>With <see cref="PendingInvade"/>: the relay of last resort for this invasion, from the host's invade answer
    /// (a party with a password: no party code, so no party key for the relay). This start only; never saved or logged.</summary>
    public static Online.Lobby.LobbyRelayPass? PendingInvadeRelay { get; set; }

    /// <summary>The host's options a Join row, a friend's status or an invite told, for this start only (BB_PARTY_MAX above
    /// all: the host refuses a guest that starts with another player limit); saved settings stay the guest's for hosting.</summary>
    public static Dictionary<string, string>? PendingHostOptions { get; set; }

    /// <summary>The options of a party heard on the local network that a typed host code or address points at
    /// (<see cref="PartyDiscovery.HeardOptions"/>), for a join started with Play: a party code itself carries no player
    /// limit. The Play page sets it; null: nothing is heard.</summary>
    public static Func<string, Dictionary<string, string>?>? HeardHostOptions { get; set; }

    /// <summary>Variables for the one start this is set around, applied last (a restart as host, friends.md D).</summary>
    public static Dictionary<string, string>? PendingEnv { get; set; }

    /// <summary>The host the game joins.</summary>
    public static string Code(LauncherSettings s) => PendingJoin?.Code ?? s.Str("party_code");

    /// <summary>The password the game gets: a guest's is the one remembered for the host it joins.</summary>
    public static string Password(LauncherSettings s) =>
        s.Str("party_mode") != "join" ? s.PartyPassword : PendingJoin?.Password ?? s.JoinPassword(s.Str("party_code"));

    /// <param name="forStart">true for a real game start (GameRunner). false for a look at the variables only (the party
    /// hashes ask for them on every lobby refresh): nothing is consumed or remembered then (the refused join's
    /// party_adopt.txt stays for the real start, the join to repeat is not replaced, no question id is made).</param>
    public static void Apply(LauncherSettings s, Dictionary<string, string> env, bool forStart = true)
    {
        env["BB_PARTY"] = Enabled(s) ? s.Str("party_mode") : "off";
        env["BB_PARTY_AUTOCONTINUE"] = "0";
        env["BB_PARTY_RESTARTED"] = "0";
        if (!Enabled(s)) return;
        env["BB_ONLINE"] = "0";
        env["BB_PARTY_NAME"] = Name(s);
        env["BB_PARTY_PORT"] = s.Str("party_port") is { Length: > 0 } port ? port : "9307";
        env["BB_PARTY_CODE"] = Code(s).Trim();
        env["BB_PARTY_PASSWORD"] = Password(s);
        env["BB_PARTY_MAX"] = PartyDiscovery.PartySize(int.TryParse(s.Str("party_max"), out var max) ? max : 0) ?? "3";
        env["BB_PARTY_UPNP"] = Flag(s, "party_upnp") ? "1" : "0";
        env["BB_PARTY_STUN"] = s.Str("party_stun");
        env["BB_PARTY_PUBLIC_ADDR"] = s.Str("party_mode") == "host" ? s.Str("party_public_addr") : "";
        env["BB_PARTY_SAVE"] = "separate";
        env["BB_PARTY_START"] = s.Str("party_start") == "immediate" ? "immediate" : "prologue_solo";
        env["BB_SAVE_BACKUP_MINUTES"] = s.Str("party_backup_minutes") is { Length: > 0 } minutes ? minutes : "10";
        env["BB_SAVE_BACKUP_KEEP"] = s.Str("party_backup_keep") is { Length: > 0 } keep ? keep : "10";
        env["BB_PARTY_SEAMLESS"] = "1";
        env["BB_PARTY_DIRECT_SUMMON"] = "1";
        env["BB_PARTY_AUTO"] = "1";
        env["BB_RELAUNCH_LOOP"] = "1";
        env["BB_PARTY_LOG"] = s.Str("party_log");
        // The Nightwatch relay as a join's last measure (Host and Join; off while online features are off).
        env[Online.RelayOption.Env] = Online.RelayOption.On(s) ? "1" : "0";
        foreach (var option in Switches) env[option.Environment] = Flag(s, option.Key) ? "1" : "0";
        env[Online.RelayOption.Env] = Online.RelayOption.On(s) ? "1" : "0";  // the relay of last resort (RelayOption.cs)
        var hostOptions = s.Str("party_mode") == "join" ? ApplyHostOptions(s, env, consume: forStart) : null;
        if (PendingInvade && PendingJoin != null)
        {
            env["BB_PARTY_INVADE"] = "1";  // this start only, never saved
            env["BB_PARTY_PASSWORD"] = "";
            if (PendingInvadeRelay is { } pass && Online.RelayOption.On(s))
            {
                // engine party/online_relay.h: the token opens a session at the relay, the key is this invader's alone
                env["BB_PARTY_RELAY_ADDR"] = pass.Addr;
                env["BB_PARTY_RELAY_TOKEN"] = pass.Token;
                env["BB_PARTY_RELAY_KEY"] = pass.Key;
            }
        }
        // The engine holds Max players at 4 unless the large-party seats are on: 5 seats (=1) or the 6-seat patch set
        // (=2), from the size this start really uses (a guest's comes from the host).
        env["BB_PARTY_LARGE"] = LargeParty(env["BB_PARTY_MAX"]);
        // The host this start joins, for a join again after building the host's world (WorldRejoin); not for an invasion.
        // The host's options go with it: the join again starts with the same ones.
        if (!forStart) { }
        else if (s.Str("party_mode") == "join" && !(PendingInvade && PendingJoin != null)) WorldRejoin.Started(Code(s).Trim(), Password(s), hostOptions, PendingOff);
        else WorldRejoin.Forget();
        // Online features (friends.md F): a join with an Internet party code lets the title say when the host isn't hosting.
        if (forStart && s.Str("party_mode") == "join" && !(PendingInvade && PendingJoin != null))
            foreach (var (key, value) in Online.Move.MoveEnv.ForStart(env["BB_PARTY_CODE"])) env[key] = value;
        if (PendingEnv is { } extra)
            foreach (var (key, value) in extra) env[key] = value;
    }

    /// <summary>BB_PARTY_LARGE for a party size: "1" for 5 players, "2" for 6, else "0".</summary>
    public static string LargeParty(string max) => max == "6" ? "2" : max == "5" ? "1" : "0";

    /// <summary>A join starts with the host's options, never the guest's own player limit where the host's is known: the
    /// ones the join's row, status or invite told (<see cref="PendingHostOptions"/>), else the ones of the heard party the
    /// typed code points at (<see cref="HeardHostOptions"/>), else the ones a refused join left in party_adopt.txt (ignored
    /// after two days). A real start (<paramref name="consume"/>) removes that file. Returns what was applied, or null. The
    /// guest's saved settings are not changed.</summary>
    private static Dictionary<string, string>? ApplyHostOptions(LauncherSettings s, Dictionary<string, string> env, bool consume)
    {
        var file = Path.Combine(GameEnvironment.UserDir(s), "party_adopt.txt");
        var options = PendingHostOptions;
        if (options == null && PendingJoin == null && Code(s).Trim() is { Length: > 0 } typed)
        {
            try { options = HeardHostOptions?.Invoke(typed); }
            catch (Exception e) when (e is InvalidOperationException or ArgumentException) { }
        }
        try
        {
            if (File.Exists(file))
            {
                if (options == null && DateTime.UtcNow - File.GetLastWriteTimeUtc(file) <= TimeSpan.FromDays(2))
                    options = PartyDiscovery.ParseAdopt(File.ReadAllText(file));
                if (consume) File.Delete(file);
            }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        if (options == null || options.Count == 0) return null;
        foreach (var (key, value) in options) env[key] = value;
        return options;
    }
}
