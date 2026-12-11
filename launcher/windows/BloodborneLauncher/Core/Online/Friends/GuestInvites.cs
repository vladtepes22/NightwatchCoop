namespace BloodborneLauncher.Core.Online.Friends;

/// <summary>How this player's Invite works right now (user, 11 Dec 2026: a guest's Invite works too).</summary>
public enum InviteWay
{
    /// <summary>No Invite (<see cref="InviteOffer.Why"/> says why).</summary>
    None,
    /// <summary>Hosting with a party code: the invite carries this player's own party (as before).</summary>
    Host,
    /// <summary>A guest in someone's party: the invite carries that host's party and key, "as if sent by the host".</summary>
    Guest,
    /// <summary>In nobody's party: the game hosts first (<see cref="HostStep"/>), then the invite goes out by itself.</summary>
    HostFirst,
}

/// <summary>What <see cref="InviteWay.HostFirst"/> does before the invite: wait for this host game's party to open, start the
/// closed game as a host, or restart a game that runs as an unlinked guest as a host (its character continues).</summary>
public enum HostStep { Wait, Start, Restart }

/// <summary>Why Invite is not offered.</summary>
public enum NoInvite
{
    None,
    /// <summary>Not hosting with a code (the text of before: "Host a party first").</summary>
    NoCode,
    /// <summary>A guest whose join trusted the first launcher that answered for a pasted code: it can't vouch for the host's
    /// key, so an invite could send the friend's connection code to a launcher nobody vouched for.</summary>
    PastedCode,
    /// <summary>A guest of a party on a VPN or LAN code: no mailbox, so no host key at all.</summary>
    OwnRoute,
    /// <summary>A guest whose join this launcher did not start or watch (no host key known).</summary>
    HostOnly,
    /// <summary>A guest whose link to the host is down for a moment (a restart as host would end it).</summary>
    Reconnecting,
    /// <summary>A game without co-op (its own save folder): it can't become a host without another character.</summary>
    NoCoop,
}

/// <summary>The guest's side of the party it is in, as the launcher's online service watches it: the code and password it
/// joined with and the host's party size (the run's), whether the code has a mailbox (an Internet party code), the host key
/// id its join pinned (32 hex; "" when the join trusted the first hello: a pasted code), and the host's name.</summary>
public sealed record GuestParty(string Code, string Password, int Max, bool Mailbox, string HostKey, string HostName);

/// <summary>What decides the offer: the game (running; the run's party mode "host" / "join" / ""; party_status role and state),
/// hosting with a code to invite with, the launcher's party mode, and the guest facts (null: none known).</summary>
public sealed record InviteInputs(bool GameRunning, string RunMode, string Role, string State, bool HostingWithCode, string PartyMode, GuestParty? Guest);

/// <summary>This player's Invite now: the way, why not, the host step, and for a guest the party's host (name, key id).</summary>
public sealed record InviteOffer(InviteWay Way, NoInvite Why = NoInvite.None, HostStep Step = HostStep.Wait, string PartyHost = "", string HostKey = "")
{
    public static readonly InviteOffer Hosting = new(InviteWay.Host);
    public static readonly InviteOffer NotHosting = new(InviteWay.None, NoInvite.NoCode);

    public bool Available => Way != InviteWay.None;

    /// <summary>Pressing Invite restarts the running game (the in-game page says so).</summary>
    public bool Restarts => Way == InviteWay.HostFirst && Step == HostStep.Restart;

    /// <summary>Invite on a friend's row: an online friend not in a party, and not the party's own host.</summary>
    public bool For(Friend friend) =>
        Available && friend.Online && friend.State != FriendState.InParty && (HostKey.Length == 0 || friend.KeyId != HostKey);

