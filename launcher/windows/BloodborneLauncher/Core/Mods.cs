using System.Globalization;
using System.IO;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Xml.Linq;

namespace BloodborneLauncher.Core
{
    /// <summary>Mod folders and their load order (scripts/mods.py; profile in mods.json).</summary>
    public static class Mods
    {
        private static readonly HashSet<string> GameFolders = new(StringComparer.OrdinalIgnoreCase)
        {
            "action", "adhoc", "chr", "event", "facegen", "font", "map", "menu", "movie", "msg", "mtd",
            "obj", "other", "param", "paramdef", "parts", "remo", "script", "sfx", "shader", "sound",
        };

        private static readonly string[] Serials =
        {
            "CUSA03173", "CUSA00900", "CUSA00207", "CUSA00208", "CUSA00299", "CUSA01363",
            "CUSA03179", "CUSA03014", "CUSA03023",
        };

        private static readonly string[] LooseFileTypes = { ".txt", ".md", ".jpg", ".png", ".ini", ".toml" };

        public static string ProfilePath => Path.Combine(Paths.DataDir, "mods.json");

        /// <summary>Folders of `root` with an accepted layout, alphabetically.</summary>
        public static List<string> Discover(string root)
        {
            if (!Directory.Exists(root))
                return new List<string>();
            return Directory.GetDirectories(root)
                .Where(d => !Path.GetFileName(d).StartsWith('.')) // the launcher's own temporary folders (CuratedMods)
                .Where(HasContent)
                .Select(Path.GetFileName)
                .OfType<string>()
                .OrderBy(n => n, StringComparer.OrdinalIgnoreCase)
                .ToList();
        }

        private static bool HasContent(string folder)
        {
            try
            {
                return ContentRoot(folder);
            }
            catch
            {
                return false;
            }
        }

        private static string Child(string folder, string name) =>
            Directory.Exists(folder)
                ? Directory.EnumerateFileSystemEntries(folder)
                      .FirstOrDefault(e => string.Equals(Path.GetFileName(e), name, StringComparison.OrdinalIgnoreCase))
                  ?? Path.Combine(folder, name)
                : Path.Combine(folder, name);

        private static bool ContentRoot(string folder)
        {
            if (!Directory.Exists(folder))
                return false;
            foreach (var wrapper in new[] { "", "app0" }.Concat(Serials))
            {
                var baseDir = wrapper.Length > 0 ? Child(folder, wrapper) : folder;
                if (Directory.Exists(Child(baseDir, "dvdroot_ps4")))
                    return true;
            }

            var entries = Directory.EnumerateFileSystemEntries(folder)
                .Where(e => !Path.GetFileName(e).StartsWith('.')).ToList();
            var folders = entries.Where(Directory.Exists).ToList();
            if (folders.Count > 0 && folders.All(f => GameFolders.Contains(Path.GetFileName(f))))
                return true;
            if (folders.Count == 1 && !entries.Any(e => File.Exists(e) &&
                    !LooseFileTypes.Contains(Path.GetExtension(e), StringComparer.OrdinalIgnoreCase)))
                return ContentRoot(folders[0]);
            return false;
        }

        public sealed record Entry(string Name, bool Enabled);

        /// <summary>The mods in load order: the saved order first, new folders after, enabled.</summary>
        public static List<Entry> Load(string root)
        {
            var available = Discover(root);
            var order = new List<string>();
            var disabled = new HashSet<string>();
            try
            {
                if (File.Exists(ProfilePath) && JsonNode.Parse(File.ReadAllText(ProfilePath)) is JsonObject profile)
                {
                    order = profile["order"]?.AsArray().Select(n => n?.GetValue<string>() ?? "").ToList() ?? order;
                    disabled = profile["disabled"]?.AsArray().Select(n => n?.GetValue<string>() ?? "").ToHashSet() ?? disabled;
                }
            }
            catch
            {
                // A broken profile: everything enabled, alphabetical.
            }

            return order.Concat(available).Distinct().Where(available.Contains)
                .Select(n => new Entry(n, !disabled.Contains(n))).ToList();
        }

        /// <summary>A mod's clash with another enabled mod: the files both replace (up to 3 shown).</summary>
        public sealed record Conflict(string With, IReadOnlyList<string> Examples);

