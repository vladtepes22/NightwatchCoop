namespace BloodborneLauncher.Core.Online.Friends;

/// <summary>Caps the launcher keeps in step with the Worker (PROTOCOL 4, friends-security.md 4 D).</summary>
public static class FriendLimits
{
    /// <summary>Friends per identity (a status with 200 wraps stays under the 16 KiB frame cap).</summary>
    public const int MaxFriends = 200;
    /// <summary>Pending requests the Worker keeps for one target.</summary>
    public const int MaxPendingToTarget = 50;
    /// <summary>Requests a sender may make: 10 an hour, 50 a day.</summary>
    public const int RequestsPerHour = 10, RequestsPerDay = 50;
    /// <summary>Invites a sender may make: 30 per 10 minutes.</summary>
    public const int InvitesPer10Min = 30;
    /// <summary>Wrap entries per status frame (a status of more friends goes as status + status_more).</summary>
    public const int WrapsPerFrame = 100;

    /// <summary>Can one more friend be added (a request sent, or one accepted)?</summary>
    public static bool CanAdd(int friends) => friends < MaxFriends;

    /// <summary>The request caps as the Worker counts them, from the times of this sender's own recent requests: null when one
    /// more fits, else the error code the Worker would answer ("request_limit").</summary>
    public static string? RequestCap(IEnumerable<DateTimeOffset> sent, DateTimeOffset now)
    {
        var list = sent.ToList();
        if (list.Count(t => now - t < TimeSpan.FromHours(1)) >= RequestsPerHour) return "request_limit";
        if (list.Count(t => now - t < TimeSpan.FromDays(1)) >= RequestsPerDay) return "request_limit";
        return null;
    }
}

/// <summary>One friend as the launcher knows it: the key id (32 lowercase hex), the friend code (checked against the key),
/// the name its note gave and its latest status (null = offline).</summary>
public sealed class Friend
{
    public required string KeyId { get; init; }
    public required string Code { get; init; }
    /// <summary>The name from the friend's note (its request / accept, or the newer one it sent after a rename), cleaned, and
    /// the note's time (Unix ms, 0 unknown); the status's own name wins when it has one.</summary>
    public string NoteName { get; set; } = "";
    public long NoteT { get; set; }
    /// <summary>The name of the friend's last status that carried one, and that status's time (<see cref="FriendNames"/>
    /// keeps both across launcher starts): what an offline friend's row shows, unless the note is newer.</summary>
    public string SeenName { get; set; } = "";
    public long SeenT { get; set; }
    public FriendStatus? Status { get; set; }

    public bool Online => Status != null && Status.State != FriendState.Offline;
    public FriendState State => Status?.State ?? FriendState.Offline;
    /// <summary>The newest name this launcher knows: the live status's, else the last one seen or the note's, whichever is newer.</summary>
    public string Name => NameRules.Clean(Status is { Name.Length: > 0 } s ? s.Name : SeenName.Length > 0 && SeenT >= NoteT ? SeenName : NoteName);
    public string Tail => FriendRows.Tail(Code);
}

/// <summary>What Join does for a row or an invite (friends.md D edge cases: only a guaranteed failure blocks Join).</summary>
public enum FriendJoin
{
    /// <summary>Not hosting: no Join.</summary>
    None,
    /// <summary>Hosting, but not open to friends (no code in the status): no Join.</summary>
    Closed,
    /// <summary>A certain failure (another co-op version, a full party, a code that does not decode): Join is disabled.</summary>
    Blocked,
    Join,
    /// <summary>Something may differ (mods, an unknown version): the difference is shown and Join reads "Join anyway".</summary>
    JoinAnyway,
}

/// <summary>A Join decision: the button's label, why (a blocked or doubtful join), whether it goes over the Nightwatch VPN,
/// and the checked code to join with. <paramref name="Password"/>: a passworded party (no code in the status): Join asks
/// the password through the host's lobby row, as for anyone (user, 10 Dec: only an invite skips it).</summary>
public sealed record JoinVerdict(FriendJoin Kind, string Label, string? Why, bool Vpn, string? Code, bool Password = false)
{
    public bool CanJoin => Kind is FriendJoin.Join or FriendJoin.JoinAnyway;
}

