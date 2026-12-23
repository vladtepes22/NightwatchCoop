using System.Diagnostics;
using System.IO;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace BloodborneLauncher.Core;

internal static class SaveEditor
{
    internal static readonly JsonSerializerOptions Json = new() { PropertyNamingPolicy = JsonNamingPolicy.SnakeCaseLower };
    internal sealed record Slot([property: JsonPropertyName("slot")] int SlotNumber, string Name, int Level, int Echoes)
    {
        public override string ToString() => $"{SlotNumber + 1}: {Name} ({Level}, {Echoes})";
    }
    // Gender 0 female, 1 male; Voice 0 young, 1 mature, 2 aged; Origin 0 Milquetoast .. 8 Waste of Skin. Face: the save's
    // appearance block (235 bytes, base64), null when the save keeps none where the editor looks.
    internal sealed record Character(string Name, Dictionary<string, int> Stats, int Level, int Echoes, int Insight, int NgCycle,
        int Gender = 0, int Voice = 0, int Origin = 0, string? Face = null);
    internal const int FaceBytes = 235;
    // The item section of the storage box's list (0 inventory, 1 and 2 key items, 3 a gem in a weapon slot).
    internal const int StorageSection = 4;
    /// <summary>The most of an item the editor writes: 99, but the storage box takes the game's 600 Quicksilver Bullets (900) and
    /// Blood Vials (1000). The same rule as add_max_count in saveedit_cli.py.</summary>
    internal static int MaxCount(bool goods, int number, bool storage) => storage && goods && number is (900 or 1000) ? MaxStoredRefills : 99;
    internal const int MaxStoredRefills = 600;
    internal sealed class Item
    {
        public int Section { get; set; }
        public int Slot { get; set; }
        public string Kind { get; set; } = "";
        public string Hand { get; set; } = "";
        public int Number { get; set; }
        public string? Name { get; set; }
        public int Count { get; set; }
        public int? Level { get; set; }
        public int? MaxLevel { get; set; }
        // A PNG cut from the player's own game files (null when the game folder or the icon is missing).
        public string? Icon { get; set; }
        // A gem sitting in a weapon slot: shown, never counted or removed.
        public bool Locked { get; set; }
        public Gem? Gem { get; set; }
        public Socket[]? Sockets { get; set; }
    }
    // Type 1 blood gem, 2 rune; Sort 0 blood gem, 1 Caryll rune, 2 oath rune. Handles are unsigned 32-bit.
    internal sealed record Gem(long Handle, int Type, int Shape, int? Sort, bool Cursed, GemEffect[] Effects, Holder? SocketedIn = null, long Gen = 0);
    internal sealed record GemPreview(string? Name, string? Icon, bool Cursed);
    internal sealed record GemEffect(int Id, string? Text);
    internal sealed record Holder(int? Number, string? Name);
    internal sealed record Socket(int Shape, string? Gem);
    internal sealed record Flag(int Id, string Kind, string Group, string Label, bool On);
    // GestureItems: gestures held as items (an older editor added them; using one in game plays a broken effect).
    internal sealed record Findings(bool Phantom, string[] DuplicateKeys, bool WorldEmpty, string[]? GestureItems = null);
    // A gesture is learned or not; it is never an item. Id is its goods row (the name and icon).
    internal sealed record Gesture(int Id, string Name, string? Icon, bool On);
    internal sealed record Snapshot(string Revision, Character Character, Item[] Items, Flag[]? Flags = null, Findings? Findings = null, int? Moon = null,
        Gesture[]? Gestures = null, bool Storage = false);
    internal sealed record Backup(string Name, string Path, string Reason)
    {
        public override string ToString() => Name;
    }
    internal sealed record WriteResult(string? Backup);

    /// <summary>Writes the editor's own mods config with only the installed Nocturne folder enabled (what Game mode "Nocturne"
    /// does to mods.json) and returns its path; null when no Nocturne folder is installed.</summary>
    internal static string? WriteNocturneOnlyConfig(string modsDir, string path)
    {
        if (CuratedMods.FolderIn(modsDir) is not { } folder) return null;
        var nocturne = Path.GetFileName(folder);
        var profile = new System.Text.Json.Nodes.JsonObject
        {
            ["order"] = new System.Text.Json.Nodes.JsonArray(nocturne),
            ["disabled"] = new System.Text.Json.Nodes.JsonArray(Mods.Discover(modsDir).Where(n => n != nocturne)
                .Select(n => (System.Text.Json.Nodes.JsonNode?)n).ToArray()),
        };
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        File.WriteAllText(path, profile.ToJsonString() + "\n");
        return path;
    }

    internal static T Parse<T>(string text) => JsonSerializer.Deserialize<T>(text, Json)
        ?? throw new JsonException();