        /// <summary>For the enabled mods (in load order), the files two or more of them replace: per mod, the other mods it clashes
        /// with and up to 3 example paths. Paths are as in the content hash (lower case, '/', from the folder holding dvdroot_ps4;
        /// a leading dvdroot_ps4 is dropped so both layouts compare). A file listing only, no hashing.</summary>
        public static Dictionary<string, List<Conflict>> Conflicts(string root, IEnumerable<string> enabled)
        {
            var names = enabled.Distinct().ToList();
            var owners = new Dictionary<string, List<string>>(StringComparer.Ordinal);
            foreach (var name in names)
            {
                var folder = Path.Combine(root, name);
                if (!Directory.Exists(folder)) continue;
                try
                {
                    foreach (var (_, relative) in CuratedMods.GameFiles(folder))
                    {
                        var path = relative.StartsWith("dvdroot_ps4/", StringComparison.Ordinal) ? relative["dvdroot_ps4/".Length..] : relative;
                        if (!owners.TryGetValue(path, out var list)) owners[path] = list = new List<string>();
                        list.Add(name);
                    }
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException)
                {
                }
            }

            var found = new Dictionary<string, Dictionary<string, List<string>>>(StringComparer.Ordinal);
            foreach (var (path, list) in owners.Where(p => p.Value.Count > 1).OrderBy(p => p.Key, StringComparer.Ordinal))
                foreach (var a in list)
                {
                    if (!found.TryGetValue(a, out var withs)) found[a] = withs = new Dictionary<string, List<string>>(StringComparer.Ordinal);
                    foreach (var b in list.Where(b => b != a))
                    {
                        if (!withs.TryGetValue(b, out var examples)) withs[b] = examples = new List<string>();
                        if (examples.Count < 3) examples.Add(path);
                    }
                }
            return names.Where(found.ContainsKey).ToDictionary(n => n,
                n => names.Where(found[n].ContainsKey).Select(o => new Conflict(o, found[n][o])).ToList());
        }

        public static void Save(IEnumerable<Entry> mods)
        {
            var list = mods.ToList();
            var profile = new JsonObject
            {
                ["order"] = new JsonArray(list.Select(m => (JsonNode?)m.Name).ToArray()),
                ["disabled"] = new JsonArray(list.Where(m => !m.Enabled).Select(m => (JsonNode?)m.Name).ToArray()),
            };
            Directory.CreateDirectory(Paths.DataDir);
            SettingsFile.Write(ProfilePath, profile.ToJsonString(new JsonSerializerOptions { WriteIndented = true }) + "\n", json: true);
        }
    }

    /// <summary>Third-party shadPS4 XML patches for 01.09 (scripts/patches.py; profile in patches.json).</summary>
    public static class Patches
    {
        public sealed record Patch(string Key, string Name, string File, string Author, string Note, bool DefaultOn,
            bool ChangesRegion = false, bool SetsResolution = false, bool Cosmetic = false);

        // Patches that change only what one machine draws or plays back: party members may differ in them. Every other
        // patch counts in the party patch hash, and a join with another set is refused. The same rule as
        // engine/start/party.cpp PatchIsCosmetic (and scripts/patches.py patch_is_cosmetic): keep the three in step.
        private static readonly HashSet<string> CosmeticNames = new(StringComparer.Ordinal)
        {
            "30 FPS++", "60 FPS++", "90 FPS++", "Uncap FPS++", "Sprint Fix (High FPS)", "60 FPS++ (Deltatime)",
            "Optimal 1080p", "Increased Graphics Heap Sizes",
            "Disable AA", "Disable Chromatic Aberration", "Disable DoF", "Disable Dynamic Light Shadows (perf increase)",
            "Disable Motion Blur (perf increase)", "Disable SSAO", "Enable Screen Space Reflections (READ NOTE)",
            "Model LOD -2 (Highest)", "Model LOD 1 (Lower)", "Model LOD 2 (Lowest)", "Performance Patch (perf increase)",
            "Intel Black Tonemap Fix", "Intel 12th Gen+ SFX workaround", "FMOD Crash Fix",
            "50% Text scale", "Skip Intro", "Unlock Game Region", "Bookmark and Capture outputs",
            "Increased camera distance", "Disable Camera Auto Rotation via Movement", "Sensitive Analog Input (easier to run)",
            "Party: Fast join", "Party: Fast rejoin", "Party: Fast bell sign", "Party: Fast multiplayer messages",
            "Party: Hide bell searching messages",
        };