public static class JoinGate
{
    /// <summary>The verdict for a hosted party. <paramref name="ownBuildPrefix"/> is PartyDiscovery.BuildPrefix of this
    /// launcher; <paramref name="modsDoubt"/> returns a short difference text for the host's mods label when it may not
    /// match this PC (null: it matches or cannot be judged as a doubt). The game's own checks stay the real gate.</summary>
    public static JoinVerdict Decide(FriendStatus? status, string ownBuildPrefix, Func<FriendStatus, string?>? modsDoubt = null)
    {
        if (status is not { State: FriendState.Hosting }) return new JoinVerdict(FriendJoin.None, "", null, false, null);
        var vpn = status.Route == PartyRoute.Vpn;
        if (status.Code.Length == 0 && !status.Locked) return new JoinVerdict(FriendJoin.Closed, "", L.T("Not open to friends"), vpn, null);
        var ask = status.Code.Length == 0;
        string? code = null;
        if (!ask && (code = FriendStatus.AcceptJoinCode(status.Code, status.Route)) == null)
            return new JoinVerdict(FriendJoin.Blocked, L.T("Can't join"), L.T("The party code is not valid."), vpn, null);
        if (status.Build.Length > 0 && !PartyDiscovery.BuildMatches(status.Build, ownBuildPrefix))
            return new JoinVerdict(FriendJoin.Blocked, L.T("Different version"), L.T("This friend plays another Nightwatch version: both need the same one."), vpn, null);
        if (status.Max > 0 && status.Players >= status.Max)
            return new JoinVerdict(FriendJoin.Blocked, L.T("Full"), L.T("The party is full."), vpn, null);
        var doubt = status.Build.Length == 0 ? L.T("The host's version is not known.") : modsDoubt?.Invoke(status);
        if (doubt != null) return new JoinVerdict(FriendJoin.JoinAnyway, L.T("Join anyway"), doubt, vpn, code, ask);
        return new JoinVerdict(FriendJoin.Join, vpn ? L.T("Connect and play") : L.T("Join"), null, vpn, code, ask);
    }
}

/// <summary>A row of the friends column (and of the in-game Friends page): plain strings only, rendered as text.
/// <paramref name="InviteTip"/>: the Invite button's tooltip (what it does: a guest's invite, a restart as host; or, with
/// <paramref name="CanInvite"/> false, why the button shown disabled is off); null: no tooltip, and no button when off.</summary>
public sealed record FriendRow(string KeyId, string Name, string Tail, FriendState State, string Line, IReadOnlyList<string> Markers,
    JoinVerdict Join, bool CanInvite, string? InviteTip = null);

/// <summary>A collapsible group: its title with the count ("Hosting - 2", "Offline - 5/9") and its rows.</summary>
public sealed record FriendGroup(string Key, string Title, IReadOnlyList<FriendRow> Rows);

public static class FriendRows
{
    /// <summary>Symbols in a tag: the friend code's last two groups (40 bits, so a look-alike with the same name and tag
    /// takes about 10^12 key pairs).</summary>
    public const int TagSymbols = 8;

    /// <summary>The friend code's last two groups ("NWF-XXXX-XXXX-1MB4-7KQ2" -> "1MB4-7KQ2"), shown beside names against
    /// look-alikes (written "#1MB4-7KQ2").</summary>
    public static string Tail(string code)
    {
        var symbols = new string(code.Where(char.IsLetterOrDigit).ToArray());
        return symbols.Length >= TagSymbols ? symbols[^TagSymbols..^4] + "-" + symbols[^4..] : symbols;
    }

    /// <summary>The symbols of a typed or shown tag ("#1mb4-7kq2" -> "1MB4-7KQ2" without the dash: "1MB47KQ2").</summary>
    public static string TagSymbolsOf(string text) =>
        new string(text.Where(char.IsLetterOrDigit).ToArray()).ToUpperInvariant();

    /// <summary>The one status line under a name.</summary>
    public static string Line(FriendStatus? status)
    {
        switch (status?.State ?? FriendState.Offline)
        {
            case FriendState.Hosting:
                var s = status!;
                var parts = new List<string> { s.Area.Length > 0 ? s.Area : L.T("Hosting") };
                if (s.Max > 0) parts.Add($"{s.Players}/{s.Max}");
                if (s.Ng >= 0) parts.Add(Lobby.LobbyText.Ng(s.Ng));  // "NG" / "NG+n"; unknown (-1): nothing
                return string.Join(" - ", parts);
            case FriendState.InParty:
                return status!.Host.Length > 0 ? string.Format(L.T("with {0}"), status.Host) : L.T("In a party");
            case FriendState.Launcher: return L.T("In the launcher");
            case FriendState.Alone: return L.T("Playing alone");
            default: return L.T("Offline");
        }
    }

