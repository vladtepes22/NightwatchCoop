using System.IO;
using System.Text.RegularExpressions;

namespace BloodborneLauncher.Core;

/// <summary>The Host tab's two party types (user, 10 Dec 2026; work/renders/host-tab/README.md):
/// <list type="bullet">
/// <item><b>Online</b>: direct first (the router's port by UPnP, hole punching, IPv6). The party runs on the Nightwatch VPN
/// route only after a yes to a fallback question (Host check, the in-game question of a move) or Connect anyway.</item>
/// <item><b>VPN / LAN</b>: the player's own VPN (Radmin, Hamachi, Tailscale, ZeroTier) or a local network.</item>
/// </list>
/// settings.json: <see cref="TypeKey"/> "online" (also empty: the default) or "lan"; <see cref="RouteKey"/> "1" while an Online
/// party runs on the Nightwatch VPN route. That key held the old "Nightwatch Online" type, which hosted on the tunnel the
/// same way, so everything that reads the route (lobby feed, friends status, the ini repair) keeps reading it.</summary>
public static class HostTypes
{
    public const string TypeKey = "party_host_type";
    public const string RouteKey = "party_host_public";
    /// <summary>Why the party is on the VPN route: <see cref="WhyAsked"/> (a yes to a question) or <see cref="WhyPlayer"/>.</summary>
    public const string WhyKey = "party_host_vpn_why";
    public const string Online = "online", Lan = "lan";
    public const string WhyAsked = "asked", WhyPlayer = "player";
    /// <summary>The bbport.ini settings_rev whose one-time change moved the old party types over (<see cref="IniFile.SettingsRev"/>).</summary>
    public const int Rev = 8;

    public static bool IsLan(LauncherSettings s) => s.Str(TypeKey) == Lan;

    /// <summary>An Online party on the Nightwatch VPN route (it needs the VPN in this launcher).</summary>
    public static bool OnVpnRoute(LauncherSettings s) => NightwatchVpn.Shipped != null && OnVpnRoute(s.Str(TypeKey), s.Str(RouteKey));

    public static bool OnVpnRoute(string type, string route) => type != Lan && route == "1";

    /// <summary>The migration of settings_rev 8 (work/renders/host-tab/README.md "Migration"): today's Nightwatch Online hosts become Online; today's
    /// UPnP/VPN/LAN hosts stay on VPN / LAN when party_vpn names an adapter, a Host public address is set, or their last
    /// session ran over the LAN or an own VPN; everyone else becomes Online (they hosted over the internet with UPnP).
    /// <paramref name="oldRoute"/>: the old type's value ("1" or empty = Nightwatch Online, "0" = UPnP/VPN/LAN); without the
    /// Nightwatch VPN in the launcher every host was UPnP/VPN/LAN.</summary>
    public static string Migrate(string oldRoute, bool vpnShipped, string vpnPref, string publicAddr, bool lastSessionOwnRoute)
    {
        if (vpnShipped && oldRoute != "0") return Online;
        if (NetworkRoute.HostOverOf(vpnPref) == HostOver.Vpn || publicAddr.Trim().Length > 0 || lastSessionOwnRoute) return Lan;
        return Online;
    }

    /// <summary>Runs <see cref="Migrate"/> once per player: a settings file that has a type already (another install's
    /// launcher moved it) is left alone. Every Online party starts direct, so the route goes to "0". True when it changed.</summary>
    public static bool MigrateSettings(LauncherSettings s, string vpnPref, bool vpnShipped, string sessionLog)
    {
        if (s.Str(TypeKey).Length > 0) return false;
        var type = Migrate(s.Str(RouteKey), vpnShipped, vpnPref, s.Str("party_public_addr"),
            s.Str(RouteKey) == "0" && LastSessionOwnRoute(sessionLog));
        s.Set(TypeKey, type);
        s.Set(RouteKey, "0");
        return true;
    }

    /// <summary>The newest host session among last_session.log and previous_session.log: true when it ran over the LAN or
    /// the player's own VPN (<see cref="OwnRouteSession"/>); false when it did not, or no host session is there.</summary>
    public static bool LastSessionOwnRoute(string sessionLog)
    {
        var dir = Path.GetDirectoryName(sessionLog) ?? "";
        foreach (var log in new[] { sessionLog, Path.Combine(dir, "previous_session.log") })
        {
            try
            {
                if (!File.Exists(log)) continue;
                using var stream = new FileStream(log, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
                using var reader = new StreamReader(stream);
                if (OwnRouteSession(ReadLines(reader)) is { } own) return own;
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        }
        return false;
    }

    private static IEnumerable<string> ReadLines(TextReader reader)
    {
        while (reader.ReadLine() is { } line) yield return line;
    }

    // The engine's lines (net_socket.cpp local_net, party_host_service.cpp): "local address 192.168.1.5 on Ethernet
    // [default route, ..., hosting over Radmin VPN, party_vpn=auto]; candidates: ..." and "party host: context <id> at
    // <local>:<port> (mapped <address>:<port>)", one per game that registers with the host (its own included).
    private static readonly Regex LocalAddress = new(@"local address (?<ip>[0-9.]+) on [^\[\r\n]*\[(?<tags>[^\]\r\n]*)\]", RegexOptions.CultureInvariant);
    private static readonly Regex HostingOver = new(@"hosting over (?<vpn>[^,\]]+)", RegexOptions.CultureInvariant);
    private static readonly Regex Context = new(@"party host: context \S+ at \S+ \(mapped (?<ip>[0-9.]+):\d+\)", RegexOptions.CultureInvariant);

    /// <summary>One session log: null when it is no host session (no game registered with this PC's party host); true when
    /// the host ran over a VPN adapter other than the Nightwatch VPN, or a game reached it from a private (LAN) address that
    /// is not the host's own; false otherwise (the internet).</summary>
    public static bool? OwnRouteSession(IEnumerable<string> lines)
    {
        var ownVpn = false;
        var own = new HashSet<string> { "" };
        var mapped = new List<string>();
        foreach (var line in lines)
        {
            if (LocalAddress.Match(line) is { Success: true } local)
            {
                own.Add(local.Groups["ip"].Value);
                if (HostingOver.Match(local.Groups["tags"].Value) is { Success: true } over && over.Groups["vpn"].Value.Trim() != "Nightwatch VPN")
                    ownVpn = true;
            }
            else if (line.Contains("party host: context", StringComparison.Ordinal) && Context.Match(line) is { Success: true } context)
                mapped.Add(context.Groups["ip"].Value);
        }
        if (mapped.Count == 0) return null;
        if (ownVpn) return true;
        return mapped.Any(ip => !own.Contains(ip) && NetworkRoute.Parse(ip) is var v && v != 0 && NetworkRoute.IsPrivate(v));
    }
}
