namespace BloodborneLauncher.Core.Online.Friends;

/// <summary>What the launcher gathers for its own status (FriendsController, every couple of seconds): the game's
/// party_status.json and the party settings. <see cref="InternetCode"/> is party_code.txt's Internet code;
/// <see cref="TunnelIp"/> this PC's Nightwatch VPN address (null while the tunnel is down); <see cref="ModsLabel"/> the
/// host's mods label (CuratedMods.HostLabel, "" none).</summary>
public sealed record OwnInputs(bool Running, SeamlessSession.Status? Game, string InternetCode, bool VpnRoute, string? TunnelIp, int Port,
    string Password, bool OpenToFriends, int Max, string Build, string ModsLabel, string Name);

/// <summary>This player's <see cref="OwnState"/> from what the launcher sees (friends.md D): hosting only while the game
/// serves its party (party_status role "host" in a hosting state), in a party only while the guest's link is up, else
/// playing alone; the party code of the route (the Internet code, or the tunnel address "10.8.x.y:port" on the Nightwatch
/// VPN), the randomized world's code from the mods label, the players and area from the members, the NG cycle from the game
/// (party_status.json "ng", -1 unknown). Whether the code (or, with a password, only the lock) goes out is
/// <see cref="OwnStatus.Build"/>'s rule (always under Online; VPN / LAN's "Friends can see and join my party").</summary>
public static class OwnStateReader
{
    public static OwnState From(OwnInputs i)
    {
        var game = i.Running ? i.Game : null;
        var role = game == null ? "" : PartyStates.Hosting(game.role, game.state) ? "host" : PartyStates.InParty(game.role, game.state) ? "guest" : "";
        var code = role != "host" ? "" : i.VpnRoute ? (i.TunnelIp is { Length: > 0 } ip ? NetworkRoute.HostAddress(ip, i.Port) : "") : i.InternetCode.Trim();
        var mods = role == "host" && i.ModsLabel != "-" ? i.ModsLabel : "";
        var world = CuratedMods.WorldOf(mods, out _) is { } w && WorldCode.Decode(w.Code) is { Kind: WorldCodeKind.Ok, Canonical: { } canonical } ? canonical : "";
        var members = game?.members ?? Array.Empty<SeamlessSession.Member>();
        var local = members.FirstOrDefault(m => m is { local: true });
        var area = AreaNames.Name(local?.area, local?.chalice ?? 0);  // the game's map id as a name (a dungeon: its chalice's); "" when unnamed
        var players = Math.Max(1, members.Count(m => m is { connected: true } or { local: true }));
        var ng = game?.ng is >= 0 and <= FriendStatus.MaxNg ? game.ng : -1;
        return new OwnState(i.Running, role, area, players, i.Max, ng, i.Build, mods, world, i.VpnRoute ? PartyRoute.Vpn : PartyRoute.Direct,
            code, i.Password, i.OpenToFriends, role == "guest" ? WorldRejoin.HostName(game) ?? "" : "", i.Name);
    }
}
