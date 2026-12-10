using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Core.Online.Lobby;

namespace BloodborneLauncher.Core;

/// <summary>The host's options a guest's game starts with (<see cref="SeamlessSettings.PendingHostOptions"/>), per way of
/// joining. The player limit comes first: a host refuses a guest whose game started with another limit ("party rules
/// differ"), and the gameplay patches a game loads depend on it. The guest's own saved limit is only for its own hosting.
/// <list type="bullet">
/// <item>the public lobby's Join: the row's limit and start-up rules (<see cref="OfRow"/>);</item>
/// <item>the friends column's Join, an accepted invite, and "come along" / "join with guests": the limit in the friend's
/// status, the invite or the host's message (<see cref="OfParty"/>);</item>
/// <item>the Nightwatch VPN lobby's Join: the game's limit and relayed rules (<see cref="OfLobbyGame"/>);</item>
/// <item>a party heard on the local network: <see cref="PartyDiscovery.AdoptEnv"/> for its row's Join, and
/// <see cref="PartyDiscovery.HeardOptions"/> when Play joins the code or address it announces from;</item>
/// <item>a restart that follows the party to the Nightwatch VPN, and the join again after building the host's world: the
/// options of the join before (<see cref="SeamlessSettings.HostOptionsOfLastJoin"/>, <see cref="WorldRejoin.LastJoin"/>);</item>
/// <item>a party code typed by hand that nothing else tells about: the code carries no limit, so the game starts with the
/// guest's own; a host with another limit refuses once and tells its own (party_adopt.txt), which the next join uses.</item>
/// </list></summary>
public static class JoinOptions
{
    public static Dictionary<string, string> OfRow(LobbyRow row) => WithMax(LobbyRows.RulesEnv(row.Rules), row.Max);

    /// <summary>Null when the status tells no limit the launcher knows (the guest's own stays).</summary>
    public static Dictionary<string, string>? OfParty(FriendStatus party) =>
        WithMax(new Dictionary<string, string>(), party.Max) is { Count: > 0 } options ? options : null;

    public static Dictionary<string, string>? OfLobbyGame(LobbyGame game) =>
        WithMax(new Dictionary<string, string>(game.Rules ?? new Dictionary<string, string>()), game.Max) is { Count: > 0 } options ? options : null;

    private static Dictionary<string, string> WithMax(Dictionary<string, string> options, int max)
    {
        if (PartyDiscovery.PartySize(max) is { } size) options["BB_PARTY_MAX"] = size;
        return options;
    }
}
