namespace BloodborneLauncher.Core;

/// <summary>How a launcher pop-up (a dialog, an invite) comes up, so that it is never left behind other windows or in a
/// minimized launcher, and never takes the keyboard, mouse or pad from a running game.</summary>
public enum PopupPlan
{
    /// <summary>The player is in the launcher: the pop-up opens in it and takes the focus.</summary>
    InPlace,
    /// <summary>No game runs and the launcher is behind other windows or minimized: the launcher comes back and to the front
    /// with the pop-up in it, as its newest window. It gets the focus when Windows allows that (it never lets a program in
    /// the background take it by force; the taskbar button flashes then).</summary>
    LauncherToFront,
    /// <summary>A game runs (or the launcher is hidden, --play): the pop-up stands alone above every window, the game's
    /// included, and is not activated while the game runs: the game keeps its input until the player clicks the pop-up.</summary>
    AloneOnTop,
}

public static class PopupFront
{
    /// <param name="launcherActive">one of the launcher's windows is the active window.</param>
    /// <param name="launcherHidden">the launcher's window is not shown at all (--play).</param>
    public static PopupPlan Plan(bool launcherActive, bool gameRunning, bool launcherHidden) =>
        launcherActive ? PopupPlan.InPlace
        : gameRunning || launcherHidden ? PopupPlan.AloneOnTop
        : PopupPlan.LauncherToFront;

    /// <summary>Does a pop-up of this plan ask for the focus? Never from a running game.</summary>
    public static bool TakesFocus(PopupPlan plan, bool gameRunning) => plan != PopupPlan.AloneOnTop || !gameRunning;
}
