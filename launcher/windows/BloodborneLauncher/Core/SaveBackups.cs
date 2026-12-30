using System.Globalization;
using System.IO;
using System.Security.Cryptography;
using System.Text;

namespace BloodborneLauncher.Core
{
    /// <summary>
    /// Copies of the current profile's savedata, made before each start when it changed since the
    /// last copy; the newest ten are kept, in launcher-backups\&lt;profile&gt;\&lt;time&gt; in the saves
    /// folder. Restoring first backs up what is there now.
    /// </summary>
    public static class SaveBackups
    {
        public const int Keep = 10;
        public const int PlayKeep = 6;
        public static readonly TimeSpan PlayEvery = TimeSpan.FromMinutes(10);
        private static readonly TimeSpan Quiet = TimeSpan.FromSeconds(30);
        private const string DuringPlay = "_play";
        private const string Stamp = "yyyy-MM-dd_HH-mm-ss";
        private const string BeforeRestore = "_before-restore";
        private const string FingerprintFile = "fingerprint.txt";
        // The live folder's name while its replacement moves in (Swap); the Python save tools use the same one.
        private const string Aside = ".replaced";

        /// <summary>Tests only: runs when the live folder is aside and its replacement is about to move in.</summary>
        internal static Action? BeforeInstall;

        public sealed record Backup(string Dir, DateTime When, long Bytes, bool MadeBeforeRestore, bool MadeDuringPlay = false);

        public static string SaveData(LauncherSettings s) => Path.Combine(GameEnvironment.UserDir(s), "savedata");

        /// <summary>launcher-backups\&lt;profile&gt;; a randomized world's saves (WorldSaves) keep theirs in worlds\&lt;its folder&gt;
        /// inside it, so restoring never puts one world's save into another world or the profile's own saves.</summary>
        public static string Folder(LauncherSettings s)
        {
            var profile = Path.Combine(GameEnvironment.SavesRoot(s), "launcher-backups", PlayerProfiles.Current(s));
            return Randomizer.Active(s) != null ? Path.Combine(profile, WorldSaves.RootName, Path.GetFileName(GameEnvironment.UserDir(s))) : profile;
        }

        // Which randomized world a world's backup folder belongs to: the backups outlive a deleted world, its name goes to the next.
        private const string WorldFile = "world.txt";

        /// <summary>The backup folders of the world folder <paramref name="name"/> of a profile (Folder, from the profile's
        /// folder: saves\ itself for Main, saves\profiles\&lt;name&gt; for the others).</summary>
        private static IEnumerable<string> WorldFolders(string profileFolder, string name)
        {
            yield return Path.Combine(profileFolder, "launcher-backups", PlayerProfiles.Main, WorldSaves.RootName, name);
            if (Path.GetDirectoryName(profileFolder) is { } profiles && Path.GetFileName(profiles) == "profiles" && Path.GetDirectoryName(profiles) is { } root)
                yield return Path.Combine(root, "launcher-backups", Path.GetFileName(profileFolder), WorldSaves.RootName, name);
        }

        /// <summary>Notes that the backups of this world folder are this world's (called before the world is deleted).</summary>
        internal static void MarkWorld(string profileFolder, string name, string code, string check)
        {
            foreach (var folder in WorldFolders(profileFolder, name)) MarkWorld(folder, code, check);
        }

