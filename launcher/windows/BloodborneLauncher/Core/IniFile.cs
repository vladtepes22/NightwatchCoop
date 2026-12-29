using System.IO;

namespace BloodborneLauncher.Core
{
    /// <summary>
    /// bbport.ini: the port's own settings (upscaler, preset, controls, ...), also edited by the
    /// in-game menu. The edited keys are rewritten in place, missing ones
    /// appended, comments and unknown keys kept, and a key set to null is removed (a control
    /// binding back to its default).
    /// </summary>
    public sealed class IniFile
    {
        public static readonly (string Key, string Value)[] Defaults =
        {
            ("upscaler", "off"),  // off unless chosen, as the engine and a new package have it
            ("preset", "4"),
            ("sharpen", "1"),
            ("sharpness", "0.50"),
            ("object_motion", "1"),
            ("show_fps", "1"),
            ("compile_note", "1"),
            ("output_res", "1920x1080"),
            ("model_lod", "0"),
            ("graphics_shadow_resolution", "0"),
            ("graphics_local_shadow_resolution", "0"),
            ("graphics_motion_blur_quality", "0"),
            ("camera_tuning", "original"),
            ("live_resolution", "0"),
            ("frame_gen", "off"),
            ("frame_gen_cap", "1"),
            ("live_fps", "1"),
            ("smooth_menus", "0"),
            ("dlss_preset", "k"),
            ("fps_position", "0"),
            ("fps_scale", "1.00"),
            ("fps_text_color", "#FFFFFF"),
            ("fps_bg_color", "#0F0F0F"),
            ("fps_bg_opacity", "0.50"),
            ("fps_text_opacity", "1.00"),
            ("fps_border", "1"),
        };

        private readonly Dictionary<string, string?> _values = new(StringComparer.Ordinal);
        private List<string> _lines = new();
        /// <summary>Keys the launcher changed since the file was read: only these are written over it.
        /// The game edits the same file (in-game menu) while the launcher holds an older copy.</summary>
        private readonly HashSet<string> _changed = new(StringComparer.Ordinal);
        /// <summary>The file exists but the last <see cref="Load"/> could not read it (a save would replace what it holds).</summary>
        private bool _readFailed;
        /// <summary>The file as last read or written; a different one on disk was written by someone else.</summary>
        private string? _text;
        /// <summary>A save read values another writer put there; <see cref="Reload"/> still has to say so.</summary>
        private bool _external;

        public void Load()
        {
            _changed.Clear();
            _values.Clear();
            foreach (var (key, value) in Defaults)
                _values[key] = value;
            foreach (var effect in Choices.Effects)
                _values[effect.Key] = effect.Default ? "1" : "0";

            _lines = new List<string>();
            // Unreadable: this copy runs on the defaults, but Save() then leaves the file alone.
            var text = SettingsFile.ReadText(Paths.IniPath, out _readFailed);
            _text = text;
            if (text != null)
            {
                using var reader = new StringReader(text);
                while (reader.ReadLine() is { } line) _lines.Add(line);
            }

            foreach (var line in _lines)
            {
                if (!line.Contains('=') || line.TrimStart().StartsWith('#'))
                    continue;
                var at = line.IndexOf('=');
                _values[line[..at].Trim()] = line[(at + 1)..].Trim();
            }
        }

        /// <summary>Reads the file again if it changed on disk (the game's menu writes it while the launcher is open),
        /// keeping the launcher's changes not saved yet. True when a value differs from what was held: what shows the
        /// old one is built again.</summary>
        public bool Reload()
        {
            var text = SettingsFile.ReadText(Paths.IniPath, out var failed);
            if (!failed && !string.IsNullOrEmpty(text) && text != _text) ReadAgain();
            var changed = _external;
            _external = false;
            return changed;
        }

        /// <summary><see cref="Load"/> with the pending changes put back over it.</summary>
        private void ReadAgain()
        {
            var before = new Dictionary<string, string?>(_values, StringComparer.Ordinal);
            var mine = _changed.ToDictionary(k => k, k => _values.TryGetValue(k, out var v) ? v : null, StringComparer.Ordinal);
            Load();
            foreach (var (key, value) in mine)
            {
                _values[key] = value;
                _changed.Add(key); // Load() cleared it; stays pending until a write succeeds
            }
            if (!_readFailed && before.Keys.Union(_values.Keys).Any(k => before.GetValueOrDefault(k) != _values.GetValueOrDefault(k)))
                _external = true;
        }

        public void Save()
        {
            // What the game wrote meanwhile stays: the file is read again and only the launcher's own
            // changes go over it (PC Enhancements set in the game came back off after it exited).
            ReadAgain();
            if (_readFailed)
            {
                // Never write over a file that could not be read; the changes stay pending for the next save.
                SettingsFile.Warn(Paths.IniPath, "could not be read");
                return;
            }
            var written = new HashSet<string>(StringComparer.Ordinal);
            var output = new List<string>();
            foreach (var line in _lines)
            {
                if (line.Contains('=') && !line.TrimStart().StartsWith('#'))
                {
                    var key = line[..line.IndexOf('=')].Trim();
                    if (_values.TryGetValue(key, out var value))
                    {
                        if (value != null && written.Add(key))
                            output.Add($"{key}={value}");
                        written.Add(key);
                        continue;
                    }
                }
                output.Add(line);
            }

            if (_lines.Count == 0)
                output.Add("# bbport settings (in-game menu: menu_key (Insert by default) / L3+R3)");
            foreach (var (key, value) in _values)
                if (!written.Contains(key) && value != null)
                    output.Add($"{key}={value}");

            var joined = string.Join("\n", output) + "\n";
            if (!SettingsFile.Write(Paths.IniPath, joined, json: false))
                return;
            _text = joined;
            _lines = output;
            _changed.Clear();
        }

