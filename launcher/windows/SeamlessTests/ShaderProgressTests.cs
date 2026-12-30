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

        Check(!ShaderProgress.GiveUp(t, null, t.AddSeconds(89), limit) && ShaderProgress.GiveUp(t, null, t.AddSeconds(90), limit), "90 s without a count");
        var moving = new ShaderCount(3000, 4000, true, t.AddSeconds(200));
        Check(!ShaderProgress.GiveUp(t, moving, t.AddSeconds(201), limit), "gave up while the count moved");
        Check(ShaderProgress.GiveUp(t, moving, t.AddSeconds(290), limit), "a stuck count kept the splash");
        Check(!ShaderProgress.GiveUp(t, moving with { MovedUtc = t.AddSeconds(-5) }, t.AddSeconds(89), limit), "an older count shortened the wait");
    }
}
