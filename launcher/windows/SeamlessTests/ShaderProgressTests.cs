using BloodborneLauncher.Core;

/// <summary>The shader count of a start (Core/ShaderProgress): the lines the engine's start writes, what is no count,
/// the end of a run, and how long the splash waits for the game's window.</summary>
internal static class ShaderProgressTests
{
    private static void Check(bool ok, string what)
    {
        if (!ok) throw new InvalidOperationException("Shader progress: " + what);
    }

    public static void Run()
    {
        var t = new DateTime(2026, 12, 30, 12, 0, 0, DateTimeKind.Utc);
        var none = DateTime.MinValue;
        var limit = TimeSpan.FromSeconds(90);
        ShaderProgress.Clear();
        Check(!ShaderProgress.Take("GPU cache CUSA03173: 941 shaders", t) && ShaderProgress.Current == null, "a log line was taken");
        Check(ShaderProgress.Take("Shader progress: none", t) && ShaderProgress.Current == null, "an end without a run made a count");
        Check(ShaderProgress.Take("Shader progress: 412 / 941", t) && ShaderProgress.Current == new ShaderCount(412, 941, true, t), "a count was not read");
        foreach (var bad in new[] { "Shader progress: 942 / 941", "Shader progress: 0 / 0" })
            Check(ShaderProgress.Take(bad, t.AddSeconds(1)) && ShaderProgress.Current == new ShaderCount(412, 941, true, t), "taken as a count: " + bad);
        Check(ShaderProgress.Take("Shader progress: none", t.AddSeconds(2)) &&
              ShaderProgress.Current == new ShaderCount(412, 941, false, t.AddSeconds(2)), "the end of a run was not read");
        ShaderProgress.Clear();
        Check(ShaderProgress.Current == null, "a new start kept the old count");
        const string preparing = "Shader progress: preparing";
        Check(ShaderProgress.Take(preparing, t) && ShaderProgress.Current == new ShaderCount(0, 0, true, t, true), "preparing was not read");
        Check(ShaderProgress.Take(preparing, t.AddSeconds(3)) && ShaderProgress.Current == new ShaderCount(0, 0, true, t.AddSeconds(3), true), "preparing did not count as a move");
        Check(ShaderProgress.Take(preparing + " 40 / 2110", t.AddSeconds(3)) && ShaderProgress.Current == new ShaderCount(40, 2110, true, t.AddSeconds(3), true), "a step of the preparation");
        Check(ShaderProgress.Take(preparing + " 9 / 8", t.AddSeconds(4)) && ShaderProgress.Current == new ShaderCount(40, 2110, true, t.AddSeconds(3), true), "taken as a step");
        Check(ShaderProgress.Take("Shader progress: 5 / 9", t.AddSeconds(4)) && ShaderProgress.Current is { Preparing: false }, "a count after preparing");
        Check(ShaderProgress.Take(preparing, t.AddSeconds(5)) && ShaderProgress.Current == new ShaderCount(5, 9, true, t.AddSeconds(5)), "work after a count lost the count");
        ShaderProgress.Take("Shader progress: none", t.AddSeconds(6));
        Check(ShaderProgress.Take(preparing, t.AddSeconds(7)) && ShaderProgress.Current == new ShaderCount(0, 0, true, t.AddSeconds(7), true), "a second run kept the first one's count");
        ShaderProgress.Clear();

        Check(!ShaderProgress.GiveUp(t, null, none, t.AddSeconds(89), limit) && ShaderProgress.GiveUp(t, null, none, t.AddSeconds(90), limit), "90 s without a count");
        ShaderProgress.NoteStep("Boot image unchanged: reused", t.AddSeconds(80));
        Check(!ShaderProgress.GiveUp(t, null, ShaderProgress.StepUtc, t.AddSeconds(169), limit), "gave up while the start went on");
        ShaderProgress.NoteStep("Starting: 'bb-probe.exe'", t.AddSeconds(100));
        ShaderProgress.NoteStep("a line of the game", t.AddSeconds(180));
        Check(ShaderProgress.GiveUp(t, null, ShaderProgress.StepUtc, t.AddSeconds(190), limit), "the game's own lines kept the splash");
        ShaderProgress.Clear();
        Check(ShaderProgress.StepUtc == none, "a new start kept the old step");
        var moving = new ShaderCount(3000, 4000, true, t.AddSeconds(200));
        Check(!ShaderProgress.GiveUp(t, moving, none, t.AddSeconds(201), limit), "gave up while the count moved");
        Check(!ShaderProgress.GiveUp(t, moving, none, t.AddSeconds(379), limit), "gave up before the start ends a stuck compiler");
        Check(ShaderProgress.GiveUp(t, moving, none, t.AddSeconds(380), limit), "a stuck count kept the splash");
        Check(ShaderProgress.GiveUp(t, moving with { Running = false }, none, t.AddSeconds(290), limit), "the end of a run kept the splash longer");
        Check(!ShaderProgress.GiveUp(t, moving with { MovedUtc = t.AddSeconds(-5) }, none, t.AddSeconds(89), limit), "an older count shortened the wait");
    }
}
