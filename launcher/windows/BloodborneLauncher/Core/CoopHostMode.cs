namespace BloodborneLauncher.Core;

/// <summary>The host's visibility and network settings, applied only after a user choice.
/// <para>Who can join (user, 10 Dec 2026, DECISIONS "replaces the same day's Who can join selector"): an <b>Online</b> party is
/// always listed (the Internet lobby, the LAN announce and, on the Nightwatch VPN route, the VPN lobby) and always open to
/// friends; its password, if any, is the only gate, and friends type it too (only an invite skips it). <b>VPN / LAN</b> keeps
/// its "Show my party in the lobby browser" switch (<see cref="LanListedKey"/>, settings.json) and "Friends can see and
/// join my party" (friends_open).</para></summary>
public static class CoopHostMode
{
    /// <summary>The VPN / LAN party type's "Show my party in the lobby browser" ("1" / "0"). It was bbport.ini party_discovery,
    /// which an Online party now always sets on, so the VPN / LAN choice is kept here (settings_rev 8, <see cref="MigrateLanListed"/>).</summary>
    public const string LanListedKey = "party_lan_listed";
    public const string FriendsOpenKey = "friends_open";
    /// <summary>"Appear offline" on the profile card ("1"), kept across restarts: friends see this player offline, the party
    /// has no lobby row, and only players it invites can join (an invite carries the code and the password).</summary>
    public const string AppearOfflineKey = "friends_appear_offline";

    public static bool AppearOffline(LauncherSettings s) => s.Bool(AppearOfflineKey);

    /// <summary>A host that appears offline while online features are on: its party is in no public list.</summary>
    public static bool HiddenHost(LauncherSettings s) => AppearOffline(s) && s.Bool(Online.OnlineService.SettingKey);

    /// <summary>Is the party listed? Online: always. VPN / LAN: its switch.</summary>
    public static bool Listed(LauncherSettings s) => !HostTypes.IsLan(s) || LanListed(s);

    public static bool LanListed(LauncherSettings s) => s.Str(LanListedKey) != "0";

    /// <summary>Do friends see Join (the status carries the code or the lock)? Online: always. VPN / LAN: its switch.</summary>
    public static bool FriendsOpen(LauncherSettings s) => !HostTypes.IsLan(s) || SeamlessSettings.Flag(s, FriendsOpenKey);

    /// <summary>The one-time move of the VPN / LAN switch out of bbport.ini (settings_rev 8, keyed on the key being missing, so
    /// a settings file another install's launcher moved already, or one that ran rev 8 before this step, is handled once):
    /// the install's party_discovery as it is (default on). True when it changed.</summary>
    public static bool MigrateLanListed(LauncherSettings s, string iniDiscovery)
    {
        if (s.Str(LanListedKey).Length > 0) return false;
        s.Set(LanListedKey, iniDiscovery == "0" ? "0" : "1");
        return true;
    }

    /// <param name="vpnLobby">false for a host that appears offline: the game does not post the party to the Nightwatch
    /// VPN's lobby either (the game reads this at its start).</param>
    public static void Apply(bool isPublic, bool show, string currentVpnPref, Action<string, string> setIni, bool vpnLobby = true)
    {
        setIni("party_vpn_lobby", isPublic && show && vpnLobby ? "1" : "0");
        setIni("party_discovery", show ? "1" : "0");
        setIni("party_open", show ? "1" : "0");
        setIni("party_vpn", isPublic || string.IsNullOrEmpty(currentVpnPref) || currentVpnPref == "off" ? "auto" : currentVpnPref);
    }

    /// <summary>The party type is per user but these settings are per install: a folder the launcher never set them in (a new
    /// install, or an update) shows the party while the game keeps it closed. Show and open are always written together, so
    /// a difference means that, as does a lobby flag that does not follow them; true when it was repaired.</summary>
    public static bool Repair(bool isPublic, Func<string, string, string> get, Action<string, string> setIni) =>
        Repair(isPublic, get("party_discovery", "1") == "1", get, setIni);

    /// <summary>At a host's game start: the install's ini made to say what <paramref name="show"/> (<see cref="Listed"/>)
    /// says, with open and the VPN lobby flag following it. party_invaders is never touched (the in-game menu sets it).</summary>
    public static bool Repair(bool isPublic, bool show, Func<string, string, string> get, Action<string, string> setIni, bool vpnLobby = true)
    {
        var want = show ? "1" : "0";
        // The lobby flag follows Show too (its own switch is gone, user 4 Nov): an old off left the party out of the list.
        var lobby = isPublic && show && vpnLobby ? "1" : "0";
        if (get("party_discovery", "1") == want && get("party_open", "0") == want && get("party_vpn_lobby", "0") == lobby) return false;
        Apply(isPublic, show, get("party_vpn", "auto"), setIni, vpnLobby);
        return true;
    }

    public static bool MatchesSearch(string name, string search) =>
        name.Contains(search.Trim(), StringComparison.OrdinalIgnoreCase);
}
