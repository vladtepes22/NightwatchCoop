namespace BloodborneLauncher.Core;

/// <summary>The connection check's rules (friends.md E), pure: how a remembered result and the hosting game's own
/// measurement combine, and the lines of "Check my connection".</summary>
public static class HostCheck
{
    /// <summary>A check made this recently on the same network is used again instead of asking STUN once more.</summary>
    public static readonly TimeSpan Fresh = TimeSpan.FromMinutes(10);

    /// <summary>How long the game's own measurement stands in for the check's on the same network.</summary>
    public static readonly TimeSpan GameFresh = TimeSpan.FromMinutes(30);

    /// <summary>The check's result after the game's own measurement (party_status.json "reach": the hosting game asks the
    /// same two STUN servers from the party socket itself, which the check cannot use while the game runs). Where the two
    /// differ the game's counts: "cone" and "hard" (symmetric) are its NAT type; "open" (a port open to the internet) means
    /// guests get in, so a silent check is no block. The game's "blocked" (no STUN answer) is not certain, so it changes
    /// nothing: only the check's own certain block counts.</summary>
    public static NatKind Follow(NatKind check, string? gameReach) => gameReach switch
    {
        "cone" => NatKind.Cone,
        "hard" => NatKind.Symmetric,
        "open" => check is NatKind.Blocked or NatKind.Offline or NatKind.Unclear ? NatKind.UdpWorks : check,
        _ => check,
    };

    /// <summary>The game's measurement on this network when it is recent enough to count, else null.</summary>
    public static string? GameReach(NetworkRecord? record, DateTime now) =>
        record is { Game.Length: > 0, GameAt: { } at } && now - at < GameFresh && now >= at ? record.Game : null;

    /// <summary>What this network's record says now, for the lobby row: the last check, followed by a recent measurement of
    /// the game. Null before the first of either.</summary>
    public static NatKind? Effective(NetworkRecord? record, DateTime now)
    {
        NatKind? check = record != null && Enum.TryParse<NatKind>(record.Kind, out var kind) ? kind : null;
        var reach = GameReach(record, now);
        if (check is { } known) return Follow(known, reach);
        return reach == null ? null : Follow(NatKind.Unclear, reach) is var followed && followed != NatKind.Unclear ? followed : null;
    }

    /// <summary>A remembered result is reused when it is fresh (a recent measurement of the game counts over it, and alone
    /// when it tells the NAT type); null means check now.</summary>
    public static NatKind? Cached(NetworkRecord? record, DateTime now)
    {
        var reach = GameReach(record, now);
        if (record is { Checked: { } at } && now - at < Fresh && now >= at && Enum.TryParse<NatKind>(record.Kind, out var kind)) return Follow(kind, reach);
        return reach is "cone" or "hard" ? Follow(NatKind.Unclear, reach) : null;
    }

    /// <summary>The check's lines for "Check my connection" (no addresses: players share screenshots).
    /// <paramref name="gameReach"/>: the game's own measurement (<see cref="Follow"/>), or null. The order of advice: what
    /// needs no router change first (the verdict, a friend hosting), the router's settings last and as an option
    /// (<see cref="RouterTip"/>).</summary>
    public static List<string> Lines(NatReport nat, UpnpReport? upnp, RouterOutside outside, bool remembered, string? gameReach = null,
        int partyPort = NetworkRoute.DefaultPort)
    {
        var kind = Follow(nat.Kind, gameReach);
        var lines = new List<string>
        {
            kind switch
            {
                NatKind.Blocked => L.T("UDP: blocked. STUN servers did not answer while the internet works."),
                NatKind.Offline => L.T("UDP: this PC is offline."),
                NatKind.Open => L.T("UDP: works. No NAT: the internet reaches this PC directly."),
                NatKind.Cone => L.T("UDP: works. NAT type: cone (friends can connect by hole punching)."),
                NatKind.Symmetric => L.T("UDP: works. NAT type: symmetric (strict): hole punching does not always get through."),
                NatKind.UdpWorks when nat.Kind != NatKind.UdpWorks => L.T("UDP: works."),
                NatKind.UdpWorks => L.T("UDP: works. NAT type: unknown (only one STUN server answered)."),
                _ => L.T("UDP: unclear (STUN is off, or the servers could not be asked)."),
            },
        };
        if (gameReach is "cone" or "hard" && kind != nat.Kind)
            lines.Add(L.T("The NAT type is the game's own measurement from the party port; this check, from another port, saw it differently."));
        else if (gameReach == "open") lines.Add(L.T("The game hosts with an open port: friends connect directly."));
        if (nat.LocalPort > 0 && !nat.PartyPort) lines.Add(L.T("The party port was busy (the game or another program), so the check used another port."));
        if (nat.PortChanged) lines.Add(L.T("The internet sees the port as another port: the router changes it."));
        if (upnp != null)
            lines.Add(upnp.State switch
            {
                UpnpState.Mapped => L.T("UPnP: works (a test mapping was made and removed)."),
                UpnpState.AlreadyMapped => L.T("UPnP: the party port is already mapped on the router."),
                UpnpState.Refused => L.T("UPnP: the router refused the mapping."),
                UpnpState.NoRouter => L.T("UPnP: no router answered (UPnP may be off on it)."),
                UpnpState.TimedOut => L.T("UPnP: the router did not answer in time."),
                UpnpState.Skipped => L.T("UPnP: not checked (the game holds the port, or no local network address was found)."),
                _ => L.T("UPnP: not available on this PC."),
            });
        if (outside == RouterOutside.ProviderNat) lines.Add(L.T("The router itself is behind your provider's shared address (CGNAT): an open port on it does not reach the internet."));
        else if (outside is RouterOutside.PrivateNat or RouterOutside.Mismatch) lines.Add(L.T("The router is behind another router or NAT: an open port on it does not reach the internet."));
        if (!remembered) lines.Add(L.T("This network could not be told apart, so the result is not remembered."));
        lines.Add(kind == NatKind.Blocked ? L.T("Verdict: friends can't reach you directly from this connection.") : L.T("Verdict: host directly."));
        var portOpen = gameReach == "open" || upnp?.Works == true || kind == NatKind.Open;
        if (kind == NatKind.Symmetric && !portOpen)
            lines.Add(L.T("If a friend can't join you, let that friend host: it needs no change on your router."));
        lines.AddRange(RouterTip(kind, upnp?.State, outside, portOpen, partyPort));
        return lines;
    }

    /// <summary>The optional router tip, shown last: only when UPnP found no router or the router refused the mapping, the
    /// port is not open another way, UDP works, and an open port on this router would reach the internet. FRITZ!Box as the
    /// example (its per-device permission is off by default), then one line for every other router.</summary>
    public static List<string> RouterTip(NatKind kind, UpnpState? upnp, RouterOutside outside, bool portOpen, int partyPort)
    {
        var tip = new List<string>();
        if (upnp is not (UpnpState.NoRouter or UpnpState.Refused) || portOpen || kind is NatKind.Blocked or NatKind.Offline) return tip;
        if (outside is RouterOutside.ProviderNat or RouterOutside.PrivateNat or RouterOutside.Mismatch) return tip;
        tip.Add("");
        tip.Add(L.T("Optional tip: more friends can join you when the router lets this PC open the party port by itself (UPnP)."));
        tip.Add(L.T("FRITZ!Box: Internet > Permit Access > find this PC, click Edit, tick \"Permit independent port sharing for this device\"."));
        tip.Add(L.F($"Other routers: turn on UPnP in the router's settings, or forward UDP and TCP port {partyPort} to this PC."));
        return tip;
    }
}
