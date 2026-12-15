namespace BloodborneLauncher.Core;

/// <summary>When the cover over a restart the launcher makes goes away (user, 11 Dec 2026: every restart but a crash shows
/// a black cover until the character is playable). The game's window dies with its process, so the launcher, which survives,
/// covers its place from just before the old game closes. The new game keeps its window hidden under the cover and shows it
/// when the character is in the world, at its first frame on the title, or when the player must see something; the cover
/// goes when that window shows. It must never hide something the player has to answer, so every doubt ends it.
/// A restart from the game's own menus (exit code 75) is bb-start's to cover, not the launcher's: engine/gpu/restart_cover.h
/// holds the whole design, and these names and limits are the same as there.</summary>
public static class RestartCoverRule
{
    /// <summary>The new game never started (a cancelled prompt, a refused start).</summary>
    public const double StartWaitS = 60;
    /// <summary>From the new game's start: the game shows its window by 90 s after it came at the latest
    /// (BB_REVEAL_LIMIT_S), so this is only for a game that hangs before.</summary>
    public const double ShowWaitS = 120;

    /// <summary>The variable that names the cover to the new game (BB_RESTART_COVER).</summary>
    public const string EnvName = "BB_RESTART_COVER";

    /// <summary>The token of the cover that stands now, for the start it covers; null: no cover.</summary>
    public static string? StartToken { get; set; }

    /// <summary>A cover's token: the owner's process id and a number ("&lt;pid&gt;.&lt;n&gt;", as bb-start's).</summary>
    public static string Token(int processId, int serial) => $"{processId}.{serial}";

    /// <summary>The event that stands while the cover does and is set when it ends: the hidden game shows at once then.</summary>
    public static string GoneEvent(string token) => @"Local\NightwatchCoverGone." + token;

    public enum Verdict { Keep, Done, GiveUp }

    /// <param name="sinceShownS">seconds since the cover came up.</param>
    /// <param name="sinceStartS">seconds since the new game was first seen running; negative while it has not started.</param>
    /// <param name="gameRunning">the launcher's game runs now.</param>
    /// <param name="launcherInFront">another window of the launcher (a question, an error) is in front.</param>
    /// <param name="windowShown">the new game's window is visible: it showed itself.</param>
    public static Verdict Decide(double sinceShownS, double sinceStartS, bool gameRunning, bool launcherInFront, bool windowShown)
    {
        if (launcherInFront) return Verdict.GiveUp;
        if (sinceStartS < 0) return sinceShownS > StartWaitS ? Verdict.GiveUp : Verdict.Keep;
        if (!gameRunning) return Verdict.GiveUp;           // it started and ended: the log or a dialog says why
        if (windowShown) return Verdict.Done;
        return sinceStartS > ShowWaitS ? Verdict.GiveUp : Verdict.Keep;
    }
}