    /// <summary>The row's Invite shown disabled with the reason: a guest-side reason (never "host a party first", which
    /// shows no button, as before) on a row that would otherwise have Invite.</summary>
    public bool ShowsWhy(Friend friend) =>
        !Available && Why is not (NoInvite.None or NoInvite.NoCode) && friend.Online && friend.State != FriendState.InParty &&
        (HostKey.Length == 0 || friend.KeyId != HostKey);

    /// <summary>The Invite button's tooltip: what pressing it does, or why it is off.</summary>
    public string? Tip => Way switch
    {
        InviteWay.Guest => string.Format(L.T("Invites to {0}'s party."), PartyHost),
        InviteWay.HostFirst when Step == HostStep.Restart => L.T("Your game restarts as a host and your character continues; then the invite goes out."),
        InviteWay.HostFirst when Step == HostStep.Start => L.T("The game starts as a host; once your party is open the invite goes out."),
        InviteWay.HostFirst => L.T("The invite goes out once your party is open."),
        InviteWay.None when Why != NoInvite.None => GuestInvites.Text(Why),
        _ => null,
    };
}

/// <summary>
/// A guest's invites (user, 11 Dec 2026): Invite works for a guest too.
/// <list type="bullet">
/// <item>In someone's party: the invite is the host's party (code, password, size, build, mods) "as if sent by the host",
/// and names the host's key id ("hk", <see cref="FriendStatus.HostKey"/>). The invited player's join pins that key, as
/// it pins the inviter's for a host's invite (OnlineService.ExpectHost, review S4): its connection code goes to no other
/// launcher. Only a guest whose own join pinned the host's key (a friend's Join or invite, a lobby row, come along, another
/// guest's invite) can vouch for it; after a pasted code (the first hello trusted) or on a VPN / LAN code (no mailbox, no
/// key) Invite stays off with the reason. The invited friend learns the code and password the guest already holds: no
/// more than the guest could paste. Blocks, mutes, expiry, replay and one prompt per invite are the receiver's as for any
/// invite (InviteBook): the inviter is the guest, a friend.</item>
/// <item>In nobody's party (an unlinked Join game, a host game not open yet, or no game while the launcher is on Host or
/// Join): the game hosts first and the invite goes out once the party is open (<see cref="HostInvite"/>).</item>
/// </list>
/// </summary>
public static class GuestInvites
{
    /// <summary>How long a "host first" invite waits for the party to open (a restart, the boot, Continue, the load).</summary>
    public static readonly TimeSpan HostWait = TimeSpan.FromMinutes(5);

    public static InviteOffer Offer(InviteInputs i)
    {
        if (!i.GameRunning)
            return i.PartyMode is "host" or "join" ? new InviteOffer(InviteWay.HostFirst, Step: HostStep.Start) : InviteOffer.NotHosting;
        if (PartyStates.Hosting(i.Role, i.State)) return i.HostingWithCode ? InviteOffer.Hosting : InviteOffer.NotHosting;
        if (PartyStates.InParty(i.Role, i.State))
        {
            if (i.Guest is not { } g) return new InviteOffer(InviteWay.None, NoInvite.HostOnly);
            if (!g.Mailbox) return new InviteOffer(InviteWay.None, NoInvite.OwnRoute);
            if (FriendCrypto.KeyIdOf(g.HostKey) == null) return new InviteOffer(InviteWay.None, NoInvite.PastedCode);
            return new InviteOffer(InviteWay.Guest, PartyHost: NameRules.Clean(g.HostName), HostKey: g.HostKey);
        }
        if (i.Role == "guest" && i.State == "reconnecting") return new InviteOffer(InviteWay.None, NoInvite.Reconnecting);
        return i.RunMode switch
        {
            "host" => new InviteOffer(InviteWay.HostFirst, Step: HostStep.Wait),
            "join" => new InviteOffer(InviteWay.HostFirst, Step: HostStep.Restart),
            _ => new InviteOffer(InviteWay.None, NoInvite.NoCoop),
        };
    }

