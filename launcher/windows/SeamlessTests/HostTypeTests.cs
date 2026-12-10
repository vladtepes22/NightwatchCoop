using System.IO;
using BloodborneLauncher.Core;

/// <summary>The Host tab's party types "Online" and "VPN / LAN" (user, 10 Dec 2026): the settings_rev 8 migration, each case
/// of work/renders/host-tab/README.md "Migration", the last-session reading it uses, and the route rule.</summary>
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
        Console.WriteLine("PASS: Host types (Online / VPN / LAN migration, last session route, VPN route)");
    }

    private static void Rule()
    {
        Check(IniFile.SettingsRev >= HostTypes.Rev && HostTypes.Rev == 8, "the migration is settings_rev 8");
        // Today's Nightwatch Online hosts ("1", or never picked: it was the default) become Online, whatever else they set.
        Check(HostTypes.Migrate("1", true, "auto", "", false) == HostTypes.Online, "Nightwatch Online -> Online");
        Check(HostTypes.Migrate("", true, "auto", "", false) == HostTypes.Online, "the old default (Nightwatch Online) -> Online");
        Check(HostTypes.Migrate("1", true, "Radmin VPN", "203.0.113.5", true) == HostTypes.Online, "Nightwatch Online with VPN facts -> Online");
        // Today's UPnP/VPN/LAN hosts stay on VPN / LAN for an adapter in party_vpn, a public address, or a LAN / own-VPN session.
        Check(HostTypes.Migrate("0", true, "Radmin VPN", "", false) == HostTypes.Lan, "party_vpn names an adapter -> VPN / LAN");
        Check(HostTypes.Migrate("0", true, "tailscale", "", false) == HostTypes.Lan, "any adapter name -> VPN / LAN");
        Check(HostTypes.Migrate("0", true, "auto", "26.1.2.3:9307", false) == HostTypes.Lan, "a Host public address -> VPN / LAN");
        Check(HostTypes.Migrate("0", true, "auto", "", true) == HostTypes.Lan, "last session over the LAN or an own VPN -> VPN / LAN");
        // Everyone else hosted over the internet with UPnP: Online.
        Check(HostTypes.Migrate("0", true, "auto", "", false) == HostTypes.Online, "UPnP over the internet -> Online");
        Check(HostTypes.Migrate("0", true, "off", "  ", false) == HostTypes.Online, "route pinned to the internet -> Online");
        Check(HostTypes.Migrate("0", true, "", "", false) == HostTypes.Online, "empty party_vpn is automatic -> Online");
        // A launcher without the Nightwatch VPN had only the UPnP/VPN/LAN type, whatever the key said.
        Check(HostTypes.Migrate("1", false, "Radmin VPN", "", false) == HostTypes.Lan, "no VPN shipped: the UPnP/VPN/LAN rule");
        Check(HostTypes.Migrate("", false, "auto", "", false) == HostTypes.Online, "no VPN shipped, internet -> Online");

        Check(HostTypes.OnVpnRoute(HostTypes.Online, "1") && HostTypes.OnVpnRoute("", "1"), "Online on the VPN route");
        Check(!HostTypes.OnVpnRoute(HostTypes.Online, "0") && !HostTypes.OnVpnRoute("", ""), "Online hosts directly by default");
        Check(!HostTypes.OnVpnRoute(HostTypes.Lan, "1"), "VPN / LAN never runs on the Nightwatch VPN route");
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
        Check(Of(string.Join("\n",
            "local address 10.8.0.6 on OpenVPN Data Channel Offload [hosting over Nightwatch VPN, party_vpn=auto]; candidates: x",
            "party host: context Friend at 10.8.0.9:9307 (mapped 198.51.100.9:9307)")) == false, "the Nightwatch VPN is not an own VPN");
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
                if (route.Length > 0) s.Set(HostTypes.RouteKey, route);
                if (publicAddr.Length > 0) s.Set("party_public_addr", publicAddr);
                return s;
            }
            var online = Old("1");
            Check(HostTypes.MigrateSettings(online, "auto", true, log) && online.Str(HostTypes.TypeKey) == HostTypes.Online
                && online.Str(HostTypes.RouteKey) == "0", "Nightwatch Online -> Online, hosting directly");
            var upnp = Old("0");
            Check(HostTypes.MigrateSettings(upnp, "auto", true, log) && upnp.Str(HostTypes.TypeKey) == HostTypes.Online, "UPnP -> Online");
            var pinned = Old("0");
            Check(HostTypes.MigrateSettings(pinned, "Hamachi", true, log) && pinned.Str(HostTypes.TypeKey) == HostTypes.Lan, "pinned VPN -> VPN / LAN");
            var address = Old("0", "26.1.2.3");
            Check(HostTypes.MigrateSettings(address, "auto", true, log) && address.Str(HostTypes.TypeKey) == HostTypes.Lan, "public address -> VPN / LAN");
            File.WriteAllText(log, Internet.Replace("mapped 198.51.100.7", "mapped 192.168.1.33"));
            var lanSession = Old("0");
            Check(HostTypes.MigrateSettings(lanSession, "auto", true, log) && lanSession.Str(HostTypes.TypeKey) == HostTypes.Lan, "LAN session -> VPN / LAN");
            var nwWithLanLog = Old("1");
            Check(HostTypes.MigrateSettings(nwWithLanLog, "auto", true, log) && nwWithLanLog.Str(HostTypes.TypeKey) == HostTypes.Online,
                "a Nightwatch Online host's log does not matter");
            var fresh = Old("");
            Check(HostTypes.MigrateSettings(fresh, "auto", true, log) && fresh.Str(HostTypes.TypeKey) == HostTypes.Online, "a new player: Online");
            // Once per player: a type already there (another install's launcher, or the player's own pick) stays.
            lanSession.Set(HostTypes.TypeKey, HostTypes.Online);
            lanSession.Set(HostTypes.RouteKey, "1");
            Check(!HostTypes.MigrateSettings(lanSession, "Radmin VPN", true, log) && lanSession.Str(HostTypes.TypeKey) == HostTypes.Online
                && lanSession.Str(HostTypes.RouteKey) == "1", "a second run changes nothing");
        }
        finally { Directory.Delete(dir, true); }
    }
}