    /// <summary>The Python side of one editor window, kept running so a slot or a save type opens without a new process
    /// and a new read of the game's catalogue. Requests go one at a time. A worker that died is restarted once for a read;
    /// a write is never sent twice, it reports the failure.</summary>
    internal sealed class Worker(LauncherSettings settings) : IDisposable
    {
        private readonly SemaphoreSlim _turn = new(1, 1);
        private Process? _process;
        private string? _userDir;

        /// <summary>The user folder the requests read: the profile's own or a randomized world's (WorldSaves); null: the game's
        /// user folder now (GameEnvironment.UserDir).</summary>
        internal string UserDir => _userDir ?? GameEnvironment.UserDir(settings);

        /// <summary>Points the next requests at another user folder; the Python side starts again there (it reads its folder once).</summary>
        internal async Task UseUserDir(string folder)
        {
            await _turn.WaitAsync();
            try
            {
                if (string.Equals(_userDir, folder, StringComparison.OrdinalIgnoreCase)) return;
                _userDir = folder;
                Stop();
            }
            finally { _turn.Release(); }
        }

        // The mods config the Python side reads: null = the launcher's own (mods.json). The "Enable Nocturne" switch of the
        // editor points it at a file of its own, so the player's mod settings stay as they are.
        private string? _modsConfig;

        /// <summary>Reads mods from another config file (null: mods.json); the Python side starts again with it.</summary>
        internal async Task UseModsConfig(string? path)
        {
            await _turn.WaitAsync();
            try
            {
                if (string.Equals(_modsConfig, path, StringComparison.OrdinalIgnoreCase)) return;
                _modsConfig = path;
                Stop();
            }
            finally { _turn.Release(); }
        }

        private Process Start()
        {
            var start = new ProcessStartInfo(Paths.SeamlessPython)
            {
                UseShellExecute = false, CreateNoWindow = true, WorkingDirectory = Paths.PortDir,
                RedirectStandardOutput = true, RedirectStandardError = true, RedirectStandardInput = true
            };
            start.Environment["PYTHONUTF8"] = "1";
            foreach (var argument in new[] { Path.Combine(Paths.SeamlessScripts, "saveedit_cli.py"), "worker",
                         "--user", UserDir, "--kind", "solo",
                         "--game", GameEnvironment.GameDir(settings), "--mods", GameEnvironment.ModsDir(settings),
                         "--mods-config", _modsConfig ?? Mods.ProfilePath, "--allow-running" }) start.ArgumentList.Add(argument);
            var process = Process.Start(start) ?? throw new IOException(L.T("Could not open the save editor data."));
            process.ErrorDataReceived += (_, _) => { };
            process.BeginErrorReadLine();
            return process;
        }

        private async Task<string?> Exchange(string request)
        {
            _process ??= Start();
            try
            {
                await _process.StandardInput.WriteLineAsync(request);
                await _process.StandardInput.FlushAsync();
                return await _process.StandardOutput.ReadLineAsync();
            }
            catch (Exception e) when (e is IOException or ObjectDisposedException or InvalidOperationException) { return null; }
        }

        internal async Task<string> Run(string command, string kind, int? slot = null, object? edit = null, string? backup = null)
        {
            // Writes are allowed while the game runs (the window says why the loaded character wants the title screen).
            var writes = command is "apply" or "restore";
            var request = JsonSerializer.Serialize(new { command, kind, slot, backup, edit }, Json);
            await _turn.WaitAsync();
            try
            {
                var line = await Exchange(request);
                if (line == null)
                {
                    Stop();
                    if (writes) throw new IOException(L.T("Could not open the save editor data."));
                    line = await Exchange(request) ?? throw new IOException(L.T("Could not open the save editor data."));
                }
                using var reply = JsonDocument.Parse(line);
                if (reply.RootElement.TryGetProperty("result", out var result)) return result.GetRawText();
                var type = reply.RootElement.TryGetProperty("type", out var value) ? value.GetString() : "";
                throw new InvalidOperationException(type switch
                {
                    "EditConflict" => L.T("The save changed. Open the slot again before applying edits."),
                    _ => L.T("Could not complete the save operation. Check the values and save folder, then try again.")
                });
            }
            finally { _turn.Release(); }
        }

        private void Stop()
        {
            if (_process == null) return;
            try
            {
                _process.StandardInput.Close();  // it exits on the closed pipe
                if (!_process.WaitForExit(1000)) _process.Kill();
            }
            catch (Exception e) when (e is IOException or InvalidOperationException or System.ComponentModel.Win32Exception) { }
            _process.Dispose();
            _process = null;
        }

        public void Dispose() => Stop();
    }
}
