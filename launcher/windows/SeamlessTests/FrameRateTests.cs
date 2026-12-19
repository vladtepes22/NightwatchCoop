using BloodborneLauncher.Core;

/// <summary>The Display page's frame rate: the presets stay, Custom takes a limit from 30 to 1000 that reaches the engine as
/// BB_FPS=uncap + BB_FPS_LIMIT (a cap only; the pacing is the uncapped one), a custom number that is a preset runs the preset,
/// and the background frame rate list offers 90 / 120 / 144 / 240.</summary>
internal static class FrameRateTests
{
    private static void Check(bool ok, string what)
    {
        if (!ok) throw new InvalidOperationException("Frame rate: " + what);
    }

    internal static void Run()
    {
        foreach (var preset in new[] { "60", "90", "120", "144", "uncap", "30" })
            Check(Choices.FpsModes.Any(c => c.Value == preset), $"the {preset} preset stays in the list");
        Check(Choices.FpsModes.Count(c => c.Value == Choices.Custom) == 1, "one custom entry");
        Check(GameEnvironment.ParseCustomFps("45") == 45 && GameEnvironment.ParseCustomFps(" 72 ") == 72, "45 and 72 parse");
        Check(GameEnvironment.ParseCustomFps("30") == 30 && GameEnvironment.ParseCustomFps("1000") == 1000, "30 and 1000 are the ends");
        foreach (var bad in new[] { "29", "1001", "0", "-45", "+45", "45.0", "4 5", "45fps", "", "99999999999" })
            Check(GameEnvironment.ParseCustomFps(bad) == null, $"\"{bad}\" is refused");
        Check(GameEnvironment.ParseCustomFps(null) == null, "no text is refused");

        var s = new LauncherSettings();
        var env = GameEnvironment.Build(s, applyMods: false);
        Check(env["BB_FPS"] == "60" && env["BB_FPS_LIMIT"] == "60" && env["BB_VBLANK_HZ"] == "60", "the default is the 60 preset");
        s.Set("fps_mode", "uncap");
        env = GameEnvironment.Build(s, applyMods: false);
        Check(env["BB_FPS"] == "uncap" && env["BB_FPS_LIMIT"] == "0" && env["BB_VBLANK_HZ"] == "0", "uncapped has no limit");

        s.Set("fps_mode", Choices.Custom);
        env = GameEnvironment.Build(s, applyMods: false);
        Check(GameEnvironment.Fps(s) == Choices.Custom && env["BB_FPS"] == "uncap" && env["BB_FPS_LIMIT"] == "45" && env["BB_VBLANK_HZ"] == "0",
            "a custom limit with no number yet is 45, uncapped timing");
        Check(GameEnvironment.FpsLabel(s) == "45 FPS", "the label names the number");
        s.Set("fps_custom", 1000);
        Check(GameEnvironment.Build(s, applyMods: false)["BB_FPS_LIMIT"] == "1000", "1000 reaches the engine");
        foreach (var preset in new[] { 30, 60, 90, 120, 144 })
        {
            s.Set("fps_custom", preset);
            env = GameEnvironment.Build(s, applyMods: false);
            Check(env["BB_FPS"] == preset.ToString() && env["BB_FPS_LIMIT"] == preset.ToString(), $"a custom {preset} runs the {preset} preset");
        }
        foreach (var bad in new[] { 29, 1001, 0, -60 })
        {
            s.Set("fps_custom", bad);
            env = GameEnvironment.Build(s, applyMods: false);
            Check(env["BB_FPS"] == "uncap" && env["BB_FPS_LIMIT"] == "45", $"a stored {bad} falls back to 45");
        }

        var background = EngineSwitches.All.First(sw => sw.Env == "BB_BACKGROUND_FPS").Options.Select(c => c.Value).ToArray();
        foreach (var rate in new[] { "10", "15", "30", "60", "90", "120", "144", "240", "0" })
            Check(background.Contains(rate), $"background {rate} is offered");
    }
}
