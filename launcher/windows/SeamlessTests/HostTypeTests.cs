using System.IO;
using BloodborneLauncher.Core;

/// <summary>The Host tab's party types "Online" and "Local" (user, 10 Dec 2026; "Local" was "VPN / LAN" until 11 Dec): the
/// settings_rev 8 migration, each case of work/renders/host-tab/README.md "Migration", the last-session reading it uses, and the
/// one-time removal of the old route's keys.</summary>
internal static class HostTypeTests
{
    private static void Check(bool ok, string what)
    {
        if (!ok) throw new InvalidOperationException("Host types: " + what);
    }

    internal static void Run()
    {
        Rule();
        Sessions();
        Settings();
        Console.WriteLine("PASS: Host types (Online / Local migration, last session route, old route keys removed)");
    }

    private static void Rule()
    {
        Check(IniFile.SettingsRev >= HostTypes.Rev && HostTypes.Rev == 8, "the migration is settings_rev 8");
        // Today's Nightwatch Online hosts ("1", or never picked: it was the default) become Online, whatever else they set.
        Check(HostTypes.Migrate("1", "auto", "", false) == HostTypes.Online, "Nightwatch Online -> Online");
        Check(HostTypes.Migrate("", "auto", "", false) == HostTypes.Online, "the old default (Nightwatch Online) -> Online");
        Check(HostTypes.Migrate("1", "Radmin VPN", "203.0.113.5", true) == HostTypes.Online, "Nightwatch Online with own-network facts -> Online");
        // Today's UPnP/VPN/LAN hosts stay on Local for an adapter in party_vpn, a public address, or a LAN / own-VPN session.
        Check(HostTypes.Migrate("0", "Radmin VPN", "", false) == HostTypes.Lan, "party_vpn names an adapter -> Local");
        Check(HostTypes.Migrate("0", "tailscale", "", false) == HostTypes.Lan, "any adapter name -> Local");
        Check(HostTypes.Migrate("0", "auto", "26.1.2.3:9307", false) == HostTypes.Lan, "a Host public address -> Local");
        Check(HostTypes.Migrate("0", "auto", "", true) == HostTypes.Lan, "last session over the LAN or an own VPN -> Local");
        // Everyone else hosted over the internet with UPnP: Online.
        Check(HostTypes.Migrate("0", "auto", "", false) == HostTypes.Online, "UPnP over the internet -> Online");
        Check(HostTypes.Migrate("0", "off", "  ", false) == HostTypes.Online, "route pinned to the internet -> Online");
        Check(HostTypes.Migrate("0", "", "", false) == HostTypes.Online, "empty party_vpn is automatic -> Online");
    }

    private static readonly string Internet = string.Join("\n",
        "[net] local address 192.168.1.20 on Ethernet [default route, gateway 192.168.1.1]; candidates: Ethernet; BB_PARTY_LOCAL_IP overrides",
        "[net] party host: context Host at 192.168.1.20:9307 (mapped 192.168.1.20:9307)",
        "[net] party host: context Friend at 10.0.0.7:9307 (mapped 198.51.100.7:40122)");

