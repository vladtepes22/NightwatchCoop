namespace BloodborneLauncher.Core.Online.Move;

/// <summary>The launcher's words for a failed join and for come along (the game's own questions are in engine
/// online_ask_rules.h). Names were cleaned before they got here.</summary>
public static class MoveTexts
{
    public static string Title(MoveNotice kind) => kind switch
    {
        MoveNotice.Refused => L.T("Join refused"),
        MoveNotice.BroughtGuests => L.T("Party"),
        _ => L.T("Join"),
    };

    public static string Text(Notice n) => n.Kind switch
    {
        MoveNotice.HostNotHosting => string.Format(L.T("{0} isn't hosting right now, or their launcher's online features are off. Check the party code with them, or ask them to host again."), Host(n.Name)),
        MoveNotice.Refused => n.Detail.Length > 0
            ? string.Format(L.T("The host's game refused the join: {0}"), n.Detail)
            : L.T("The host's game refused the join (password, a full party or a different version)."),
        MoveNotice.NoRoom => string.Format(L.T("{0} moved to {1}'s party, which has no free seat for you. You stay where you are."), n.Name, n.Detail),
        MoveNotice.BroughtGuests => n.Detail is "0" or ""
            ? string.Format(L.T("Your guests were asked to come along to {0}'s party."), n.Name)
            : string.Format(L.T("Your guests were asked to come along to {0}'s party; {1} could not come (no free seat) and were told."), n.Name, n.Detail),
        _ => "",
    };

    private static string Host(string name) => name.Length > 0 ? name : L.T("The host");
}