        public static bool IsCosmetic(string name, string? partyMark)
        {
            var mark = (partyMark ?? "").Trim().ToLowerInvariant();
            if (mark == "cosmetic") return true;
            if (mark == "gameplay") return false;
            return CosmeticNames.Contains(name) || name.StartsWith("Resolution Patch ", StringComparison.Ordinal) ||
                   name.Contains("Light Grid", StringComparison.Ordinal);
        }

        // The game's region function (scripts/patches.py REGION_FUNCTION, as patch addresses).
        // "Unlock Game Region" makes it return a region with no Bloodborne server.
        private const long RegionStart = 0x23b9190, RegionEnd = 0x23b91e3;

        // The bytes a line writes (patch addresses), or null when it can't be read.
        private static (long Start, long End)? Range(XElement line)
        {
            var address = ((string?)line.Attribute("Address") ?? "").Trim();
            if (address.StartsWith("0x", StringComparison.OrdinalIgnoreCase))
                address = address[2..];
            if (!long.TryParse(address, NumberStyles.HexNumber, CultureInfo.InvariantCulture, out var at))
                return null;
            var value = ((string?)line.Attribute("Value") ?? "").Trim();
            var length = ((string?)line.Attribute("Type") ?? "bytes") switch
            {
                "bytes16" => 2,
                "bytes32" or "float32" => 4,
                "bytes64" or "float64" => 8,
                _ => Math.Max(1, value.Replace(" ", "").Length / 2),
            };
            return (at, at + length);
        }

        private static bool WritesRegion(XElement line) =>
            Range(line) is { } r && r.Start < RegionEnd && RegionStart < r.End;

        // The game's resolution and UI layout: the sites every community "Resolution Patch"
        // writes, read from the built-in one the engine uses as its template (scripts/patches.py
        // RESOLUTION_TEMPLATE).
        private const string ResolutionTemplate = "Resolution Patch 1280x720 (16:9)";

        private static List<(long Start, long End)> ResolutionFootprint()
        {
            try
            {
                var xml = XDocument.Load(Path.Combine(Paths.EngineDir, "patches", "Bloodborne.xml"));
                var template = xml.Descendants("Metadata").FirstOrDefault(m => (string?)m.Attribute("Name") == ResolutionTemplate);
                return template?.Descendants("Line").Select(Range).Where(r => r.HasValue).Select(r => r!.Value).ToList() ?? new();
            }
            catch
            {
                return new();
            }
        }

        /// <summary>The enabled patches that set the game's resolution and UI layout: while the
        /// output resolution isn't 1920 x 1080 it does that itself, and the patch would keep its
        /// own shape on screen (black bars) and stop the widescreen hooks.</summary>
        public static List<Patch> ResolutionSetting(string directory)
        {
            var profile = LoadProfile();
            return Discover(directory).Where(p => p.SetsResolution && IsOn(p, profile)).ToList();
        }

        /// <summary>The enabled patches that change the game's region: with one on, Play online
        /// fails ("Failure to acquire information from the Bloodborne server").</summary>
        public static List<Patch> RegionChanging(string directory)
        {
            var profile = LoadProfile();
            return Discover(directory).Where(p => p.ChangesRegion && IsOn(p, profile)).ToList();
        }

        public static string ProfilePath => Path.Combine(Paths.DataDir, "patches.json");

        /// <summary>"1.09" is "01.09" (patch files write either; scripts/patches.py same_app_version).</summary>
        private static bool IsSupportedVersion(string? value)
        {
            var parts = (value ?? "").Trim().Split('.');
            return parts.Length == 2 && int.TryParse(parts[0], out var major) && int.TryParse(parts[1], out var minor) &&
                   major == 1 && minor == 9;
        }