    private static void Sessions()
    {
        static bool? Of(string text) => HostTypes.OwnRouteSession(text.Split('\n'));
        Check(Of(Internet) == false, "a guest from the internet: no own route");
        Check(Of(Internet.Replace("mapped 198.51.100.7", "mapped 192.168.1.33")) == true, "a guest from the same LAN");
        Check(Of(string.Join("\n",
            "local address 26.10.0.5 on Radmin VPN [hosting over Radmin VPN, party_vpn=auto]; candidates: Radmin VPN",
            "party host: context Friend at 26.10.0.9:9307 (mapped 26.10.0.9:9307)")) == true, "hosting over Radmin");
        Check(Of("party host: context Host at 127.0.0.1:9307 (mapped 127.0.0.1:9307)") == false, "loopback is not a LAN guest");
        Check(Of(Internet.Replace("party host: context Friend at 10.0.0.7:9307 (mapped 198.51.100.7:40122)", "")) == false,
            "only the host's own game, at its own LAN address: no LAN guest");
        Check(Of("local address 192.168.1.20 on Ethernet [default route]; candidates: Ethernet\nnp: joined room 1 as member 2 with 1 peers") == null,
            "a guest's session is no host session");
        Check(Of("") == null, "an empty log");

        var dir = Path.Combine(Path.GetTempPath(), "nw-host-types-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(dir);
        try
        {
            var last = Path.Combine(dir, "last_session.log");
            Check(!HostTypes.LastSessionOwnRoute(last), "no logs");
            File.WriteAllText(last, "np: joined room 1 as member 2 with 1 peers\n");
            File.WriteAllText(Path.Combine(dir, "previous_session.log"), Internet.Replace("mapped 198.51.100.7", "mapped 192.168.1.33"));
            Check(HostTypes.LastSessionOwnRoute(last), "the last session joined: the newest host session is the previous one");
            File.WriteAllText(last, Internet);
            Check(!HostTypes.LastSessionOwnRoute(last), "the newest host session counts");
        }
        finally { Directory.Delete(dir, true); }
    }

    private static void Settings()
    {
        var dir = Path.Combine(Path.GetTempPath(), "nw-host-types-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(dir);
        try
        {
            var log = Path.Combine(dir, "last_session.log");
            LauncherSettings Old(string route, string publicAddr = "")
            {
                var s = new LauncherSettings();
                if (route.Length > 0) s.Set(HostTypes.OldTypeKey, route);
                if (publicAddr.Length > 0) s.Set("party_public_addr", publicAddr);
                return s;
            }
            var online = Old("1");
            Check(HostTypes.MigrateSettings(online, "auto", log) && online.Str(HostTypes.TypeKey) == HostTypes.Online, "Nightwatch Online -> Online");
            var upnp = Old("0");
            Check(HostTypes.MigrateSettings(upnp, "auto", log) && upnp.Str(HostTypes.TypeKey) == HostTypes.Online, "UPnP -> Online");
            var pinned = Old("0");
            Check(HostTypes.MigrateSettings(pinned, "Hamachi", log) && pinned.Str(HostTypes.TypeKey) == HostTypes.Lan, "pinned own VPN -> Local");
            var address = Old("0", "26.1.2.3");
            Check(HostTypes.MigrateSettings(address, "auto", log) && address.Str(HostTypes.TypeKey) == HostTypes.Lan, "public address -> Local");
            File.WriteAllText(log, Internet.Replace("mapped 198.51.100.7", "mapped 192.168.1.33"));
            var lanSession = Old("0");
            Check(HostTypes.MigrateSettings(lanSession, "auto", log) && lanSession.Str(HostTypes.TypeKey) == HostTypes.Lan, "LAN session -> Local");
            var nwWithLanLog = Old("1");
            Check(HostTypes.MigrateSettings(nwWithLanLog, "auto", log) && nwWithLanLog.Str(HostTypes.TypeKey) == HostTypes.Online,
                "a Nightwatch Online host's log does not matter");
            var fresh = Old("");
            Check(HostTypes.MigrateSettings(fresh, "auto", log) && fresh.Str(HostTypes.TypeKey) == HostTypes.Online, "a new player: Online");
            // Once per player: a type already there (another install's launcher, or the player's own pick) stays.
            lanSession.Set(HostTypes.TypeKey, HostTypes.Online);
            Check(!HostTypes.MigrateSettings(lanSession, "Radmin VPN", log) && lanSession.Str(HostTypes.TypeKey) == HostTypes.Online, "a second run changes nothing");

            // A settings file of a 0.3.4 beta whose Online party ran on the old route: a plain Online party, its dead keys gone once.
            var beta = new LauncherSettings();
            beta.Set(HostTypes.TypeKey, HostTypes.Online);
            beta.Set(HostTypes.OldTypeKey, "1");
            beta.Set("party_host_vpn_why", "player");
            beta.Set("party_vpn_offered", "0.3.4-beta.4");
            Check(!HostTypes.MigrateSettings(beta, "auto", log) && HostTypes.DropOldRoute(beta), "the old route's keys are removed");
            Check(beta.Str(HostTypes.TypeKey) == HostTypes.Online && !beta.Has(HostTypes.OldTypeKey) && !beta.Has("party_host_vpn_why") &&
                  !beta.Has("party_vpn_offered"), "an Online party, nothing of the route left");
            Check(!HostTypes.DropOldRoute(beta), "once: nothing left the second time");
            var lan = new LauncherSettings();
            lan.Set(HostTypes.TypeKey, HostTypes.Lan);
            lan.Set(HostTypes.OldTypeKey, "1");
            Check(HostTypes.DropOldRoute(lan) && lan.Str(HostTypes.TypeKey) == HostTypes.Lan, "a Local party stays Local");
            // The old route's two game switches in bbport.ini: one an earlier version turned on goes off, nothing else is touched.
            var oldIni = new Dictionary<string, string> { ["party_vpn_lobby"] = "1", ["party_nw_direct"] = "1", ["party_vpn"] = "Radmin VPN" };
            string IniGet(string k, string d) => oldIni.TryGetValue(k, out var v) ? v : d;
            Check(HostTypes.DropOldRouteIni(IniGet, (k, v) => oldIni[k] = v) && oldIni["party_vpn_lobby"] == "0" &&
                  oldIni["party_nw_direct"] == "0" && oldIni["party_vpn"] == "Radmin VPN", "the old route's game switches are turned off");
            Check(!HostTypes.DropOldRouteIni(IniGet, (k, v) => oldIni[k] = v), "once: nothing to turn off the second time");
            Check(!HostTypes.DropOldRouteIni((_, d) => d, (_, _) => Check(false, "an ini without the keys is not written")), "no keys, no write");
            // The relay option (Host and Join): on by default; off and kept while online features are off; the game's variable.
            var relay = new LauncherSettings();
            relay.Set(BloodborneLauncher.Core.Online.OnlineService.SettingKey, true);
            Check(BloodborneLauncher.Core.Online.RelayOption.On(relay) && BloodborneLauncher.Core.Online.RelayOption.Key == "party_relay" &&
                  BloodborneLauncher.Core.Online.RelayOption.Env == "BB_PARTY_SERVER_RELAY", "the relay option: on by default, its key and variable");
            relay.Set(BloodborneLauncher.Core.Online.RelayOption.Key, "0");
            Check(!BloodborneLauncher.Core.Online.RelayOption.On(relay), "the relay option: off");
            relay.Set(BloodborneLauncher.Core.Online.RelayOption.Key, "1");
            relay.Set(BloodborneLauncher.Core.Online.OnlineService.SettingKey, false);
            Check(!BloodborneLauncher.Core.Online.RelayOption.On(relay) && relay.Str(BloodborneLauncher.Core.Online.RelayOption.Key) == "1",
                "online features off: the relay reads off, the player's choice stays");
            relay.Set(BloodborneLauncher.Core.Online.OnlineService.SettingKey, true);
            Check(BloodborneLauncher.Core.Online.RelayOption.On(relay), "online features on again: the choice is back");
            relay.Set("party_mode", "join");
            var relayEnv = new Dictionary<string, string>();
            SeamlessSettings.Apply(relay, relayEnv, forStart: false);
            Check(relayEnv[BloodborneLauncher.Core.Online.RelayOption.Env] == "1", "the game starts with BB_PARTY_SERVER_RELAY=1");
            relay.Set(BloodborneLauncher.Core.Online.OnlineService.SettingKey, false);
            relayEnv.Clear();
            SeamlessSettings.Apply(relay, relayEnv, forStart: false);
            Check(relayEnv[BloodborneLauncher.Core.Online.RelayOption.Env] == "0", "online features off: BB_PARTY_SERVER_RELAY=0");
        }
        finally { Directory.Delete(dir, true); }
    }
}
