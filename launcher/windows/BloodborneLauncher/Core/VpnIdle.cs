namespace BloodborneLauncher.Core;

public enum VpnIdleAction { None, Disconnect, Connect }

/// <summary>Why the launcher looks now: a timer tick, or a moment the player may need the tunnel.</summary>
public enum VpnIdleTrigger { Tick, WindowActivated, CoopShown, Play }

/// <summary>What the launcher knows when it looks (visy 0.7.8 handoff, docs/nightwatch/INTEGRATION.md item 2).</summary>
public readonly record struct VpnIdleState(
    bool Wanted,           // the player connected in this launcher and has not pressed Disconnect since
    bool Owned,            // NightwatchVpn.OwnedHere
    bool Up,               // a tunnel address is on this PC
    bool Busy,             // a connect / disconnect is under way, or OpenVPN is being set up
    bool GameRunning,
    bool WindowActive,     // the launcher window is in front and not minimized
    DateTime? InactiveSince,
    DateTime Now);

/// <summary>
/// Drops a tunnel nobody uses and brings it back when needed, so a launcher left open does not hold a VPN address and
/// server capacity (on 2026-10-31, 18 of 30 connected players were in no game). Only for a connection the player made in
/// this launcher and still wants: a manual Disconnect keeps it off, and nothing here ever connects a player who never
/// pressed Connect. Never while the game runs, while a connect or disconnect is under way, or for another launcher's tunnel.
/// Always on, for host and guest alike: there is no setting for it (user, 4 Dec).
/// </summary>
public static class VpnIdle
{
    /// <summary>How long the launcher sits in the background, with no game running, before the tunnel goes.</summary>
    public static readonly TimeSpan IdleAfter = TimeSpan.FromMinutes(10);
    public static readonly TimeSpan PlayWait = TimeSpan.FromSeconds(15);

    public static VpnIdleAction Decide(in VpnIdleState s, VpnIdleTrigger trigger)
    {
        if (!s.Wanted || s.Busy) return VpnIdleAction.None;
        if (!s.Up)
            return trigger == VpnIdleTrigger.Tick ? VpnIdleAction.None : VpnIdleAction.Connect;
        if (trigger != VpnIdleTrigger.Tick || !s.Owned || s.GameRunning || s.WindowActive || s.InactiveSince is not { } since)
            return VpnIdleAction.None;
        return s.Now - since >= IdleAfter ? VpnIdleAction.Disconnect : VpnIdleAction.None;
    }
}