        /// <summary>The value, or null when the key is absent (e.g. a binding left at its default).</summary>
        public string? Raw(string key) => _values.TryGetValue(key, out var v) ? v : null;

        public string Get(string key, string fallback = "") => Raw(key) ?? fallback;

        public bool Flag(string key) => Get(key) == "1";

        public void Set(string key, string? value)
        {
            if (_values.TryGetValue(key, out var old) && old == value) return;
            _values[key] = value;
            _changed.Add(key);
        }

        /// <summary>bbport.ini's one-time changes done so far (the game's kSettingsRev,
        /// bbport_settings.h: whichever starts first does them). 1 (visy 0.7.2): party_rot=0 once,
        /// rot became off by default and older games saved their default 1 with every change.
        /// 2: model_lod -2 -> 0 once, Highest came back as an opt-in and older files still hold the
        /// -2 that 0.2.1 beta 1 read as 0. 3 (0.2.5): change_appearance=1 and rebirth=1 once, the Dream
        /// mirror and Rebirth (then at the Altar of Despair, now at the Doll) became on by default. 4 (0.3.0): the party defaults of
        /// <see cref="Rev4PartyOn"/> on and party_phantom_hp off once (user, 11 Nov 2026); each can be switched back off.
        /// 5 (0.3.2): ll_pacing=0 once, low-latency pacing became off by default (NW-69aae50).
        /// 6 (0.3.2, visy 0.8.2): party_settled_drop=1 once, Hold the screen until smooth became on by default.
        /// 7 (0.3.4 beta 4): rebirth=0 once for everyone, Rebirth at the Doll became off by default (user, 7 Dec 2026).
        /// 8 (launcher only, user 10 Dec 2026): party_ipv6=1 once (IPv6 on by default, friends.md C; DECISIONS 10 Dec), also
        /// written into a new file; the Host tab's party types "Online" and "Local" replaced "Nightwatch Online" and
        /// "UPnP/VPN/LAN" in the launcher's settings (Workspace, <see cref="HostTypes.MigrateSettings"/>); Local's "Show my
        /// party in the lobby browser" moved from party_discovery to the settings, as an Online party is always listed
        /// (<see cref="CoopHostMode.MigrateLanListed"/>).
        /// The engine reads a higher rev than its own as is: its next rev of its own is 9.</summary>
        public const int SettingsRev = 8;

        /// <summary>The party settings settings_rev 4 turned on once (bbport_settings.cpp does the same).</summary>
        public static readonly string[] Rev4PartyOn =
        {
            "party_guest_gather", "party_layer_travel", "party_chat", "party_give_items", "party_give_gear",
            "party_look_sync", "party_map_marks", "party_glyph_list", "party_guest_altar",
        };

        /// <summary>Applies the one-time changes a bbport.ini below <see cref="SettingsRev"/> still
        /// needs; a new file only gets the revision. Returns the revision it found (<see cref="SettingsRev"/> when current), so
        /// the launcher's own one-time changes of a revision can follow.</summary>
        public int MigrateRev()
        {
            if (!int.TryParse(Get("settings_rev", "0"), out var rev)) rev = 0;
            if (rev >= SettingsRev) return rev;
            if (File.Exists(Paths.IniPath))
            {
                if (rev < 1) Set("party_rot", "0");
                if (rev < 2 && Get("model_lod", "0") == "-2") Set("model_lod", "0");
                if (rev < 3) { Set("change_appearance", "1"); Set("rebirth", "1"); }
                if (rev < 4)
                {
                    foreach (var key in Rev4PartyOn) Set(key, "1");
                    Set("party_phantom_hp", "0");
                }
                if (rev < 5) Set("ll_pacing", "0");
                if (rev < 6) Set("party_settled_drop", "1");
                if (rev < 7) Set("rebirth", "0");
                // rev < 8: IPv6 on once (a player can switch it off again); the party types and Local's lobby switch, in the
                // launcher's settings (Workspace).
                if (rev < 8) Set("party_ipv6", "1");
                Set("settings_rev", SettingsRev.ToString());
                Save();
            }
            else
            {
                // a new file: the engine's own default for party_ipv6 is still off (headless tests), so the launcher writes it
                Set("party_ipv6", "1");
                Set("settings_rev", SettingsRev.ToString());
            }
            return rev;
        }

        /// <summary>Every key with a value (shared settings).</summary>
        public IEnumerable<KeyValuePair<string, string>> Values =>
            _values.Where(kv => kv.Value != null).Select(kv => new KeyValuePair<string, string>(kv.Key, kv.Value!));
    }
}
