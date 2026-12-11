namespace BloodborneLauncher.Core;

/// <summary>When the cover over a join's restart goes away (user, 11 Dec 2026: "keep the window open, black, and have the
/// game still restart"). The game's window dies with its process, so the launcher, which survives, covers its place from
/// just before the old game closes until the character stands in the new party; the boot screens, the title and the load
/// happen behind it. It must never hide something the player has to answer, so every doubt ends it.</summary>
public static class RestartCoverRule
{
    /// <summary>The new game never started (a cancelled prompt, a failed VPN connect, a refused start).</summary>
    public const double StartWaitS = 60;
    /// <summary>From the new game's start: boot, the link, Continue and the load are well inside this on a slow PC; a join
    /// that waits at the title for an answer (host not reachable) is shown after it at the latest.</summary>
    public const double JoinWaitS = 90;

    public enum Verdict { Keep, Done, GiveUp }

    /// <param name="sinceShownS">seconds since the cover came up.</param>
    /// <param name="sinceStartS">seconds since the new game was first seen running; negative while it has not started.</param>
    /// <param name="gameRunning">the launcher's game runs now.</param>
    /// <param name="state">the fresh party_status.json state ("" without one).</param>
    /// <param name="characterInWorld">its local member is in the world.</param>
    /// <param name="launcherInFront">another window of the launcher (a question, an error, its main window) is in front.</param>
    public static Verdict Decide(double sinceShownS, double sinceStartS, bool gameRunning, string state, bool characterInWorld, bool launcherInFront)
    {
        if (launcherInFront) return Verdict.GiveUp;
        if (sinceStartS < 0) return sinceShownS > StartWaitS ? Verdict.GiveUp : Verdict.Keep;
        if (!gameRunning) return Verdict.GiveUp;           // it started and ended: the log or a dialog says why
        if (characterInWorld) return Verdict.Done;
        if (state == "error") return Verdict.GiveUp;
        return sinceStartS > JoinWaitS ? Verdict.GiveUp : Verdict.Keep;
    }
}
