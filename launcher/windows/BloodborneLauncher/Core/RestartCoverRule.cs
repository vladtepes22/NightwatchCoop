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

    /// <summary>A restart that lands on the title (nothing continues the character): the cover goes once the new game's
    /// window has stood this long, so its first frames are drawn.</summary>
    public const double WindowSettleS = 2;
    /// <summary>The party status is read only this long after the new window came: before, the file may be the old game's.</summary>
    public const double StatusTrustS = 5;

    public enum Verdict { Keep, Done, GiveUp }

    /// <summary>The game's own restart file (party_relaunch.bat: set "NAME=value" lines) continues the character in a party:
    /// BB_PARTY_AUTOCONTINUE=1 and not a restart out of party mode (a game without the party writes no status to wait for).</summary>
    public static bool RelaunchContinues(string bat)
    {
        bool go = false, off = false;
        foreach (var raw in bat.Split('\n'))
        {
            var line = raw.Trim();
            if (line.Equals("set \"BB_PARTY_AUTOCONTINUE=1\"", StringComparison.OrdinalIgnoreCase)) go = true;
            if (line.Equals("set \"BB_PARTY=off\"", StringComparison.OrdinalIgnoreCase) || line.Equals("set \"BB_PARTY=\"", StringComparison.OrdinalIgnoreCase)) off = true;
        }
        return go && !off;
    }

    /// <param name="sinceShownS">seconds since the cover came up.</param>
    /// <param name="sinceStartS">seconds since the new game was first seen running; negative while it has not started.</param>
    /// <param name="gameRunning">the launcher's game runs now.</param>
    /// <param name="state">the fresh party_status.json state ("" without one).</param>
    /// <param name="characterInWorld">its local member is in the world.</param>
    /// <param name="launcherInFront">another window of the launcher (a question, an error, its main window) is in front.</param>
    /// <param name="untilWorld">the restart continues the character by itself: the cover waits for the world. False: it
    /// lands on the title, which is the player's to answer.</param>
    /// <param name="windowUpS">seconds the new game's window has existed; negative while it has none.</param>
    public static Verdict Decide(double sinceShownS, double sinceStartS, bool gameRunning, string state, bool characterInWorld, bool launcherInFront,
        bool untilWorld = true, double windowUpS = -1)
    {
        if (launcherInFront) return Verdict.GiveUp;
        if (sinceStartS < 0) return sinceShownS > StartWaitS ? Verdict.GiveUp : Verdict.Keep;
        if (!gameRunning) return Verdict.GiveUp;           // it started and ended: the log or a dialog says why
        if (!untilWorld) return windowUpS >= WindowSettleS ? Verdict.Done : sinceStartS > JoinWaitS ? Verdict.GiveUp : Verdict.Keep;
        if (characterInWorld) return Verdict.Done;
        if (state == "error") return Verdict.GiveUp;
        return sinceStartS > JoinWaitS ? Verdict.GiveUp : Verdict.Keep;
    }
}
