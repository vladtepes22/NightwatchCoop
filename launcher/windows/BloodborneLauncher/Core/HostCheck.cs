namespace BloodborneLauncher.Core;

/// <summary>The question before hosting: Yes switches the party to the Nightwatch VPN, No hosts directly.</summary>
public sealed record HostQuestion(string Title, string Text, string Yes, string No, bool Remembered);

/// <summary>The Host check's decisions (friends.md E, F2 rows 1-5 and 12), pure: whether the check runs, and whether the
/// player is asked to use the Nightwatch VPN. The VPN is only ever offered when failure is certain (UDP blocked) or a join
/// really failed on this network before; everything else hosts directly with no question.</summary>
public static class HostCheck
{
    /// <summary>The one shared name of the VPN route in every fallback question (user, 10 Dec).</summary>
    public static string VpnName => L.T("the Nightwatch VPN");

    /// <summary>A check made this recently on the same network is used again at Host instead of asking STUN once more.</summary>
    public static readonly TimeSpan Fresh = TimeSpan.FromMinutes(10);

    /// <summary>The check runs for a host of the Online party type hosting directly: not on the VPN / LAN type nor on the
    /// Nightwatch VPN route (<paramref name="notDirect"/>), not when the route is
    /// pinned to a VPN adapter, not with a public address typed by hand (own port forward or own VPN), not while another
    /// VPN of the player's is up (Radmin and the like: that is the VPN / LAN use), and only where the Nightwatch VPN ships
    /// (else there is nothing to offer).</summary>
    public static bool Applies(bool hosting, bool notDirect, string vpnPref, string publicAddr, int ownVpnsUp, bool vpnShipped) =>
        hosting && !notDirect && vpnShipped && NetworkRoute.HostOverOf(vpnPref) != HostOver.Vpn
        && publicAddr.Trim().Length == 0 && ownVpnsUp == 0;

    /// <summary>The question to ask before the game starts, or null to host directly. <paramref name="localProblem"/>: the
    /// firewall, port or clock check found something; those come first and the VPN cannot help them (F2 rows 2-4).
    /// Offline is told by the connection banner, never answered with the VPN (row 1).</summary>
    public static HostQuestion? Question(NatKind kind, bool failedHere, bool localProblem)
    {
        if (localProblem || kind == NatKind.Offline) return null;
        if (failedHere)
            return new HostQuestion(L.T("Connection check"),
                L.F($"Last time, your game did not work without the VPN. Switch to {VpnName}?"), L.T("Yes"), L.T("No"), Remembered: true);
        if (kind == NatKind.Blocked)
            return new HostQuestion(L.T("Connection check"),
                L.F($"Friends can't reach you directly from this connection. Use {VpnName}?"), L.T("Yes"), L.T("No"), Remembered: false);
        return null;
    }

    /// <summary>A remembered result is reused when it is fresh; null means check now.</summary>
    public static NatKind? Cached(NetworkRecord? record, DateTime now) =>
        record is { Checked: { } at } && now - at < Fresh && now >= at && Enum.TryParse<NatKind>(record.Kind, out var kind) ? kind : null;

    /// <summary>The check's lines for "Check my connection" (no addresses: players share screenshots).</summary>
    public static List<string> Lines(NatReport nat, UpnpReport? upnp, RouterOutside outside, bool remembered, bool failedHere)
    {
        var lines = new List<string>
        {
            nat.Kind switch
            {
                NatKind.Blocked => L.T("UDP: blocked. STUN servers did not answer while the internet works."),
                NatKind.Offline => L.T("UDP: this PC is offline."),
                NatKind.Open => L.T("UDP: works. No NAT: the internet reaches this PC directly."),
                NatKind.Cone => L.T("UDP: works. NAT type: cone (friends can connect by hole punching)."),
                NatKind.Symmetric => L.T("UDP: works. NAT type: symmetric (direct joins need an open port or IPv6 on one side)."),
                NatKind.UdpWorks => L.T("UDP: works. NAT type: unknown (only one STUN server answered)."),
                _ => L.T("UDP: unclear (STUN is off, or the servers could not be asked)."),
            },
        };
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
        if (failedHere) lines.Add(L.T("On this network a friend could not reach your party before."));
        if (!remembered) lines.Add(L.T("This network could not be told apart, so the result is not remembered."));
        var question = Question(nat.Kind, failedHere, localProblem: false);
        lines.Add(question == null ? L.T("Verdict: host directly.") : L.F($"Verdict: {VpnName} is suggested when you host."));
        return lines;
    }
}
