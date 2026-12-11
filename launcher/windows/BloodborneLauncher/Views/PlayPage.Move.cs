using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online.Move;

namespace BloodborneLauncher.Views;

/// <summary>Play page, party moves (friends.md F): the Nightwatch VPN for a move and the host type it hosts with.</summary>
public sealed partial class PlayPage
{
    /// <summary>The Nightwatch VPN for a party move: installed when missing on the player's in-game yes (the question said so;
    /// Windows asks for permission, the launcher does not ask again), enrolled, connected. Ok, or the reason (F2 row 13).</summary>
    internal async Task<VpnOutcome> ConnectVpnForMoveAsync()
    {
        if (NightwatchVpn.Shipped == null) return new VpnOutcome(false, L.T("This launcher has no Nightwatch VPN."));
        while (_vpn.Busy || _vpnSetup) await Task.Delay(500);
        _adapters = await Task.Run(NetworkRoute.Enumerate);
        if (VpnLobby.TunnelIp(_adapters) != null) return new VpnOutcome(true, "");
        _vpnNote = "";
        await ToggleVpn(byPlayer: true, agreed: true);
        if (VpnLobby.TunnelIp(_adapters) != null) return new VpnOutcome(true, "");
        return new VpnOutcome(false, _vpnNote.Length > 0 ? _vpnNote : L.T("The connection did not come up: the VPN server may be down, or a firewall blocks it."));
    }

    /// <summary>A host that moves its party hosts its Online party on the Nightwatch VPN route, as the Host check's Yes does
    /// (<see cref="SwitchToNightwatchVpn"/>).</summary>
    internal void UseNightwatchHostType()
    {
        if (NightwatchVpn.Shipped != null && !IsPublic) SetVpnRoute(true, HostTypes.WhyAsked);
    }
}
