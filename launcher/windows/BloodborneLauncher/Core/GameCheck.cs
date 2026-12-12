using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace BloodborneLauncher.Core
{
    public enum Health { Good, Warning, Bad }

    public sealed record GameStatus(Health Health, string Summary, string TitleId, string Version);

    /// <summary>
    /// A quick look at the game folder: eboot.bin present, and param.sfo naming a retail
    /// Bloodborne at version 01.09. The full check (the eboot.bin image hash, damaged shaders)
    /// is scripts/game_check.py, which the port runs at every start.
    /// </summary>
    public static class GameCheck
    {
        public static readonly string[] SupportedTitles =
        {
            "CUSA00900", "CUSA00207", "CUSA00208", "CUSA00299", "CUSA01363",
            "CUSA03179", "CUSA03173", "CUSA03014", "CUSA03023",
        };

        public const string SupportedVersion = "01.09";

        public static GameStatus Inspect(string gameDir)
        {
            if (string.IsNullOrWhiteSpace(gameDir))
                return new GameStatus(Health.Bad, L.T("No game folder chosen"), "", "");
            if (!File.Exists(Path.Combine(gameDir, "eboot.bin")))
                return new GameStatus(Health.Bad, L.T("No eboot.bin in this folder: choose the folder that contains it"), "", "");

            var sfo = ReadSfo(Path.Combine(gameDir, "sce_sys", "param.sfo"));
            var title = sfo.GetValueOrDefault("TITLE_ID", "?");
            var version = sfo.GetValueOrDefault("APP_VER", "?");
            // The update dumped beside the game (CUSA03173-UPDATE, as shadPS4 keeps it): the port
            // layers it over the game at start (scripts/mods.py update_folder).
            var update = UpdateFolder(gameDir);
            if (update != null && ReadSfo(Path.Combine(update, "sce_sys", "param.sfo")).GetValueOrDefault("APP_VER", "?") is var updated && updated != "?")
                version = updated;

            if (title != "?" && !SupportedTitles.Contains(title))
                return new GameStatus(Health.Bad,
                    L.F($"This is not a retail Bloodborne (found {title}): any region with update 1.09 is needed"), title, version);
            if (version != "?" && version != SupportedVersion)
                return new GameStatus(Health.Warning,
                    L.F($"Update 1.09 is needed: put the dumped 1.09 update beside the game as {Path.GetFileName(Path.TrimEndingDirectorySeparator(gameDir))}-UPDATE, or copy it into the game folder (found {version})"), title, version);
            if (title == "?")
                return new GameStatus(Health.Warning, L.T("sce_sys/param.sfo is missing or unreadable; the game may not start"), title, version);
            if (DamagedFilesText(gameDir) is { } damaged)
                return new GameStatus(Health.Warning, damaged, title, version);
            if (PatchedEboot(gameDir))
                return new GameStatus(Health.Warning, PatchedEbootText, title, version);

            return new GameStatus(Health.Good, update != null
                ? L.F($"Bloodborne {title}, version {version} (update from {Path.GetFileName(update)})")
                : L.F($"Bloodborne {title}, version {version}"), title, version);
        }

        /// <summary>Game files a copy that stopped half way leaves behind (clinic NW-9c4f91d): an empty file anywhere in
        /// dvdroot_ps4 (a complete dump has none; the game reopens one every frame behind an endless loading screen) and a
        /// map archive's header (.tpfbhd and the like) without its data half (.tpfbdt). A file the update beside the game
        /// holds instead is fine: the engine lays the update over the game. Up to <paramref name="max"/> paths relative to
        /// the game folder, and how many in all. bb-start logs the map folder's at every start (start/main.cpp).</summary>
        public static (List<string> Shown, int Total) DamagedFiles(string gameDir, int max = 5)
        {
            var shown = new List<string>();
            var total = 0;
            try
            {
                var root = Path.Combine(gameDir, "dvdroot_ps4");
                if (!Directory.Exists(root)) return (shown, 0);
                var update = UpdateFolder(gameDir);
                bool Replaced(string relative) =>
                    update != null && new FileInfo(Path.Combine(update, relative)) is { Exists: true, Length: > 0 };
                void Note(string full)
                {
                    var relative = Path.GetRelativePath(gameDir, full);
                    if (Replaced(relative)) return;
                    if (shown.Count < max) shown.Add(relative);
                    ++total;
                }
                var options = new EnumerationOptions { RecurseSubdirectories = true, IgnoreInaccessible = true, AttributesToSkip = 0 };
                foreach (var file in new DirectoryInfo(root).EnumerateFiles("*", options))
                {
                    var ext = file.Extension;
                    if (file.Length == 0 && !ext.EndsWith("bdt", StringComparison.OrdinalIgnoreCase)) Note(file.FullName);
                    else if (ext.EndsWith("bhd", StringComparison.OrdinalIgnoreCase))
                    {
                        var data = new FileInfo(Path.ChangeExtension(file.FullName, ext[..^3] + "bdt"));
                        if (!data.Exists || data.Length == 0) Note(data.FullName);
                    }
                }
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Security.SecurityException)
            {
                // Unreadable folder: the other checks say so.
            }
            return (shown, total);
        }

        /// <summary>The words for <see cref="DamagedFiles"/>' answer, or null when there is nothing to say.</summary>
        public static string? DamagedFilesText(string gameDir)
        {
            var (shown, total) = DamagedFiles(gameDir);
            if (total == 0) return null;
            var list = string.Join(", ", shown) + (total > shown.Count ? " " + L.F($"…and {total - shown.Count} more") : "");
            return L.F($"The game copy is incomplete: {list} empty or missing. An area that needs one of them loads without it or never finishes loading (an endless loading screen). Copy the game again from your dump, base game and update.");
        }

        /// <summary>The update the engine lays over the game at start (engine/scripts/mods.py update_folder, the same rule):
        /// <see cref="UpdateFolder"/>, unless the game is already at its version (APP_VER), when the engine leaves it out.
        /// Whatever reads the game's files as the game will see them (the randomizer) reads through this one.</summary>
        public static string? LaidOverGame(string gameDir)
        {
            if (UpdateFolder(gameDir) is not { } update) return null;
            var version = ReadSfo(Path.Combine(update, "sce_sys", "param.sfo")).GetValueOrDefault("APP_VER");
            return version != null && ReadSfo(Path.Combine(gameDir, "sce_sys", "param.sfo")).GetValueOrDefault("APP_VER") == version &&
                   !MissesUpdateFiles(update, gameDir) ? null : update;
        }

        /// <summary>Whether the game folder lacks any of the update's game files (dvdroot_ps4). A game counts as updated only
        /// with all of them: one where only eboot.bin and sce_sys were copied says 01.09 but has the base's map events
        /// (NW-bbc8683). Same rule as bb-start (start/mods.cpp MissingFromGame).</summary>
        public static bool MissesUpdateFiles(string update, string gameDir)
        {
            try
            {
                var root = Path.Combine(update, "dvdroot_ps4");
                if (!Directory.Exists(root)) return false;
                var gameRoot = Path.Combine(gameDir, "dvdroot_ps4");
                return Directory.EnumerateFiles(root, "*", SearchOption.AllDirectories)
                    .Any(f => !File.Exists(Path.Combine(gameRoot, Path.GetRelativePath(root, f))));
            }
            catch (Exception)
            {
                return false;
            }
        }

        /// <summary>The game update beside the game folder (&lt;game&gt;-UPDATE or &lt;game&gt;-patch, any case)
        /// with an eboot.bin, or null.</summary>
        public static string? UpdateFolder(string gameDir)
        {
            try
            {
                var game = new DirectoryInfo(Path.TrimEndingDirectorySeparator(gameDir));
                if (game.Parent is not { } parent) return null;
                return parent.EnumerateDirectories()
                    .Where(d => d.Name.Equals(game.Name + "-UPDATE", StringComparison.OrdinalIgnoreCase) ||
                                d.Name.Equals(game.Name + "-patch", StringComparison.OrdinalIgnoreCase))
                    .FirstOrDefault(d => File.Exists(Path.Combine(d.FullName, "eboot.bin")))?.FullName;
            }
            catch (Exception)
            {
                return null;
            }
        }

        public static string PatchedEbootText => L.T("eboot.bin is a pre-patched 1.09 (for example a 60 FPS package). It is not supported: the game plays at 30 FPS and holds a co-op party at 30. Copy the clean eboot.bin from your dumped 1.09 update over it; Nightwatch makes the 60 FPS itself.");

        /// <summary>Whether the eboot.bin this game folder starts with (the update's beside it, else its own)
        /// is the pre-patched 1.09 the engine found at its last start: bb-start's game check notes one in
        /// engine\out\prepared.json with that file's hash (start/prepare.cpp patched_note). Only known after
        /// one start; the engine's own check needs the eboot's loaded image, which this does not parse.</summary>
        public static bool PatchedEboot(string gameDir)
        {
            try
            {
                using var stamp = JsonDocument.Parse(File.ReadAllText(Path.Combine(Paths.BinariesDir, "prepared.json")));
                if (!stamp.RootElement.TryGetProperty("eboot_sha256", out var noted)) return false;
                var eboot = Path.Combine(UpdateFolder(gameDir) ?? gameDir, "eboot.bin");
                using var file = File.OpenRead(eboot);
                return string.Equals(Convert.ToHexString(SHA256.HashData(file)), noted.GetString(), StringComparison.OrdinalIgnoreCase);
            }
            catch (Exception)
            {
                return false;  // never started, or unreadable: nothing to say
            }
        }

        /// <summary>param.sfo: the PS4's key/value table (prepare.py sfo()).</summary>
        public static Dictionary<string, string> ReadSfo(string path)
        {
            var result = new Dictionary<string, string>(StringComparer.Ordinal);
            try
            {
                var data = File.ReadAllBytes(path);
                if (data.Length < 20 || data[0] != 0 || data[1] != 'P' || data[2] != 'S' || data[3] != 'F')
                    return result;
                var keys = BitConverter.ToInt32(data, 8);
                var values = BitConverter.ToInt32(data, 12);
                var count = BitConverter.ToInt32(data, 16);
                for (var i = 0; i < count; i++)
                {
                    var entry = 20 + i * 16;
                    var keyOffset = BitConverter.ToUInt16(data, entry);
                    var format = BitConverter.ToUInt16(data, entry + 2);
                    var size = BitConverter.ToInt32(data, entry + 4);
                    var offset = BitConverter.ToInt32(data, entry + 12);

                    var start = keys + keyOffset;
                    var end = Array.IndexOf(data, (byte)0, start);
                    var key = Encoding.ASCII.GetString(data, start, end - start);
                    var at = values + offset;
                    result[key] = format == 0x404
                        ? BitConverter.ToUInt32(data, at).ToString()
                        : Encoding.UTF8.GetString(data, at, size).TrimEnd('\0');
                }
            }
            catch
            {
                // Unreadable: whatever was parsed so far.
            }
            return result;
        }
    }
}