    /// <summary>The party a guest's invite carries: the host's party as this guest is in it (the code and password it joined
    /// with, the run's party size, the members its game sees, the NG cycle of the host's world, this build and this PC's mods
    /// label, which the join made the host's), with the host's name and key id. Null without a pinned host key or a valid
    /// Internet party code.</summary>
    public static FriendStatus? Build(GuestParty g, SeamlessSession.Status? game, string build, string modsLabel)
    {
        if (FriendCrypto.KeyIdOf(g.HostKey) == null || !g.Mailbox) return null;
        if (FriendStatus.AcceptJoinCode(g.Code, PartyRoute.Direct) is not { } code) return null;
        if (g.Password.Length > FriendStatus.MaxPassword || g.Password.Any(char.IsControl)) return null;
        var hostName = NameRules.Clean(g.HostName);
        var members = game?.members ?? Array.Empty<SeamlessSession.Member>();
        var host = members.FirstOrDefault(m => m is { local: false } && NameRules.Clean(m.name) == hostName);
        var mods = modsLabel == "-" ? "" : modsLabel;
        var world = CuratedMods.WorldOf(mods, out _) is { } w && WorldCode.Decode(w.Code) is { Kind: WorldCodeKind.Ok, Canonical: { } canonical } ? canonical : "";
        return new FriendStatus
        {
            State = FriendState.Hosting, Name = hostName, Area = NameRules.CleanArea(AreaNames.Name(host?.area, host?.chalice ?? 0)),
            Players = Math.Clamp(members.Count(m => m is { connected: true } or { local: true }), 1, FriendStatus.MaxPlayers),
            Max = Math.Clamp(g.Max, 0, FriendStatus.MaxPlayers), Ng = game?.ng is >= 0 and <= FriendStatus.MaxNg ? game.ng : -1,
            Build = build, Mods = mods, World = world, Route = PartyRoute.Direct, Code = code, Password = g.Password, HostKey = g.HostKey,
        };
    }

    /// <summary>The player's text for why Invite is off.</summary>
    public static string Text(NoInvite why) => why switch
    {
        NoInvite.NoCode => L.T("Host a party first: invites carry your party code."),
        NoInvite.PastedCode => L.T("Only the host can invite: you joined with a pasted party code, so your launcher can't vouch for the host."),
        NoInvite.OwnRoute => L.T("Only the host can invite to a party on a VPN or a local network."),
        NoInvite.HostOnly => L.T("Only the host can invite to this party."),
        NoInvite.Reconnecting => L.T("Reconnecting to the host: invite again in a moment."),
        NoInvite.NoCoop => L.T("Your game runs without co-op. Close it to host a party and invite."),
        _ => "",
    };

    /// <summary>The reason's word in party_friends.json ("why"), which the game's page turns into its own text
    /// (online_friends.h FriendHelp); "" none.</summary>
    public static string GameWord(NoInvite why) => why switch
    {
        NoInvite.NoCode => "no_code",
        NoInvite.PastedCode => "pasted",
        NoInvite.OwnRoute => "route",
        NoInvite.HostOnly => "host_only",
        NoInvite.Reconnecting => "reconnecting",
        NoInvite.NoCoop => "no_coop",
        _ => "",
    };
}

/// <summary>A "host first" invite (<see cref="InviteWay.HostFirst"/>) waiting for this player's party to open: the friend,
/// the deadline, and whether the game that should host runs (a restart's new game, or the game that was already there).</summary>
public sealed record HostInvite(string FriendKey, string FriendName, DateTimeOffset Deadline)
{
    public bool Started { get; init; }

    public enum Next { Wait, Send, Drop }

    /// <summary>Send once the game hosts with a code; drop at the deadline, or when the game that should host ended.</summary>
    public Next Step(DateTimeOffset now, bool gameRunning, bool hostingWithCode)
    {
        if (gameRunning && hostingWithCode && Started) return Next.Send;
        if (now >= Deadline) return Next.Drop;
        return Started && !gameRunning ? Next.Drop : Next.Wait;
    }
}
