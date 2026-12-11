namespace BloodborneLauncher.Core.Online.Lobby;

/// <summary>The public rows on the Join page: which are shown (one per party, not this launcher's own), in what order, and
/// which filters hide them. A row of another co-op version is shown greyed with "Different version" rather than hidden, as
/// the VPN lobby's rows are: a player told "join X" then sees why X cannot be joined; "Hide different builds" (the existing
/// filter) hides them.</summary>
public static class LobbyList
{
    /// <summary>Does the host run this launcher's co-op version? A host posts the launcher's engine id
    /// ("nightwatch-coop-&lt;version&gt;") or the game's full build id (that id and "-" and a hash): both count as this version
    /// when they carry this launcher's version (<see cref="PartyDiscovery.BuildMatches"/>; the game checks the whole id).</summary>
    public static bool SameVersion(string build, string prefix) =>
        build + "-" == prefix || PartyDiscovery.BuildMatches(build, prefix);

    /// <summary>A friend's own row (its host key id): where a friend's passworded party is joined, with the password typed as
    /// any guest types it (user, 10 Dec: only an invite skips it). Null when the friend has no row, or more than one.</summary>
    public static LobbyRow? OfHost(IEnumerable<LobbyRow> rows, byte[]? hostKeyId)
    {
        if (hostKeyId == null) return null;
        var mine = rows.Where(r => OnlineCrypto.Same(r.Host, hostKeyId)).Take(2).ToList();
        return mine.Count == 1 ? mine[0] : null;
    }

    /// <summary>The public rows minus the parties the VPN lobby (visy's, on the tunnel) already lists, so a party in both lists
    /// shows once (review 10 Dec). The VPN lobby's row stays: it joins straight over the tunnel without asking the host. A
    /// public row matches a VPN lobby game when it is on the VPN route and has the same name, player limit, password flag and
    /// co-op version, and the match is one to one (two such games or rows with one name: both kept).</summary>
    public static List<LobbyRow> WithoutVpnLobby(IEnumerable<LobbyRow> rows, IEnumerable<LobbyGame> vpnGames)
    {
        var games = vpnGames.ToList();
        var all = rows.ToList();
        string Match(string name, int max, bool password, string build) => name + "\n" + max + "\n" + password + "\n" + VpnLobby.VersionOf(build);
        var gameKeys = games.GroupBy(g => Match(g.Name, g.Max, g.Password, g.Build)).Where(g => g.Count() == 1).Select(g => g.Key)
            .ToHashSet(StringComparer.Ordinal);
        var rowKeys = all.Where(r => r.Route == LobbyRoute.Vpn && r.Name != null)
            .GroupBy(r => Match(r.Name!, r.Max, r.Password, r.Build)).Where(g => g.Count() == 1).Select(g => g.Key)
            .ToHashSet(StringComparer.Ordinal);
        return all.Where(r => !(r.Route == LobbyRoute.Vpn && r.Name != null && Match(r.Name, r.Max, r.Password, r.Build) is var key &&
                                gameKeys.Contains(key) && rowKeys.Contains(key))).ToList();
    }

    /// <summary>The rows to draw after the search and the three filters (the same check boxes as the VPN lobby's), without
    /// this launcher's own row; open parties first, then by name. Total counts every row but the own one.</summary>
    public static (List<LobbyRow> Rows, int Total, int Hidden) Apply(IEnumerable<LobbyRow> rows, string prefix, bool hideFull,
        bool hideWrongBuild, bool noPassword, string search, byte[]? ownKeyId)
    {
        var all = rows.Where(r => ownKeyId == null || !OnlineCrypto.Same(r.Host, ownKeyId)).ToList();
        var shown = all.Where(r => (!hideFull || !r.Full) && (!hideWrongBuild || SameVersion(r.Build, prefix)) && (!noPassword || !r.Password) &&
                                   (CoopHostMode.MatchesSearch(r.Title, search) || Matches(r.Tail, search)))
            .OrderBy(r => r.Full || r.Password || !SameVersion(r.Build, prefix))
            .ThenBy(r => r.Title, StringComparer.OrdinalIgnoreCase).ThenBy(r => r.Key, StringComparer.Ordinal)
            .ToList();
        return (shown, all.Count, all.Count - shown.Count);
    }