    /// <summary>The small markers on the right: the game mode (Randomizer, Nocturne) and "VPN" for a party on the Nightwatch
    /// VPN route (user, 10 Dec, "Open" 6).</summary>
    public static IReadOnlyList<string> Markers(FriendStatus? status)
    {
        var list = new List<string>();
        if (status is not { State: FriendState.Hosting }) return list;
        if (status.World.Length > 0 || CuratedMods.WorldOf(status.Mods, out _) != null) list.Add(L.T("Randomizer"));
        else if (CuratedMods.NocturneOf(status.Mods) != null) list.Add("Nocturne");
        if (status.Route == PartyRoute.Vpn) list.Add("VPN");
        return list;
    }

    public static FriendRow Row(Friend friend, string ownBuildPrefix, bool selfHosting, Func<FriendStatus, string?>? modsDoubt = null) =>
        Row(friend, ownBuildPrefix, selfHosting ? InviteOffer.Hosting : InviteOffer.NotHosting, modsDoubt);

    /// <summary>A row with this player's Invite offer (<see cref="GuestInvites.Offer"/>): Invite on an online friend not in a
    /// party (and not the party's own host), with what it does as the tip; off for a guest-side reason, the reason.</summary>
    public static FriendRow Row(Friend friend, string ownBuildPrefix, InviteOffer offer, Func<FriendStatus, string?>? modsDoubt = null)
    {
        var can = offer.For(friend);
        return new(friend.KeyId, friend.Name, friend.Tail, friend.State, Line(friend.Status), Markers(friend.Status),
            JoinGate.Decide(friend.Status, ownBuildPrefix, modsDoubt), can, can || offer.ShowsWhy(friend) ? offer.Tip : null);
    }

    /// <summary>Does a friend match the search box: a part of its name (any case) or of its friend code (dashes ignored)?</summary>
    public static bool Matches(Friend friend, string? search)
    {
        var q = (search ?? "").Trim();
        if (q.Length == 0) return true;
        if (friend.Name.Contains(q, StringComparison.CurrentCultureIgnoreCase)) return true;
        var code = new string(q.Where(char.IsLetterOrDigit).ToArray()).ToUpperInvariant();
        return code.Length >= 2 && new string(friend.Code.Where(char.IsLetterOrDigit).ToArray()).ToUpperInvariant().Contains(code);
    }

    /// <summary>The column's groups, in order Hosting, In a party, Online, Offline; empty groups left out except Offline when
    /// there are friends. Counts are of the friends that match the search; Offline shows "offline/all".</summary>
    public static IReadOnlyList<FriendGroup> Groups(IEnumerable<Friend> friends, string ownBuildPrefix, bool selfHosting, string? search = null,
        Func<FriendStatus, string?>? modsDoubt = null) =>
        Groups(friends, ownBuildPrefix, selfHosting ? InviteOffer.Hosting : InviteOffer.NotHosting, search, modsDoubt);

    public static IReadOnlyList<FriendGroup> Groups(IEnumerable<Friend> friends, string ownBuildPrefix, InviteOffer offer, string? search = null,
        Func<FriendStatus, string?>? modsDoubt = null)
    {
        var all = friends.ToList();
        var shown = all.Where(f => Matches(f, search)).OrderBy(f => f.Name, StringComparer.CurrentCultureIgnoreCase).ThenBy(f => f.KeyId, StringComparer.Ordinal).ToList();
        List<FriendRow> Of(params FriendState[] states) =>
            shown.Where(f => states.Contains(f.State)).Select(f => Row(f, ownBuildPrefix, offer, modsDoubt)).ToList();
        var groups = new List<FriendGroup>();
        void Group(string key, string title, List<FriendRow> rows, bool always = false)
        {
            if (rows.Count > 0 || always) groups.Add(new FriendGroup(key, title, rows));
        }
        var hosting = Of(FriendState.Hosting);
        var party = Of(FriendState.InParty);
        var online = Of(FriendState.Launcher, FriendState.Alone);
        var offline = Of(FriendState.Offline);
        Group("hosting", L.T("Hosting") + " - " + hosting.Count, hosting);
        Group("party", L.T("In a party") + " - " + party.Count, party);
        Group("online", L.T("Online") + " - " + online.Count, online);
        Group("offline", L.T("Offline") + " - " + offline.Count + "/" + shown.Count, offline, always: all.Count > 0);
        return groups;
    }
}
