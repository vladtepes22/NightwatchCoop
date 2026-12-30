using System.IO;
using BloodborneLauncher.Core;

/// <summary>The launcher's save backups, their restore and the save import (SaveBackups, SaveImport): a step that fails never
/// costs the live saves or the chosen backup. Temporary folders only.</summary>
internal static class SaveBackupsTests
{
    private const string Save = @"savedata\1\CUSA00207\SPRJ0005";

    private static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException("Save backups: " + message);
    }

    internal static void Run()
    {
        var root = Path.Combine(Path.GetTempPath(), "nw-savebackups-" + Guid.NewGuid().ToString("N"));
        var tests = new (string Name, Action<string> Test)[]
        {
            ("oldest", OldestBackup), ("half", HalfMadeBackup), ("old-half", OldBackupWithoutFingerprint), ("held-restore", RestoreWithHeldFile),
            ("held-import", ImportWithHeldFile), ("rollback", SwapRollsBack), ("interrupted", InterruptedSwap),
        };
        try
        {
            foreach (var (name, test) in tests) test(Path.Combine(root, name));
        }
        finally
        {
            SaveBackups.BeforeInstall = null;
            try { Directory.Delete(root, true); } catch (IOException) { }
        }
        Console.WriteLine("PASS: save backups (oldest backup restored, half-made backup, held file, failed and interrupted swap, import)");
    }

    private static void Put(string path, string text)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        File.WriteAllText(path, text);
    }

    private static LauncherSettings Player(string dir)
    {
        var s = new LauncherSettings();
        s.Set("user_dir", dir);
        Put(Path.Combine(dir, Save, "userdata0000"), "live character");
        Put(Path.Combine(dir, Save, "userdata0010"), "live system");
        return s;
    }

    private static string Backup(LauncherSettings s, string name, string text, bool print = true)
    {
        var dir = Path.Combine(SaveBackups.Folder(s), name);
        Put(Path.Combine(dir, Save, "userdata0000"), text);
        if (print) Put(Path.Combine(dir, "fingerprint.txt"), "of " + text);
        return dir;
    }

    private static void Live(string dir, string character, string system, string message)
    {
        Check(File.Exists(Path.Combine(dir, Save, "userdata0000")) && File.ReadAllText(Path.Combine(dir, Save, "userdata0000")) == character, message + " (character)");
        Check(File.Exists(Path.Combine(dir, Save, "userdata0010")) && File.ReadAllText(Path.Combine(dir, Save, "userdata0010")) == system, message + " (system file)");
    }

    // With a full list, the copy made before a restore pushed the oldest backup out: the one being restored.
    private static void OldestBackup(string dir)
    {
        var s = Player(dir);
        for (var day = 1; day <= SaveBackups.Keep; day++) Backup(s, $"2026-01-{day:00}_12-00-00", "day " + day);
        var oldest = SaveBackups.List(s).Last();
        SaveBackups.Restore(s, oldest);
        Check(File.ReadAllText(Path.Combine(dir, Save, "userdata0000")) == "day 1", "the oldest backup is restored");
        Check(Directory.Exists(oldest.Dir), "the restored backup is still there");
        Check(SaveBackups.List(s).Any(b => b.MadeBeforeRestore), "the saves from before the restore are in the list");
        Put(Path.Combine(dir, Save, "userdata0000"), "played on");
        SaveBackups.Create(s);
        Check(SaveBackups.List(s).Count == SaveBackups.Keep, "the next backup brings the list back to its limit");
    }

    private static void HalfMadeBackup(string dir)
    {
        var s = Player(dir);
        var failed = false;
        using (new FileStream(Path.Combine(dir, Save, "userdata0010"), FileMode.Open, FileAccess.Read, FileShare.None))
            try { SaveBackups.Create(s); } catch (IOException) { failed = true; }
        Check(failed, "a file that can't be read fails the backup");
        Check(SaveBackups.List(s).Count == 0, "a half-made backup is not offered");
        Check(Directory.GetDirectories(SaveBackups.Folder(s)).Length == 0, "nothing of it is left");
        Check(SaveBackups.Create(s) is { } made && File.ReadAllText(Path.Combine(made, Save, "userdata0010")) == "live system" &&
              File.Exists(Path.Combine(made, "fingerprint.txt")) && SaveBackups.List(s).Count == 1, "the next one is whole");
    }

    // A backup without its fingerprint (an earlier launcher's, or one put there by hand) stays in the list and restores.
    private static void OldBackupWithoutFingerprint(string dir)
    {
        var s = Player(dir);
        Backup(s, "2025-12-24_18-00-00", "from an earlier launcher", print: false);
        SaveBackups.Restore(s, SaveBackups.List(s).Single());
        Check(File.ReadAllText(Path.Combine(dir, Save, "userdata0000")) == "from an earlier launcher", "an earlier launcher's backup restores");
    }

    // Another program has one save file open: deleting the live folder first lost the other files.
    private static void RestoreWithHeldFile(string dir)
    {
        var s = Player(dir);
        Backup(s, "2026-01-01_12-00-00", "older");
        var failed = false;
        using (new FileStream(Path.Combine(dir, Save, "userdata0010"), FileMode.Open, FileAccess.Read, FileShare.Read))
            try { SaveBackups.Restore(s, SaveBackups.List(s).Single()); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { failed = true; }
        Check(failed, "a held file stops the restore");
        Live(dir, "live character", "live system", "the live saves are whole after a stopped restore");
    }

    private static void ImportWithHeldFile(string dir)
    {
        var s = Player(dir);
        var from = Path.Combine(dir, "usb", "SPRJ0005");
        Put(Path.Combine(from, "userdata0000"), "imported");
        Put(Path.Combine(from, "userdata0010"), "imported system");
        var failed = false;
        using (new FileStream(Path.Combine(dir, Save, "userdata0010"), FileMode.Open, FileAccess.Read, FileShare.Read))
            try { SaveImport.Import(s, from); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { failed = true; }
        Check(failed, "a held file stops the import");
        Live(dir, "live character", "live system", "the live saves are whole after a stopped import");
        SaveImport.Import(s, from);
        Live(dir, "imported", "imported system", "the next import goes in");
        Check(Directory.GetDirectories(Path.Combine(dir, "savedata", "1", "CUSA00207")).Length == 1, "an import leaves no side folder");
    }

    private static void SwapRollsBack(string dir)
    {
        var s = Player(dir);
        Backup(s, "2026-01-01_12-00-00", "older");
        SaveBackups.BeforeInstall = () => throw new IOException("held");
        var failed = false;
        try { SaveBackups.Restore(s, SaveBackups.List(s).Single()); } catch (IOException) { failed = true; }
        SaveBackups.BeforeInstall = null;
        Check(failed, "the failure is reported");
        Live(dir, "live character", "live system", "the live saves are back when the backup can't move in");
    }

    // The PC lost power between the two renames: the live folder is only there under its side name.
    private static void InterruptedSwap(string dir)
    {
        var s = Player(dir);
        Directory.Move(Path.Combine(dir, "savedata"), Path.Combine(dir, "savedata.replaced"));
        Put(Path.Combine(dir, Save.Replace("savedata", "savedata_party"), "userdata0000"), "party");
        var game = Path.Combine(dir, "savedata_party", "1", "CUSA00207");
        Directory.Move(Path.Combine(game, "SPRJ0005"), Path.Combine(game, "SPRJ0005.replaced"));
        SaveBackups.Recover(dir);
        Live(dir, "live character", "live system", "an interrupted restore gives the saves back");
        Check(File.ReadAllText(Path.Combine(game, "SPRJ0005", "userdata0000")) == "party", "an interrupted party import gives the saves back");
        Directory.CreateDirectory(Path.Combine(dir, "savedata.replaced"));
        File.WriteAllText(Path.Combine(dir, "savedata.replaced", "userdata0000"), "stale");
        SaveBackups.Recover(dir);
        Live(dir, "live character", "live system", "saves that are there are never touched");
    }
}