    private static bool Matches(string tail, string search)
    {
        var s = Friends.FriendRows.TagSymbolsOf(search);
        return s.Length > 0 && Friends.FriendRows.TagSymbolsOf(tail) == s;
    }
}

/// <summary>A row's ids as text. An area is its <see cref="AreaNames"/> name ("-" when the id has none); the demo's own table
/// (invented names) replaces that. Phase: the game's time of day (VPN lobby type 7).</summary>
public static class LobbyText
{
    internal static IReadOnlyDictionary<uint, string>? AreaNames;

    public static string Area(uint id)
    {
        if (id == 0) return "-";
        if (AreaNames is { } demo) return demo.TryGetValue(id, out var invented) ? invented : "-";
        return Online.AreaNames.Name(id) is { Length: > 0 } name ? name : "-";
    }

    public static string Phase(int id) => id switch
    {
        1 => L.T("Day"),
        2 => L.T("Evening"),
        3 => L.T("Night"),
        4 => L.T("Blood moon"),
        _ => "-",
    };

    public static string Ng(int ng) => ng <= 0 ? "NG" : "NG+" + ng;

    /// <summary>"Randomizer" (with its Nocturne base), "Nocturne 1.3", "Modded" or "" from the row's flag and mods label.</summary>
    public static string Mods(LobbyRow row)
    {
        var nocturne = CuratedMods.NocturneOf(row.Mods);
        if (row.Randomized) return L.T("Randomizer") + (nocturne != null ? " (Nocturne " + nocturne + ")" : "");
        if (nocturne != null) return "Nocturne " + nocturne;
        return CuratedMods.ModsPart(row.Mods).Length > 0 ? L.T("Modded") : "";
    }

    /// <summary>The row's line under its name: route mark ("VPN" for the VPN route, nothing for Internet rows), players, version,
    /// mods, NG, phase, area and the host's friend-code tail. Parts that say nothing ("-") are left out.</summary>
    public static string Details(LobbyRow row)
    {
        var parts = new List<string>();
        if (row.Route == LobbyRoute.Vpn) parts.Add("VPN");
        parts.Add(row.Players + " / " + row.Max);
        parts.Add(VpnLobby.VersionOf(row.Build));
        if (Mods(row) is { Length: > 0 } mods) parts.Add(mods);
        parts.Add(Ng(row.Ng));
        if (Phase(row.Phase) is var phase && phase != "-") parts.Add(phase);
        if (Area(row.Area) is var area && area != "-") parts.Add(area);
        parts.Add("NWF-…-" + row.Tail);
        return string.Join(" · ", parts);
    }

    /// <summary>What a refused join tells on the row.</summary>
    public static string Refusal(LobbyJoinResult result)
    {
        string Minutes(int? seconds) => seconds is { } s && s > 0 ? L.F($" Try again in {Math.Max(1, (s + 59) / 60)} min.") : "";
        return result.Refusal switch
        {
            LobbyRefusal.WrongPassword when result.TriesLeft is 0 => L.T("Wrong password. No tries left for now.") + Minutes(result.WaitSeconds),
            LobbyRefusal.WrongPassword when result.TriesLeft is { } left => left == 1
                ? L.T("Wrong password. 1 try left.")
                : string.Format(L.T("Wrong password. {0} tries left."), left),
            LobbyRefusal.WrongPassword => L.T("Wrong password."),
            LobbyRefusal.TooManyTries => L.T("Too many wrong passwords.") + Minutes(result.WaitSeconds),
            LobbyRefusal.GateClosed => L.T("This party takes no passwords for now: too many wrong ones were tried.") + Minutes(result.WaitSeconds),
            LobbyRefusal.Full => L.T("The party is full."),
            LobbyRefusal.Busy => L.T("The host is busy: try again in a moment."),
            LobbyRefusal.HostLeft => L.T("The host isn't hosting any more."),
            LobbyRefusal.NoAnswer => L.T("The host did not answer."),
            LobbyRefusal.Limit => L.T("Too many join requests this hour: try again later."),
            _ => L.T("Could not get the party's code."),
        };
    }
}

