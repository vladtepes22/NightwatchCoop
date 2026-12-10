namespace BloodborneLauncher.Core.Online.Move;

/// <summary>The launcher's words for the move notices (the game's own questions are in engine online_ask_rules.h). The shared
/// name is "the Nightwatch VPN". Names were cleaned before they got here.</summary>
public static class MoveTexts
{
    public static string Title(MoveNotice kind) => kind switch
    {
        MoveNotice.VpnFailed => L.T("Nightwatch VPN"),
        MoveNotice.Refused => L.T("Join refused"),
        MoveNotice.NotFollowed or MoveNotice.HostMoving or MoveNotice.BroughtGuests => L.T("Party"),
        _ => L.T("Join"),
    };

    /// <summary>F2 row 13: the one final message, with what is left. The report action is the launcher's "copy logs".</summary>
    public static string VpnFailed(string why) =>
        L.T("Couldn't connect through the Nightwatch VPN either.") + (why.Length > 0 ? " " + why : "") + "\n\n" +
        L.T("What is left: play on the same local network (LAN), or use your own VPN (Radmin, ZeroTier or similar) and the VPN / LAN party type. If this keeps happening, send a report: copy the logs and post them in the Nightwatch Discord.");

    public static string Text(Notice n) => n.Kind switch
    {
        MoveNotice.HostStaying => string.Format(L.T("{0} is staying on this connection. You play on your own; try again later or use another way to connect."), n.Name),
        MoveNotice.HostNotHosting => string.Format(L.T("{0} isn't hosting right now, or their launcher's online features are off. Check the party code with them, or ask them to host again."), Host(n.Name)),
        MoveNotice.Refused => n.Detail.Length > 0
            ? string.Format(L.T("The host's game refused the join: {0}"), n.Detail)
            : L.T("The host's game refused the join (password, a full party or a different version)."),
        MoveNotice.VpnFailed => VpnFailed(n.Detail),
        MoveNotice.Moving => string.Format(L.T("{0} is moving the party to the Nightwatch VPN. Your game joins as soon as the party is there."), n.Name),
        MoveNotice.CodeArrived => string.Format(L.T("{0}'s party is on the Nightwatch VPN: your game joins it now."), n.Name),
        MoveNotice.MoveTimedOut => string.Format(L.T("{0}'s party did not arrive on the Nightwatch VPN in time. Ask them to host again."), n.Name),
        MoveNotice.HostMoveFailed => string.Format(L.T("{0} could not move the party to the Nightwatch VPN, so the move was called off."), n.Name),
        MoveNotice.NotFollowed => NotFollowed(n.Name, n.Count),
        MoveNotice.HostMoving => n.Count == 0
            ? L.T("Moving the party to the Nightwatch VPN: your game closes and hosts again there.")
            : string.Format(L.T("Moving the party to the Nightwatch VPN: {0} members are asked in their games; your game closes and hosts again there."), n.Count),
        MoveNotice.NoRoom => string.Format(L.T("{0} moved to {1}'s party, which has no free seat for you. You stay where you are."), n.Name, n.Detail),
        MoveNotice.BroughtGuests => n.Detail is "0" or ""
            ? string.Format(L.T("Your guests were asked to come along to {0}'s party."), n.Name)
            : string.Format(L.T("Your guests were asked to come along to {0}'s party; {1} could not come (no free seat) and were told."), n.Name, n.Detail),
        _ => "",
    };

    private static string Host(string name) => name.Length > 0 ? name : L.T("The host");

    private static string NotFollowed(string names, int silent)
    {
        var parts = new List<string>();
        if (names.Length > 0) parts.Add(string.Format(L.T("{0} stayed behind."), names));
        if (silent > 0) parts.Add(string.Format(L.T("{0} member(s) did not answer and were left behind."), silent));
        return string.Join(" ", parts);
    }
}