        private static void MarkWorld(string folder, string code, string check)
        {
            try
            {
                var file = Path.Combine(folder, WorldFile);
                if (Directory.Exists(folder) && !File.Exists(file)) File.WriteAllText(file, code + " " + check + "\n");
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        }

        /// <summary>True when the backups under this folder name are another world's. Backups of earlier launchers say no world:
        /// they stay with the name.</summary>
        internal static bool OfAnotherWorld(string profileFolder, string name, string code, string check)
        {
            foreach (var folder in WorldFolders(profileFolder, name))
                try
                {
                    var file = Path.Combine(folder, WorldFile);
                    if (File.Exists(file) && File.ReadAllText(file).Trim() != code + " " + check) return true;
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
            return false;
        }

        /// <summary>This profile's backups, newest first.</summary>
        public static List<Backup> List(LauncherSettings s) => ListIn(Folder(s));

        /// <summary>The backups in a profile's backup folder, newest first. Reads the disk only (each
        /// backup's size too), so it can run on a worker thread.</summary>
        public static List<Backup> ListIn(string folder)
        {
            if (!Directory.Exists(folder)) return new();
            var list = new List<Backup>();
            foreach (var dir in Directory.GetDirectories(folder))
            {
                var name = Path.GetFileName(dir);
                var before = name.EndsWith(BeforeRestore, StringComparison.Ordinal);
                if (before) name = name[..^BeforeRestore.Length];
                var play = name.EndsWith(DuringPlay, StringComparison.Ordinal);
                if (play) name = name[..^DuringPlay.Length];
                if (DateTime.TryParseExact(name, Stamp, CultureInfo.InvariantCulture, DateTimeStyles.None, out var when))
                    list.Add(new Backup(dir, when, Size(dir), before, play));
            }
            return list.OrderByDescending(b => b.When).ToList();
        }

        /// <summary>Copies the savedata unless the newest backup already holds the same files.
        /// Returns the new backup's folder, or null when there was nothing new to copy. A backup that holds
        /// <paramref name="keep"/> (what is about to be put back) stays, however old it is.</summary>
        public static string? Create(LauncherSettings s, bool beforeRestore = false, string? keep = null)
        {
            var source = SaveData(s);
            if (!Directory.Exists(source) || !Directory.EnumerateFiles(source, "*", SearchOption.AllDirectories).Any())
                return null;
            var print = Fingerprint(source);
            if (!beforeRestore && List(s).FirstOrDefault() is { } newest && ReadFingerprint(newest.Dir) == print)
                return null;

            var target = Path.Combine(Folder(s), DateTime.Now.ToString(Stamp, CultureInfo.InvariantCulture) + (beforeRestore ? BeforeRestore : ""));
            if (Directory.Exists(target)) return null; // one a second is plenty
            // Copied beside it first: a half-made copy is never in the list.
            var staging = target + ".copying";
            try
            {
                if (Directory.Exists(staging)) Directory.Delete(staging, recursive: true);
                Copy(source, Path.Combine(staging, "savedata"));
                File.WriteAllText(Path.Combine(staging, FingerprintFile), print);
                Directory.Move(staging, target);
            }
            catch
            {
                try { DeleteTree(staging); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
                throw;
            }
            if (Randomizer.Active(s) is { } world) MarkWorld(Folder(s), world.Code, world.Hash);
            Prune(s, keep);
            return target;
        }

        public static string? CreateDuringPlay(LauncherSettings s)
        {
            var source = SaveData(s);
            if (!Directory.Exists(source)) return null;
            if (Directory.EnumerateFileSystemEntries(source, "*", SearchOption.AllDirectories).Any(Writing)) return null;
            var files = Directory.GetFiles(source, "*", SearchOption.AllDirectories).Where(f => !Staging(source, f)).ToList();
            if (files.Count == 0) return null;
            if (DateTime.UtcNow - files.Max(File.GetLastWriteTimeUtc) < Quiet) return null;
            var print = Fingerprint(source);
            if (List(s).FirstOrDefault() is { } newest && ReadFingerprint(newest.Dir) == print) return null;

            var target = Path.Combine(Folder(s), DateTime.Now.ToString(Stamp, CultureInfo.InvariantCulture) + DuringPlay);
            if (Directory.Exists(target)) return null;
            var staging = target + ".copying";
            if (Directory.Exists(staging)) Directory.Delete(staging, recursive: true);
            Copy(source, Path.Combine(staging, "savedata"));
            if (Fingerprint(source) != print)
            {
                Directory.Delete(staging, recursive: true);
                return null;
            }
            File.WriteAllText(Path.Combine(staging, FingerprintFile), print);
            Directory.Move(staging, target);
            Prune(s);
            return target;
        }

        private static void Prune(LauncherSettings s, string? keep = null)
        {
            var all = List(s);
            foreach (var old in all.Where(b => !b.MadeDuringPlay).Skip(Keep).Concat(all.Where(b => b.MadeDuringPlay).Skip(PlayKeep)))
            {
                if (keep != null && (Path.GetFullPath(keep) + Path.DirectorySeparatorChar)
                        .StartsWith(Path.GetFullPath(old.Dir) + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase)) continue;
                try { Directory.Delete(old.Dir, recursive: true); } catch { }
            }
        }

        private static bool Writing(string path)
        {
            var name = Path.GetFileName(path);
            return name.EndsWith(".lantern-work", StringComparison.OrdinalIgnoreCase) ||
                   name.EndsWith(".lantern-commit", StringComparison.OrdinalIgnoreCase);
        }

        /// <summary>Puts a backup's savedata back, after backing up the current one.</summary>
        public static void Restore(LauncherSettings s, Backup backup)
        {
            var from = Path.Combine(backup.Dir, "savedata");
            if (!Directory.Exists(from)) throw new DirectoryNotFoundException(L.T("This backup has no savedata folder."));
            if (!Directory.EnumerateFiles(from, "*", SearchOption.AllDirectories).Any())
                throw new IOException(L.T("This backup is empty, so your saves were left as they are."));
            Recover(GameEnvironment.UserDir(s));
            Create(s, beforeRestore: true, keep: backup.Dir);

            var target = SaveData(s);
            // Copied next to it first, so a failed copy leaves the current saves in place.
            var staging = target + ".restoring";
            if (Directory.Exists(staging)) Directory.Delete(staging, recursive: true);
            Copy(from, staging);
            Swap(staging, target);
        }

        /// <summary>Moves a finished copy in as the live folder. The live one goes aside first and is deleted only when the copy
        /// is in place; when that fails it comes back.</summary>
        internal static void Swap(string staging, string target)
        {
            if (!Directory.Exists(target))
            {
                Directory.Move(staging, target);
                return;
            }
            var aside = target + Aside;
            DeleteTree(aside);
            Directory.Move(target, aside);
            try
            {
                BeforeInstall?.Invoke();
                Directory.Move(staging, target);
            }
            catch
            {
                if (!Directory.Exists(target)) Directory.Move(aside, target);
                throw;
            }
            try { DeleteTree(aside); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        }

        /// <summary>A swap that was cut off (power, a crash) left a save folder only under its side name: it gets its own name
        /// back. Folders that are there are never touched. For the launcher's swaps and the Python tools' (.replaced, .undo-old).</summary>
        internal static void Recover(string userDir)
        {
            foreach (var data in new[] { "savedata", "savedata_party" }.Select(name => Path.Combine(userDir, name)))
            {
                PutBack(data);
                try
                {
                    if (!Directory.Exists(data)) continue;
                    foreach (var game in Directory.GetDirectories(data).SelectMany(Directory.GetDirectories))
                        PutBack(Path.Combine(game, SaveImport.SaveDir));
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
            }
        }

        private static void PutBack(string folder)
        {
            foreach (var aside in new[] { folder + Aside, folder + ".undo-old" })
                try
                {
                    if (!Directory.Exists(folder) && SaveGuard.HasFiles(aside)) Directory.Move(aside, folder);
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        }

        // Read-only files too (saves copied from a disc or a console export): Directory.Delete refuses those.
        private static void DeleteTree(string dir)
        {
            if (!Directory.Exists(dir)) return;
            foreach (var file in Directory.GetFiles(dir, "*", SearchOption.AllDirectories)) File.SetAttributes(file, FileAttributes.Normal);
            Directory.Delete(dir, recursive: true);
        }

        /// <summary>A save import's staging folder (SaveImport) or the folder it replaced (Swap): never part of the saves. One
        /// left by an older import held a whole Downloads folder, copied into every backup.</summary>
        private static bool Staging(string from, string path) =>
            Path.GetRelativePath(from, path).Split(Path.DirectorySeparatorChar)
                .Any(part => part.EndsWith(".importing", StringComparison.OrdinalIgnoreCase) ||
                             part.EndsWith(Aside, StringComparison.OrdinalIgnoreCase) || Writing(part));

        internal static void Copy(string from, string to)
        {
            Directory.CreateDirectory(to);
            foreach (var dir in Directory.GetDirectories(from, "*", SearchOption.AllDirectories).Where(d => !Staging(from, d)))
                Directory.CreateDirectory(Path.Combine(to, Path.GetRelativePath(from, dir)));
            foreach (var file in Directory.GetFiles(from, "*", SearchOption.AllDirectories).Where(f => !Staging(from, f)))
                File.Copy(file, Path.Combine(to, Path.GetRelativePath(from, file)), overwrite: true);
        }

        /// <summary>Names, sizes and times of the files: equal when nothing was saved since.</summary>
        internal static string Fingerprint(string dir)
        {
            var text = new StringBuilder();
            foreach (var file in Directory.GetFiles(dir, "*", SearchOption.AllDirectories).Where(f => !Staging(dir, f)).OrderBy(f => f, StringComparer.Ordinal))
            {
                var info = new FileInfo(file);
                text.Append(Path.GetRelativePath(dir, file)).Append('|').Append(info.Length).Append('|')
                    .Append(info.LastWriteTimeUtc.Ticks).Append('\n');
            }
            return Convert.ToHexString(SHA1.HashData(Encoding.UTF8.GetBytes(text.ToString())));
        }

        private static string? ReadFingerprint(string backup)
        {
            try { return File.ReadAllText(Path.Combine(backup, FingerprintFile)).Trim(); }
            catch { return null; }
        }

        private static long Size(string dir)
        {
            try { return Directory.GetFiles(dir, "*", SearchOption.AllDirectories).Sum(f => new FileInfo(f).Length); }
            catch { return 0; }
        }
    }
}