        public static List<Patch> Discover(string directory)
        {
            var found = new List<Patch>();
            // The player's patches folder (removed by 0.9.30's update cleanup, GitHub issue 44): made
            // again.
            try
            {
                Directory.CreateDirectory(directory);
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
            }

            var builtIn = Path.GetFullPath(Path.Combine(Paths.EngineDir, "patches", "Bloodborne.xml"));
            var footprint = ResolutionFootprint();
            // Bloodborne.xml is the engine's own template, never listed: a copy in the patches folder (an older
            // package's) would apply its frame-rate patches over the port's own (scripts/patches.py does the same).
            var files = (Directory.Exists(directory) ? Directory.GetFiles(directory, "*.xml") : Array.Empty<string>()).Where(p => !string.Equals(Path.GetFileName(p), Path.GetFileName(builtIn), StringComparison.OrdinalIgnoreCase));
            foreach (var path in files.Distinct().ToList())
            {
                XElement root;
                try
                {
                    root = XDocument.Load(path).Root!;
                }
                catch
                {
                    continue;
                }

                var ids = root.Descendants("ID").Select(e => e.Value.Trim()).Where(v => v.Length > 0).ToHashSet();
                if (ids.Count > 0 && !ids.Overlaps(GameCheck.SupportedTitles))
                    continue;

                foreach (var meta in root.Descendants("Metadata"))
                {
                    if (!IsSupportedVersion((string?)meta.Attribute("AppVer")) ||
                        ((string?)meta.Attribute("AppElf") ?? "eboot.bin") != "eboot.bin")
                        continue;
                    var name = (string?)meta.Attribute("Name") ?? "";
                    var file = Path.GetFileName(path);
                    found.Add(new Patch($"{file}/{name}", name.Length > 0 ? name : $"{file}/{name}", file,
                        (string?)meta.Attribute("Author") ?? "",
                        ((string?)meta.Attribute("Note") ?? "").Replace("\\n", "\n"),
                        string.Equals((string?)meta.Attribute("isEnabled"), "true", StringComparison.OrdinalIgnoreCase),
                        meta.Descendants("Line").Any(WritesRegion),
                        meta.Descendants("Line").Select(Range).Any(r => r is { } w &&
                            footprint.Any(f => f.Start < w.End && w.Start < f.End)),
                        IsCosmetic(name, (string?)meta.Attribute("Party"))));
                }
            }
            return found;
        }

        public static (HashSet<string> Enabled, HashSet<string> Disabled) LoadProfile()
        {
            try
            {
                if (File.Exists(ProfilePath) && JsonNode.Parse(File.ReadAllText(ProfilePath)) is JsonObject profile)
                {
                    var (enabled, disabled) = (Set(profile["enabled"]), Set(profile["disabled"]));
                    return (enabled, disabled);
                }
            }
            catch
            {
                // Broken: every patch at its file's default.
            }
            return (new HashSet<string>(), new HashSet<string>());

            static HashSet<string> Set(JsonNode? node) =>
                node?.AsArray().Select(n => n?.GetValue<string>() ?? "").ToHashSet() ?? new HashSet<string>();
        }

        public static bool IsOn(Patch patch, (HashSet<string> Enabled, HashSet<string> Disabled) profile) =>
            profile.Enabled.Contains(patch.Key) || (patch.DefaultOn && !profile.Disabled.Contains(patch.Key));

        /// <summary>Records the switches that differ from each file's isEnabled; patches of other
        /// folders keep their saved choice.</summary>
        public static void Save(IEnumerable<(Patch Patch, bool On)> shown)
        {
            var list = shown.ToList();
            var keys = list.Select(p => p.Patch.Key).ToHashSet();
            var (enabled, disabled) = LoadProfile();
            enabled.RemoveWhere(keys.Contains);
            disabled.RemoveWhere(keys.Contains);
            foreach (var (patch, on) in list)
            {
                if (on == patch.DefaultOn) continue;
                (on ? enabled : disabled).Add(patch.Key);
            }
            Write(enabled, disabled);
        }

        private static void Write(HashSet<string> enabled, HashSet<string> disabled)
        {
            var profile = new JsonObject
            {
                ["enabled"] = new JsonArray(enabled.OrderBy(k => k, StringComparer.Ordinal).Select(k => (JsonNode?)k).ToArray()),
                ["disabled"] = new JsonArray(disabled.OrderBy(k => k, StringComparer.Ordinal).Select(k => (JsonNode?)k).ToArray()),
            };
            Directory.CreateDirectory(Paths.DataDir);
            SettingsFile.Write(ProfilePath, profile.ToJsonString(new JsonSerializerOptions { WriteIndented = true }) + "\n", json: true);
        }
    }
}
