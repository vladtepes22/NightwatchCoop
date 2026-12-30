using System.IO;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core;

/// <summary>bbport.ini, mods.json, patches.json and settings.json are never written over a file that could not be read,
/// keep the last good one as .bak, are written through a temp file, and the ini keeps what the game wrote meanwhile.</summary>
internal static class SettingsSafetyTests
{
    private static readonly List<string> Failures = new();

    // Collects instead of throwing, so one run names every broken rule.
    private static void Check(bool ok, string what)
    {
        if (!ok) Failures.Add(what);
    }

    internal static void Run()
    {
        var dir = Path.Combine(Path.GetTempPath(), "nw-settings-safety-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(dir);
        var oldConfig = Environment.GetEnvironmentVariable("BB_CONFIG");
        var oldData = Environment.GetEnvironmentVariable("BB_DATA_DIR");
        try
        {
            Ini(dir);
            Ipv6(dir);
            Reload(dir);
            Json(dir);
            Damaged(dir);
            DiscoveryPort(dir);
        }
        finally
        {
            Environment.SetEnvironmentVariable("BB_CONFIG", oldConfig);
            Environment.SetEnvironmentVariable("BB_DATA_DIR", oldData);
            try { Directory.Delete(dir, true); } catch { }
        }
        if (Failures.Count > 0) throw new InvalidOperationException(string.Join("; ", Failures));
        Console.WriteLine("PASS: settings files are not written over an unreadable file, keep a .bak, leave no temp file, and the ini keeps the game's changes");
    }

    private static void Ini(string dir)
    {
        var path = Path.Combine(dir, "bbport.ini");
        Environment.SetEnvironmentVariable("BB_CONFIG", path);
        File.WriteAllText(path, "# mine\nupscaler=fsr\nshow_fps=0\n");

        // A normal save: the previous file stays as .bak, no temp file is left behind.
        var ini = new IniFile();
        ini.Load();
        ini.Set("sharpen", "0.80");
        ini.Save();
        Check(File.ReadAllText(path).Contains("sharpen=0.80") && File.ReadAllText(path).Contains("# mine"), "The ini save did not write the change");
        Check(File.Exists(path + ".bak") && File.ReadAllText(path + ".bak") == "# mine\nupscaler=fsr\nshow_fps=0\n", "The ini save kept no .bak of the old file");
        Check(!File.Exists(path + ".tmp"), "The ini save left a temp file behind");

        // The game changes another key (and adds one) while the launcher holds the old copy: that stays.
        File.WriteAllText(path, "# mine\nupscaler=fsr\nshow_fps=1\ngame_only=7\nsharpen=0.80\n");
        ini.Set("preset", "3");
        ini.Save();
        var text = File.ReadAllText(path);
        Check(text.Contains("show_fps=1") && text.Contains("game_only=7") && text.Contains("preset=3"), "A save undid what the game wrote meanwhile");

        // A file that cannot be read right now (held open for writing) is never replaced by defaults.
        var before = File.ReadAllText(path);
        var told = new List<string>();
        void Hear(string m) => told.Add(m);
        SettingsFile.Warned += Hear;
        try
        {
            ini.Set("preset", "5");
            using (new FileStream(path, FileMode.Open, FileAccess.Write, FileShare.ReadWrite | FileShare.Delete))
            {
                for (var i = 0; i < 2; i++)
                    try { ini.Save(); } catch (IOException) { } catch (UnauthorizedAccessException) { }
            }
            Check(File.ReadAllText(path) == before, "An unreadable ini was written over");
            Check(!File.Exists(path + ".tmp"), "A refused ini save left a temp file behind");
            Check(told.Count == 1 && told[0].Contains("bbport.ini") && !told[0].Contains("antern"), "The refused ini save was not reported once: " + string.Join(" | ", told));
            // The change is not lost: it goes in once the file reads again.
            ini.Save();
            Check(File.ReadAllText(path).Contains("preset=5") && File.ReadAllText(path).Contains("game_only=7"), "The pending ini change was lost after a refused save");
        }
        finally { SettingsFile.Warned -= Hear; }
    }

    /// <summary>settings_rev 8: IPv6 on once for an older file (also over a 0 it held), on in a new file, and a file already
    /// at rev 8 keeps its choice.</summary>
    private static void Ipv6(string dir)
    {
        var path = Path.Combine(dir, "ipv6.ini");
        Environment.SetEnvironmentVariable("BB_CONFIG", path);
        File.WriteAllText(path, "settings_rev=7\nparty_ipv6=0\n");
        var ini = new IniFile();
        ini.Load();
        Check(ini.MigrateRev() == 7 && ini.Get("party_ipv6", "") == "1" && File.ReadAllText(path).Contains("party_ipv6=1"), "settings_rev 8 did not turn IPv6 on");
        File.WriteAllText(path, "settings_rev=8\nparty_ipv6=0\n");
        ini = new IniFile();
        ini.Load();
        Check(ini.MigrateRev() == 8 && ini.Get("party_ipv6", "") == "0", "a player's IPv6 off was changed again at rev 8");
        File.Delete(path);
        ini = new IniFile();
        ini.Load();
        ini.MigrateRev();
        Check(ini.Get("party_ipv6", "") == "1", "a new bbport.ini has IPv6 off");
    }

    /// <summary>A damaged or locked settings.json never stops a start and is never replaced by the defaults unnoticed.</summary>
    private static void Damaged(string dir)
    {
        var file = Path.Combine(dir, "damaged.json");
        var language = Localization.Language;
        // A key written twice and a broken escape parse, then throw at the first use: damaged like any other.
        foreach (var text in new[]
                 {
                     "{\"ui_language\":\"de\",\"ui_language\":\"fr\"}",
                     "{\"party_name\":\"a\",\"key_bindings\":{\"x\":\"1\",\"x\":\"2\"}}",
                     "{\"ui_language\":\"\\ud800\"}",
                     "{\"ui_language\":\"de\", ",
                     "[1]",
                 })
        {
            File.Delete(file + ".broken");
            File.Delete(file + ".bak");
            File.WriteAllText(file, text);
            try
            {
                Localization.InitializeFrom(file);
                Check(Localization.Language == "en", "A damaged settings.json set the language: " + text);
                var settings = new LauncherSettings(file);
                settings.Load();
                settings.Map("key_bindings");
                Check(settings.Str("ui_language") == "en", "A damaged settings.json was half read: " + text);
                Check(File.Exists(file + ".broken") && File.ReadAllText(file + ".broken") == text, "A damaged settings.json was not kept: " + text);
            }
            catch (Exception e) { Check(false, $"A damaged settings.json threw {e.GetType().Name}: {text}"); }
        }

        const string Good = "{\"ui_language\":\"de\"}";
        File.WriteAllText(file, Good);
        Localization.InitializeFrom(file);
        Check(Localization.Language == "de", "The language was not read from settings.json");
        using (new FileStream(file, FileMode.Open, FileAccess.ReadWrite, FileShare.None))
        {
            Localization.InitializeFrom(file);
            Check(Localization.Language == "en", "A locked settings.json set a language");
            var settings = new LauncherSettings(file);
            settings.Load();
            settings.Set("ui_language", "fr");
            settings.Save();
        }
        Check(File.ReadAllText(file) == Good, "A locked settings.json was written over");
        Localization.Initialize(language);
    }

    /// <summary>What the game writes into bbport.ini while the launcher is open is read again, and no later save puts the
    /// old values back.</summary>
    private static void Reload(string dir)
    {
        var path = Path.Combine(dir, "reload.ini");
        Environment.SetEnvironmentVariable("BB_CONFIG", path);
        File.WriteAllText(path, "upscaler=fsr\nshow_fps=0\n");
        var ini = new IniFile();
        ini.Load();
        Check(!ini.Reload(), "An unchanged ini counted as changed");
        ini.Set("preset", "3");
        ini.Save();
        Check(!ini.Reload(), "The launcher's own save counted as the game's");

        ini.Set("sharpen", "0.80");  // pending: the game writes before the launcher saves
        File.WriteAllText(path, "upscaler=dlss\nshow_fps=1\npreset=3\n");
        Check(ini.Reload() && ini.Get("upscaler") == "dlss" && ini.Get("show_fps") == "1", "The game's change was not read again");
        Check(ini.Get("sharpen") == "0.80", "Reading again dropped a change not saved yet");
        Check(!ini.Reload(), "One change of the game was reported twice");
        ini.Set("show_fps", "1");  // a page built from the new values writes them back: no change of the launcher's
        ini.Save();
        var text = File.ReadAllText(path);
        Check(text.Contains("upscaler=dlss") && text.Contains("show_fps=1") && text.Contains("sharpen=0.80"), "A save after reading again lost a value");

        // A save that happens to read the game's change first still leaves it to be reported.
        File.WriteAllText(path, text.Replace("upscaler=dlss", "upscaler=taa"));
        ini.Set("preset", "4");
        ini.Save();
        Check(ini.Reload() && ini.Get("upscaler") == "taa", "A change read by a save was not reported");

        using (new FileStream(path, FileMode.Open, FileAccess.ReadWrite, FileShare.None))
            Check(!ini.Reload() && ini.Get("upscaler") == "taa", "A locked ini changed the values held");
    }

    /// <summary>A 0.3.4 settings file with the party port 9308 (its own "Move" fix saved it) hosts and joins again.</summary>
    private static void DiscoveryPort(string dir)
    {
        var file = Path.Combine(dir, "port.json");
        foreach (var mode in new[] { "host", "join" })
        {
            File.WriteAllText(file, "{\"party_mode\":\"" + mode + "\",\"party_name\":\"Hunter\",\"party_port\":\"9308\",\"party_code\":\"BBP3-X\",\"perf_defaults_b4\":true}");
            var settings = new LauncherSettings(file);
            settings.Load();
            Check(SeamlessSettings.MoveDiscoveryPort(settings) && settings.Str("party_port") == "9307" && SeamlessSettings.Validate(settings) == null,
                $"A saved port 9308 was not moved ({mode})");
            settings.Save();
            settings = new LauncherSettings(file);
            settings.Load();
            Check(!SeamlessSettings.MoveDiscoveryPort(settings) && settings.Str("party_port") == "9307", "The moved port was not saved");
            settings.Set("party_port", "9308");  // typed now: kept, and refused with the message
            settings.Save();
            settings = new LauncherSettings(file);
            settings.Load();
            Check(!SeamlessSettings.MoveDiscoveryPort(settings) && SeamlessSettings.Validate(settings) != null, "A port 9308 typed now was changed or accepted");
            File.Delete(file);
        }
        var fresh = new LauncherSettings(file);
        fresh.Load();
        Check(!SeamlessSettings.MoveDiscoveryPort(fresh) && fresh.Str("party_port") == "", "A new settings file got a port");
    }

    private static void Json(string dir)
    {
        Environment.SetEnvironmentVariable("BB_DATA_DIR", dir);
        var mods = Mods.ProfilePath;
        var list = new[] { new Mods.Entry("A", true), new Mods.Entry("B", false) };

        // Corrupt mods.json: kept as it is.
        File.WriteAllText(mods, "{ \"order\": [\"A\", ");
        Mods.Save(list);
        Check(File.ReadAllText(mods) == "{ \"order\": [\"A\", ", "A corrupt mods.json was written over");
        Check(!File.Exists(mods + ".tmp") && !File.Exists(mods + ".bak"), "A refused mods.json save left a temp or .bak file");

        // A good one: replaced, the old content kept as .bak, no temp file.
        File.WriteAllText(mods, "{\"order\":[\"Old\"],\"disabled\":[]}");
        Mods.Save(list);
        Check(JsonNode.Parse(File.ReadAllText(mods))!["order"]!.AsArray().Count == 2, "mods.json was not saved");
        Check(File.Exists(mods + ".bak") && File.ReadAllText(mods + ".bak") == "{\"order\":[\"Old\"],\"disabled\":[]}", "mods.json kept no .bak of the old file");
        Check(!File.Exists(mods + ".tmp"), "mods.json save left a temp file behind");

        // A bad file never becomes the .bak: the good copy survives a refused save and a later repair.
        File.WriteAllText(mods, "");
        Mods.Save(list);
        Check(File.Exists(mods + ".bak") && File.ReadAllText(mods + ".bak") == "{\"order\":[\"Old\"],\"disabled\":[]}", "An empty mods.json replaced the .bak");

        // settings.json: a broken file is not replaced by the defaults on the next save; a good one keeps a .bak.
        var file = Path.Combine(dir, "settings.json");
        File.WriteAllText(file, "{ \"ui_language\": \"de\", ");
        var broken = new LauncherSettings(file);
        broken.Load();
        broken.Set("ui_language", "fr");
        broken.Save();
        Check(File.Exists(file + ".broken") && File.ReadAllText(file + ".broken") == "{ \"ui_language\": \"de\", ",
            "A corrupt settings.json was not kept as settings.json.broken");
        Check(File.Exists(file) && File.ReadAllText(file).Contains("\"fr\"") && !File.Exists(file + ".tmp"),
            "Saving stayed refused after a corrupt settings.json was moved aside");
        File.Delete(file + ".broken");
        File.Delete(file + ".bak");
        File.WriteAllText(file, "{\"ui_language\":\"de\",\"extra_key\":\"kept\"}");
        var good = new LauncherSettings(file);
        good.Load();
        Check(good.Str("ui_language") == "de", "settings.json was not read");
        good.Set("ui_language", "fr");
        good.Save();
        Check(File.ReadAllText(file).Contains("\"fr\"") && File.ReadAllText(file).Contains("extra_key"), "settings.json was not saved");
        Check(File.Exists(file + ".bak") && File.ReadAllText(file + ".bak") == "{\"ui_language\":\"de\",\"extra_key\":\"kept\"}", "settings.json kept no .bak of the old file");
        Check(!File.Exists(file + ".tmp"), "settings.json save left a temp file behind");

        var patches = Patches.ProfilePath;
        File.WriteAllText(patches, "not json");
        Patches.Save(new List<(Patches.Patch Patch, bool On)>());
        Check(File.ReadAllText(patches) == "not json", "A corrupt patches.json was written over");
    }
}
