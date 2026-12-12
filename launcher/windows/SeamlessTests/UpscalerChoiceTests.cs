using BloodborneLauncher.Core;

/// <summary>The Graphics page's upscaler list: FSR 3.1 is a choice on every GPU and a saved "fsr3" is kept; "fsr4" (our own
/// FSR 4 entry, gone) becomes "fsr"; "fsr411" falls back to "fsr" where fsr4vk is not offered.</summary>
internal static class UpscalerChoiceTests
{
    private static void Check(bool ok, string what)
    {
        if (!ok) throw new InvalidOperationException("Upscaler choices: " + what);
    }

    internal static void Run()
    {
        Check(Choices.MigrateUpscaler("fsr3", true) == "fsr3" && Choices.MigrateUpscaler("fsr3", false) == "fsr3", "a saved fsr3 is kept");
        Check(Choices.MigrateUpscaler("fsr4", true) == "fsr" && Choices.MigrateUpscaler("fsr4", false) == "fsr", "fsr4 becomes fsr");
        Check(Choices.MigrateUpscaler("fsr411", true) == "fsr411", "fsr411 stays where it is offered");
        Check(Choices.MigrateUpscaler("fsr411", false) == "fsr", "fsr411 becomes fsr where it is not offered");
        foreach (var kept in new[] { "fsr", "dlss", "taa", "off", null })
            Check(Choices.MigrateUpscaler(kept, false) == kept, "left alone: " + (kept ?? "unset"));
        if (OperatingSystem.IsWindows())
        {
            var values = Choices.Upscalers.Select(c => c.Value).ToArray();
            Check(values.Contains("fsr3") && values.Contains("fsr"), "FSR 3.1 is in the list beside FSR");
            Check(Choices.Upscalers.First(c => c.Value == "fsr3").Label == "FSR 3.1", "the label");
            Check(!values.Contains("fsr4"), "no FSR 4 entry");
        }
        Console.WriteLine("PASS: upscaler choices (FSR 3.1 kept, fsr4 migrated)");
    }
}