/// <summary>When a hosting launcher lists its party, and on which route (friends.md G; review 10 Dec):
/// <list type="bullet">
/// <item>only while the game hosts (<see cref="GameRole"/>) and online features are on (a transport); an Online party always
/// (user, 10 Dec), a VPN / LAN party with its "Show my party in the lobby browser" (<see cref="CoopHostMode.Listed"/>);
/// never while the player appears offline (<see cref="CoopHostMode.AppearOffline"/>: only invited players join);</item>
/// <item>an Online party on the Nightwatch VPN route: a VPN row while the tunnel is up;</item>
/// <item>an Online party hosting directly: an Internet row, except when UDP is certainly blocked or this network is marked
/// as failed (<see cref="NetworkMemory"/>). Only the party type counts: the VPN adapters of the PC say nothing about an
/// Online party (Windows reports a Radmin adapter as up while its app is not connected);</item>
/// <item>a VPN / LAN party is never in the Internet lobby: it is in the local discovery list.</item>
/// </list>
/// Whatever the route, a row is posted only with a code the route's rules accept (<see cref="EndpointRules.AcceptPartyCode"/>).</summary>
public static class LobbyHostRules
{
    public static LobbyRoute? RouteFor(bool hosting, bool gameRunning, bool onlineOn, bool showInLobby, bool nightwatchType, bool tunnelUp,
        bool lanType, NatKind? lastCheck, bool failedHere, bool mailboxSlotTaken = false, bool appearOffline = false)
    {
        if (!hosting || !gameRunning || !onlineOn || !showInLobby || appearOffline) return null;
        if (nightwatchType) return tunnelUp ? LobbyRoute.Vpn : null;
        // an Internet row while another identity holds the party code's mailbox (slot_taken): not listed (review S4)
        if (lanType || lastCheck == NatKind.Blocked || failedHere || mailboxSlotTaken) return null;
        return LobbyRoute.Internet;
    }

    /// <summary>What the running game is in a party: "host", "guest" or "" (no party, or not known yet). The game's own word
    /// (party_status.json role) counts first; before its first status, the mode the game was started in
    /// (<paramref name="startMode"/>: "host", "join" or null). The Host tab's setting says nothing about a running game: a
    /// guest who opens the Host tab is still a guest.</summary>
    public static string GameRole(string? startMode, string? statusRole) =>
        statusRole is "host" or "guest" ? statusRole : startMode == "host" ? "host" : startMode == "join" ? "guest" : "";

    /// <summary>The Host tab's line about the lobby (beside Player limit), or null for no line. A game that runs as a guest
    /// is in someone else's party: the line names that host when the game told its name, else says nothing.</summary>
    public static string? HostLine(bool gameRunning, string gameRole, string guestOf, bool appearOffline, bool listed, string? rowError,
        LobbyRoute? route, int asks, int released, bool gateClosed)
    {
        if (gameRunning && gameRole == "guest") return guestOf.Length > 0 ? string.Format(L.T("You're in {0}'s party."), guestOf) : null;
        if (appearOffline) return L.T("You appear offline: your party is not in the lobby, and only players you invite can join.");
        if (!listed)
            return rowError != null ? L.F($"Not in the lobby: the lobby server refused the row ({rowError}).")
                : gameRunning && gameRole == "host" ? L.T("Not in the lobby right now (your connection does not list it).")
                : L.T("Listed in the lobby while your game hosts.");
        var text = (route == LobbyRoute.Vpn ? L.T("Listed in the lobby (VPN).") : L.T("Listed in the lobby.")) + " " +
                   string.Format(L.T("{0} asked to join, {1} were let in."), asks, released);
        return gateClosed ? text + "\n" + L.T("Too many wrong passwords: your party takes none for 15 minutes.") : text;
    }

    /// <summary>The code to release for a route, or null when there is none the route allows.</summary>
    public static string? CodeFor(LobbyRoute route, string? code) =>
        EndpointRules.AcceptPartyCode(code, route == LobbyRoute.Vpn ? EndpointScope.Vpn : EndpointScope.Internet)?.Code;

    /// <summary>The row's mods label and the world label that travels with the release, from the host's own label
    /// (<see cref="CuratedMods.HostLabel"/>, or "mods:" + hash): a world label stays out of the row (its Nocturne part, when it
    /// names one, is the row's label) and goes to the release.</summary>
    public static (string Mods, string? World) Labels(string? hostLabel)
    {
        var label = hostLabel ?? "";
        if (CuratedMods.WorldOf(CuratedMods.ModsPart(label), out _) == null) return (label, null);
        return (CuratedMods.NocturneOf(label) is { } version ? CuratedMods.LabelKey + "@" + version : "", label);
    }
}
