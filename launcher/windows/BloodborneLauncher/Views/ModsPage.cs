using System.Globalization;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Input;
using System.Windows.Controls.Primitives;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Threading;
using BloodborneLauncher.Core;
using Wpf.Ui.Controls;
using Button = Wpf.Ui.Controls.Button;
using RichTextBox = System.Windows.Controls.RichTextBox;
using TextBlock = System.Windows.Controls.TextBlock;

namespace BloodborneLauncher.Views
{
    /// <summary>Mod folders in priority order (dragged by the grip; #1 wins a clash), the merger (the ticked mods, in load
    /// order, written into one new mod folder), and the player's own (third-party) eboot patches from the patches folder.</summary>
    public sealed class ModsPage : LauncherPage
    {
        private readonly StackPanel _modList = new();
        private readonly StackPanel _patchList = new();
        private readonly TextBlock _modsHint, _patchesHint;
        // The mods as listed: #1 wins when two change the same file. mods.json, the engine and the merger keep load order
        // (the last loaded wins), so the list is reversed when it is read and saved, and for the merge.
        private List<Mods.Entry> _mods = new();
        private List<(Patches.Patch Patch, bool On)> _patches = new();
        private Dictionary<string, List<Mods.Conflict>> _clashes = new();
        private Dictionary<string, ModFeatureManifest.Verdict> _manifests = new();
        private readonly System.Windows.Controls.ComboBox _modeBox = new() { Width = 220, VerticalAlignment = VerticalAlignment.Center };
        private readonly ProgressRing _modeRing = new() { IsIndeterminate = true, Width = 18, Height = 18, Margin = new Thickness(0, 0, 10, 0), Visibility = Visibility.Collapsed };
        private readonly TextBlock _modeHint;
        private bool _modeSetting;

        // The merger: the ticked mods, in load order, go into one new mod folder. It does not turn the new mod on.
        private const int ShownLines = 3000; // the most log lines the box keeps; the log file has them all
        private readonly HashSet<string> _picked = new();
        private readonly CheckBox _allBox = TickBox(L.T("Select all mods"));
        private readonly List<FrameworkElement> _rows = new();
        private readonly List<Border> _shades = new(); // one per row: the grey layer over the mod being dragged
        private RowDrag? _drag;
        private readonly DispatcherTimer _dragScroll = new() { Interval = TimeSpan.FromMilliseconds(16) };
        private Grid? _header;
        private readonly Wpf.Ui.Controls.TextBox? _nameBox;
        private readonly Button? _merge;
        private readonly TextBlock? _mergeStatus;
        private readonly RichTextBox? _log;
        private readonly Paragraph _lines = new() { Margin = new Thickness(0) };
        private int _shown;
        private bool _busy;

        public ModsPage() : base(L.T("Mods & patches"),
            L.T("Extract each mod into its own folder (with dvdroot_ps4, or straight chr/, parts/ and so on). Applied when the game starts."))
        {
            Group(L.T("Mods"));
            foreach (var (label, value) in ModeChoices())
                _modeBox.Items.Add(new ComboBoxItem { Content = label, Tag = value });
            _modeBox.SelectionChanged += (_, _) => ModePicked();
            Add(Card(SymbolRegular.PuzzlePiece24, L.T("Load mods"), null,
                Row(_modeRing, _modeBox), out _modeHint));
            ShowMode();
            Add(Card(SymbolRegular.Folder24, L.T("Mods folder"), "", Row(
                SmallButton(L.T("Browse"), SymbolRegular.FolderOpen24, (_, _) =>
                {
                    if (PickFolder(L.T("Mods folder"), GameEnvironment.ModsDir(S)) is { } path)
                    {
                        S.Set("mods_dir", path);
                        Ws.SaveSoon();
                        RefreshMods();
                    }
                }),
                IconButton(SymbolRegular.Open24, L.T("Open in Explorer"), (_, _) => Paths.OpenFolder(GameEnvironment.ModsDir(S))),
                IconButton(SymbolRegular.ArrowClockwise24, L.T("Refresh the list"), (_, _) => RefreshMods())), out _modsHint));
            // One panel, so Sectionize keeps the header and the rows in the group's grey pane (a bare Grid ends the pane).
            Body.Children.Add(new StackPanel { Margin = new Thickness(10, 0, 0, 0), Children = { (_header = ListHeader()), _modList } });
            _dragScroll.Tick += (_, _) => DragScroll();

            if (Merger.Supported)
            {
                Group(L.T("Merger"));
                _nameBox = new Wpf.Ui.Controls.TextBox
                {
                    PlaceholderText = L.T("Name of the new mod"), PlaceholderEnabled = true, Width = 240, MaxLength = Merger.MaxName,
                    VerticalAlignment = VerticalAlignment.Center,
                };
                _nameBox.TextChanged += (_, _) => SyncMerge();
                _merge = SmallButton(L.T("Merge"), SymbolRegular.Merge24, async (_, _) => await MergeNow(), ControlAppearance.Primary);
                Add(Card(SymbolRegular.Box24, L.T("Merge into one mod"),
                    L.T("When two mods change the same thing, the one higher in the list wins.") + "\n" +
                    L.T("Writes a new folder in the Mods folder. Turn it on in the list above afterwards."), Row(_nameBox, _merge), out _mergeStatus));
                _log = new RichTextBox
                {
                    IsReadOnly = true, IsDocumentEnabled = false, Height = 200, Padding = new Thickness(8),
                    VerticalScrollBarVisibility = ScrollBarVisibility.Auto, HorizontalScrollBarVisibility = ScrollBarVisibility.Auto,
                    BorderThickness = new Thickness(1), FontSize = 12, Document = new FlowDocument(_lines) { PageWidth = 4000 },
                };
                _log.Document.SetResourceReference(FlowDocument.FontFamilyProperty, "MonoFont"); // a FlowDocument has its own default font
                _log.Document.FontSize = 12;
                _log.SetResourceReference(Control.ForegroundProperty, "TextFillColorPrimaryBrush");
                _log.SetResourceReference(Control.BackgroundProperty, "PanelDeepBrush");
                _log.SetResourceReference(Control.BorderBrushProperty, "CardStrokeColorDefaultBrush");
                var open = SmallButton(L.T("Open full log"), SymbolRegular.Open24, (_, _) => OpenLog(), ControlAppearance.Transparent);
                open.HorizontalAlignment = HorizontalAlignment.Left;
                open.Margin = new Thickness(0, 6, 0, 6);
                Body.Children.Add(open);
                Body.Children.Add(_log);
                ShowPrevious();
                SyncMerge();
            }

            Group(L.T("Patches"));
            Body.Children.Add(Text(L.T("shadPS4-format XML patches for version 01.09 that you put in the patches folder. Put each in a file of its own: Bloodborne.xml is replaced on every update. Patches marked Co-op: must match change gameplay, so every player in the party needs them on too; the others are your own choice."), "Faint"));
            IniCombo(SymbolRegular.Camera24, L.T("Follow camera"), L.T("Original keeps the game's camera distance, angle and follow speed at 60 FPS and above. Only with the Live FPS clock off (Display): the clock keeps the game's camera"), Choices.CameraTuning, "camera_tuning");
            foreach (var effect in Choices.Effects.Where(e => Choices.GameplayEffect(e.Key)))
            {
                var toggle = IniToggle(EffectIcon(effect.Key), effect.Title, effect.Hint, effect.Key, on: effect.Default);
                if (effect.Key is "debug_camera" or "debug_menu")
                {
                    var row = (SettingRow)Body.Children[^1];
                    row.TitleLine.Children.Add(CoopBadge());
                    _coopOff.Add((toggle, row.Hint, effect.Hint));
                }
            }
            // Not an Effects row (those map to the engine's Effects[] indices) and no co-op badge: it writes only the
            // player's own save and is not in the party patch hash (engine party_isz_chalice_rules.h).
            IniToggle(SymbolRegular.Wrench24, L.T("Isz chalice fix"),
                L.T("Fixes a game bug: after all of Isz's unique treasures, its dungeon pool never resets. Sets two flags in your own save once; turning it off does not undo them"),
                "isz_chalice_fix");
            // The game's Enhancements tab (bbport_settings.h; defaults as there): each player's own, outside the party patch
            // hash. They come with the Nightwatch menus (Display), which also carry the Doll's and the mirror's talk.
            IniToggle(SymbolRegular.Person24, L.T("Hunter's Dream mirror"),
                L.T("The Dream's mirror opens the appearance editor (the game's unused \"Put on Disguise\"). Needs Nightwatch menus in the game (Display)"),
                "change_appearance", on: true);
            IniToggle(SymbolRegular.ArrowCounterclockwise24, L.T("Rebirth at the Doll"),
                L.T("The Doll resets your level and attributes and gives the blood echoes back (the Altar of Despair when a mod changes her talk). Needs Nightwatch menus in the game (Display)"),
                "rebirth");
            IniToggle(SymbolRegular.ArrowRepeatAll24, L.T("Manual NG+"),
                L.T("After an ending you stay in the Hunter's Dream; ask the Doll to begin the next cycle. Needs Nightwatch menus in the game (Display)"),
                "manual_ng_plus");
            IniToggle(SymbolRegular.HeartPulse24, L.T("Absolution (calm NPCs you hit)"),
                L.T("An NPC that turned hostile because you hit it goes back to exactly the quest step it was at when you next wake in the Hunter's Dream (return there from any lamp); it is friendly and talks again on your next visit. Free, no item needed. It never revives a dead NPC and never undoes a story turn (an NPC the story made hostile stays hostile). Works in single player too. In a party each player's own world is forgiven by its own setting; a host's forgiving reaches the guests' saves that follow the host's NPC quests. Only NPCs that turned hostile on this version or later can be forgiven"),
                "absolution");
            Add(Card(SymbolRegular.Folder24, L.T("Patches folder"), "", Row(
                SmallButton(L.T("Browse"), SymbolRegular.FolderOpen24, (_, _) =>
                {
                    if (PickFolder(L.T("Patches folder"), GameEnvironment.PatchesDir(S)) is { } path)
                    {
                        S.Set("patches_dir", path);
                        Ws.SaveSoon();
                        RefreshPatches();
                    }
                }),
                IconButton(SymbolRegular.Open24, L.T("Open in Explorer"), (_, _) => Paths.OpenFolder(GameEnvironment.PatchesDir(S))),
                IconButton(SymbolRegular.ArrowClockwise24, L.T("Refresh the list"), (_, _) => RefreshPatches())), out _patchesHint));
            Body.Children.Add(_patchList);


            Ws.PortChanged += OnShown;
            SwitchChanged += ShowMode;
            OnRetire(() => { Ws.PortChanged -= OnShown; SwitchChanged -= ShowMode; _dragScroll.Stop(); });
            // Loaded, not OnShown: the Workshop calls OnShown while it builds this page, and the settings search builds pages it
            // never shows; Loaded comes only once the page is in the window.
            Loaded += (_, _) => Dispatcher.BeginInvoke(System.Windows.Threading.DispatcherPriority.ApplicationIdle, NocturneNewsAsync);
        }

        private static (string Label, string Value)[] ModeChoices() => new[]
        {
            (L.T("No mods"), "standard"), (L.T("My mods"), "my"), (L.T("Nocturne only"), "nocturne"), (L.T("Randomized world"), "world"),
        };

        /// <summary>The combo, the mod list and the lock (the game reads the mods at its start only).</summary>
        private void ShowMode()
        {
            var mode = Switching ?? CuratedMods.Mode(S);
            var busy = Switching != null;
            _modeRing.Visibility = busy ? Visibility.Visible : Visibility.Collapsed;
            // A download of known size fills the ring with the same percentage the hint shows; before the first byte, with no size,
            // and while the zip is unpacked it spins (no number it could show).
            var fraction = busy && SwitchDownloads ? DownloadFraction() : null;
            _modeRing.IsIndeterminate = fraction == null;
            _modeRing.Progress = (fraction ?? 0) * 100;
            _modeSetting = true;
            _modeBox.SelectedIndex = Array.FindIndex(ModeChoices(), c => c.Value == mode);
            _modeSetting = false;
            if (_modsShown != null && ModsKey() != _modsShown) DrawMods(); // order and on/off are My mods'; the merge ticks work in every mode
            // A randomized world is picked on the Randomizer page (or by joining one): its choice only shows while it plays.
            if (_modeBox.Items[^1] is ComboBoxItem worldItem) worldItem.Visibility = mode == "world" ? Visibility.Visible : Visibility.Collapsed;
            var locked = Ws.Game.Running;
            _modeBox.IsEnabled = !locked && !busy;
            if (busy)
                SetHint(_modeHint, SwitchDownloads ? DownloadText() : "");
            else
                SetHint(_modeHint, locked ? L.T("Close the game to change which mods load.") :
                    mode == "world" && Randomizer.Active(S) is { } world
                        ? L.F($"Randomized world {world.Code}: the game loads it and the mods it was built on. Pick another mode to leave it.")
                        : L.T("No mods: the game as it ships. My mods: the list below. Nocturne only: the curated mod, with your mods paused. Applied when the game starts."));
        }

        private async void ModePicked()
        {
            if (_modeSetting || Switching != null || _modeBox.SelectedItem is not ComboBoxItem { Tag: string mode } || mode == CuratedMods.Mode(S)) return;
            await ChooseMode(mode);
        }

        private async Task ChooseMode(string mode)
        {
            var error = await SwitchModeAsync(Ws, mode, null);
            ShowMode(); // the old mode again when it failed
            if (error is { Length: > 0 }) Prompt.Tell(L.T("Load mods"), error);
            _modsShown = null;
            RefreshMods();
        }

        /// <summary>Switches which mods load (the dropdown and the Workshop's one-time Nocturne popup). Picking Nocturne installs or updates it first, asking
        /// before the download. Returns null when switched, "" when the player declined, else the message to show; the mode is
        /// unchanged then.</summary>
        /// <paramref name="asked"/>: the player already agreed to the download (the Workshop popup gave its size), so no second
        /// question. <paramref name="update"/>: also bring an installed Nocturne to the newest version in another mode.
        internal static async Task<string?> SwitchModeAsync(Workspace ws, string mode, IProgress<double>? progress,
            bool asked = false, bool update = false)
        {
            if (ws.Game.Running) return L.T("Close the game to change which mods load.");
            if (Switching != null) return ""; // one switch at a time; every page already shows the one running
            Switching = mode;
            SwitchDownloads = mode == "nocturne" || update;
            SwitchProgress = 0;
            SwitchChanged?.Invoke();
            var shared = new Progress<double>(p => { SwitchProgress = p; SwitchChanged?.Invoke(); progress?.Report(p); });
            try { return await SwitchCoreAsync(ws, mode, shared, asked, update); }
            finally { Switching = null; SwitchDownloads = false; SwitchChanged?.Invoke(); }
        }

        /// <summary>The settings key of the last Nocturne version the Workshop popup told about.</summary>
        private const string ToldKey = "nocturne_told";
        private static bool _newsChecked;

        /// <summary>The first time the Workshop opens in a launcher run, whatever the Mods choice (user, 4 Nov: there only, not on
        /// Play): reads the manifest and, once per Nocturne version, offers Nocturne to a player without it or the update to one
        /// with an older version. Quiet when offline, while the game runs or a switch is under way. From Loaded, after the page
        /// is drawn (the Workshop calls OnShown while it builds this page, and the settings search builds pages it never shows).</summary>
        private async void NocturneNewsAsync()
        {
            if (_newsChecked || Ws.Game.Running || Switching != null) return;
            _newsChecked = true;
            var s = S;
            var dir = GameEnvironment.ModsDir(s);
            // The launcher's own install gets its version name ("Nocturne v1.0.1") now, not only at the next game start.
            if (await Task.Run(() => CuratedMods.NameFolder(s, dir)))
                Ws.SaveSoon();
            _modsShown = null; // the list may show the old folder name
            RefreshMods();
            ModManifest? manifest;
            try { manifest = await CuratedMods.FetchManifestAsync(); }
            catch (Exception) { return; } // offline or a bad manifest: the next launcher run tries again
            var installed = await Task.Run(() => CuratedMods.Installed(dir, manifest));
            var news = CuratedMods.StartNewsOf(manifest, installed, s.Str(ToldKey));
            // A Nocturne this Nightwatch cannot run (its manifest entry's requires): said once, never offered.
            if (manifest?.NeedsNewer(Updater.Current) is { } later && news == StartNews.None && !Ws.Game.Running && Switching == null &&
                !string.Equals(s.Str(ToldKey + "_newer"), later.Version, StringComparison.OrdinalIgnoreCase))
            {
                s.Set(ToldKey + "_newer", later.Version);
                Ws.SaveSoon();
                Prompt.Tell(L.T("Nocturne"), L.T("Nocturne {0} is out and needs Nightwatch {1} or newer. Update Nightwatch first; until then you keep the Nocturne your version runs.")
                    .Replace("{0}", later.Version).Replace("{1}", later.Requires));
            }
            if (news == StartNews.None || Ws.Game.Running || Switching != null) return;
            var newest = manifest!.Newest;
            s.Set(ToldKey, newest.Version);
            Ws.SaveSoon();
            var mb = ((int)Math.Ceiling(newest.Size / 1e6)).ToString(CultureInfo.CurrentCulture);
            string? error = null;
            if (news == StartNews.Try)
            {
                var text = L.T("Nocturne {0} is out: an optional mod made by the devs of Nightwatch that restores cut bosses, and adds new weapons and hunter tools. See what it adds {link}.")
                    .Replace("{0}", newest.Version) + NeedsText(newest);
                // Not asked yet: the switch's own question gives the download size.
                if (Prompt.ChooseWithLink(L.T("Nocturne"), text, L.T("here"), CuratedMods.NexusPage, L.T("Not now"), L.T("Try Nocturne")) == 1)
                    error = await SwitchModeAsync(Ws, "nocturne", null);
            }
            else
            {
                var text = L.T("Nocturne {0} is out (you have {1}). Update downloads it ({2} MB) and replaces your installed version. See what is new {link}.")
                    .Replace("{0}", newest.Version).Replace("{1}", installed.Version).Replace("{2}", mb) + NeedsText(newest);
                if (Prompt.ChooseWithLink(L.T("Nocturne"), text, L.T("here"), CuratedMods.NexusPage, L.T("Not now"), L.T("Update")) == 1)
                    error = await SwitchModeAsync(Ws, CuratedMods.Mode(s), null, asked: true, update: true);
            }
            ShowMode();
            _modsShown = null;
            RefreshMods();
            if (error is { Length: > 0 }) Prompt.Tell(L.T("Nocturne"), error);
        }

        /// <summary>" Needs Nightwatch X or newer." for a version that names one (manifest requires), else empty.</summary>
        private static string NeedsText(ModVersion v) =>
            v.Requires is { } r ? " " + L.T("Only for Nightwatch {0} or newer.").Replace("{0}", r) : "";

        /// <summary>The choice being switched to (Nocturne while it downloads), shown by the Mods page, the Host tab's Mods line
        /// until the switch ends; null when none runs. SwitchChanged fires on the UI thread.</summary>
        internal static string? Switching { get; private set; }
        internal static double SwitchProgress { get; private set; }
        /// <summary>The switch running downloads Nocturne (Nocturne mode, or an update from the Workshop popup).</summary>
        internal static bool SwitchDownloads { get; private set; }
        internal static event Action? SwitchChanged;
        /// <summary>The download's share done while it is under way and its size is known; null before its first report (or with no size
        /// from the server) and once it is complete (the zip is being unpacked).</summary>
        internal static double? DownloadFraction() => SwitchProgress is > 0 and < 1 ? SwitchProgress : null;
        internal static string DownloadText() => DownloadFraction() is { } f ? L.F($"Downloading Nocturne: {(int)(f * 100)}%")
            : SwitchProgress >= 1 ? L.T("Installing Nocturne…") : L.T("Downloading Nocturne…");

        private static async Task<string?> SwitchCoreAsync(Workspace ws, string mode, IProgress<double> progress, bool asked, bool update)
        {
            var s = ws.Settings;
            var dir = GameEnvironment.ModsDir(s);
            var before = s.Str(CuratedMods.ProfileKey);
            try
            {
                if (mode == "nocturne" || update)
                {
                    ModManifest? manifest = null;
                    string? unreachable = null;
                    try { manifest = await CuratedMods.FetchManifestAsync(); }
                    catch (Exception e) { unreachable = e.Message; }
                    var installed = await Task.Run(() => CuratedMods.Installed(dir, manifest));
                    var newest = manifest?.Newest;
                    var want = newest != null && (installed.Kind == InstalledKind.None ||
                        (installed.Kind == InstalledKind.Known && installed.Version != newest.Version)) ? newest : null;
                    if (update && want == null && unreachable != null)
                        return L.F($"The Nocturne download could not be reached: {unreachable}");
                    if (mode == "nocturne" && installed.Kind == InstalledKind.None && want == null)
                        return unreachable != null
                            ? L.F($"Nocturne is not installed and its download could not be reached: {unreachable}")
                            : L.T("Nocturne is not installed and no download is set up.");
                    if (want != null)
                    {
                        var mb = (int)Math.Ceiling(want.Size / 1e6);
                        var ok = asked || Prompt.Confirm(L.T("Nocturne"), installed.Kind == InstalledKind.None
                            ? L.F($"Nocturne {want.Version} is downloaded once ({mb} MB) and kept in your mods folder. Continue?") + NeedsText(want)
                            : L.F($"Nocturne {want.Version} is available ({mb} MB). It replaces your installed version. Continue?") + NeedsText(want), L.T("Download"));
                        if (!ok && installed.Kind == InstalledKind.None) return "";
                        if (ok)
                            await CuratedMods.InstallAsync(want, dir, progress, CancellationToken.None);
                    }
                }
                s.Set(CuratedMods.ProfileKey, mode);
                if (mode == "my") s.Set("mods_enabled", true); // the old Load mods switch: off reads as No mods (CuratedMods.Mode)
                CuratedMods.Apply(s, dir);
                ws.SaveSoon();
                return null;
            }
            catch (Exception e)
            {
                s.Set(CuratedMods.ProfileKey, before);
                return L.F($"Nocturne could not be set up: {e.Message}");
            }
        }

        public override void OnShown()
        {
            ShowMode();
            RefreshMods();
            RefreshPatches();
            UpdateCoopOff();
        }

        private static SymbolRegular EffectIcon(string key) => key switch
        {
            "skip_intro" => SymbolRegular.FastForward24,
            "debug_camera" => SymbolRegular.Camera24,
            "debug_menu" => SymbolRegular.Bug24,
            _ => SymbolRegular.Color24,
        };

        // Free camera and the debug menu are game patches that count in the party patch hash: in co-op every
        // player needs the same setting (a join with another one is refused naming them), and the rows say so.
        private void UpdateCoopOff()
        {
            var coop = SeamlessSettings.Enabled(S);
            foreach (var (_, hint, text) in _coopOff)
                SetHint(hint, coop ? L.T("Co-op: every player in the party needs the same setting, else joins are refused") : text);
        }

        // Marks a patch that counts in the party patch hash: in co-op every player needs the same setting.
        private static Border CoopBadge()
        {
            var badge = Badge(L.T("Co-op: must match"), warning: true);
            badge.ToolTip = L.T("Counts in co-op: every player in the party needs the same setting, else joins are refused");
            return badge;
        }

        private readonly List<(ToggleSwitch Toggle, TextBlock Hint, string? Text)> _coopOff = new();
        private int _modReads, _patchReads;
        private string? _modsShown, _patchesShown;

        /// <summary>Reads the mods folder on a worker thread; the list is made again only when it changed.</summary>
        private async void RefreshMods()
        {
            var read = ++_modReads;
            var dir = GameEnvironment.ModsDir(S);
            // The default folder is made so players have a place to drop mods; a picked folder that is gone stays gone.
            if (S.Str("mods_dir") is not { Length: > 0 })
                try { Directory.CreateDirectory(dir); } catch (Exception) { }
            List<Mods.Entry> mods;
            Dictionary<string, List<Mods.Conflict>> clashes;
            Dictionary<string, ModFeatureManifest.Verdict> manifests;
            try
            {
                var paused = CuratedMods.Mode(S) != "my";
                (mods, clashes, manifests) = await Task.Run(() =>
                {
                    var list = Mods.Load(dir);
                    list.Reverse();
                    return (list, paused ? new Dictionary<string, List<Mods.Conflict>>()
                        : Mods.Conflicts(dir, list.Where(m => m.Enabled && Listed(m)).Select(m => m.Name)),
                        list.ToDictionary(m => m.Name, m => ModFeatureManifest.Read(Path.Combine(dir, m.Name))));
                });
            }
            catch (Exception e)
            {
                Ws.Log(L.T("Could not read the mods folder: ") + e.Message, LogLevel.Warn);
                return;
            }
            if (read != _modReads) return;
            _mods = mods;
            _clashes = clashes;
            _manifests = manifests;
            _picked.IntersectWith(_mods.Where(Listed).Select(m => m.Name));
            var count = _mods.Count(Listed);
            var worlds = _mods.Count - count;
            SetHint(_modsHint, (count == 0 ? L.F($"{dir} — no mods") : count == 1 ? L.F($"{dir} — 1 mod") : L.F($"{dir} — {count} mods")) +
                (worlds == 0 ? "" : "\n" + (worlds == 1 ? L.T("1 randomized world is on the Randomizer tab.") : L.F($"{worlds} randomized worlds are on the Randomizer tab."))));
            if (ModsKey() == _modsShown) return;
            DrawMods();
        }

        /// <summary>Randomized worlds are not listed: the Randomizer tab plays, renames and deletes them, and My mods never
        /// loads one (CuratedMods.Apply). They keep their place in mods.json.</summary>
        private static bool Listed(Mods.Entry mod) => !Randomizer.IsWorld(mod.Name);

        private string ModsKey() => (Switching ?? CuratedMods.Mode(S)) + "|" + string.Join("|", _mods.Select(m => $"{m.Name}={m.Enabled}{ClashText(m)}{ManifestText(m)}"));

        /// <summary>The lines under an enabled mod that shares files with another enabled one.</summary>
        private string ClashText(Mods.Entry mod) =>
            !mod.Enabled || !_clashes.TryGetValue(mod.Name, out var list) ? "" :
                string.Join("\n", list.Select(c =>
                {
                    var files = string.Join(", ", c.Examples.Select(Path.GetFileName));
                    var wins = _mods.FindIndex(m => m.Name == mod.Name) < _mods.FindIndex(m => m.Name == c.With);
                    return wins ? L.F($"Overrides {c.With} files ({files})") : L.F($"{c.With} overrides these files ({files})");
                }));

        /// <summary>The lines under a mod with a nightwatch.json: name, version, author, needed Nightwatch, features, and the
        /// reason the engine will not load it (same rules as bb-start; a mod without one shows nothing).</summary>
        private string ManifestText(Mods.Entry mod)
        {
            if (!_manifests.TryGetValue(mod.Name, out var v) || !v.HasManifest) return "";
            var lines = new List<string>();
            if (v.Manifest is { } m)
            {
                var author = m.Author;
                var requires = m.Requires;
                var features = string.Join(", ", m.Features);
                var title = (m.Name.Length > 0 ? m.Name : m.Id) + (m.Version.Length > 0 ? " " + m.Version : "")
                    + (m.Author.Length > 0 ? " · " + L.F($"by {author}") : "");
                lines.Add(title);
                lines.Add(L.F($"Needs Nightwatch {requires} or newer") + " · "
                    + (m.Features.Count > 0 ? L.F($"Features: {features}") : L.T("No features")));
            }
            var detail = v.Detail;
            lines.Add(v.Problem switch
            {
                ModFeatureManifest.Problem.Bad => L.F($"Will not load: nightwatch.json is not valid ({detail})"),
                ModFeatureManifest.Problem.TooNew => L.F($"Will not load: needs Nightwatch {detail} or newer, update Nightwatch"),
                ModFeatureManifest.Problem.UnknownFeature => L.F($"Will not load: uses feature {detail}, which this Nightwatch does not have"),
                _ => "",
            });
            return string.Join("\n", lines.Where(l => l.Length > 0));
        }

        /// <summary>Which mods clash after a switch was flipped.</summary>
        private async void RefreshClashes()
        {
            var read = ++_modReads;
            var dir = GameEnvironment.ModsDir(S);
            var enabled = _mods.Where(m => m.Enabled && Listed(m)).Select(m => m.Name).ToList();
            try
            {
                var clashes = await Task.Run(() => Mods.Conflicts(dir, enabled));
                if (read != _modReads) return;
                _clashes = clashes;
                DrawMods();
            }
            catch (Exception e)
            {
                Ws.Log(L.T("Could not read the mods folder: ") + e.Message, LogLevel.Warn);
            }
        }

        private const double OrderWidth = 76; // the load order column, in the header and in each row

        private static CheckBox TickBox(string tip) => new()
        {
            MinWidth = 0, Width = 24, Padding = new Thickness(0), VerticalAlignment = VerticalAlignment.Center, ToolTip = tip,
            Visibility = Merger.Supported ? Visibility.Visible : Visibility.Collapsed,
        };

        /// <summary>A list line: the merge tick's column, then the rest.</summary>
        private static Grid Line(UIElement tick, FrameworkElement rest)
        {
            var grid = new Grid { Margin = new Thickness(0, 0, 0, 4) };
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(24) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            grid.Children.Add(tick);
            Grid.SetColumn(rest, 1);
            grid.Children.Add(rest);
            return grid;
        }

        /// <summary>The line over the list: the box that ticks every mod, Name, Load order.</summary>
        private Grid ListHeader()
        {
            _allBox.Click += (_, _) =>
            {
                _picked.Clear();
                if (_allBox.IsChecked == true) _picked.UnionWith(_mods.Where(Listed).Select(m => m.Name));
                DrawMods();
            };
            var name = Text(L.T("Name"), "Faint");
            name.Margin = new Thickness(14, 0, 0, 0);
            var mark = new SymbolIcon
            {
                // Right margin -18 = its own width: the words stay centred over the numbers, the mark hangs to their right.
                Symbol = SymbolRegular.Info16, FontSize = 12, Margin = new Thickness(6, 0, -18, 0), VerticalAlignment = VerticalAlignment.Center,
                ToolTip = L.T("When mods load the same files, mod #1 wins, then #2 and so on."), Cursor = Cursors.Help,
            };
            mark.SetResourceReference(TextElement.ForegroundProperty, "TextFillColorTertiaryBrush");
            ToolTipService.SetInitialShowDelay(mark, 150);
            var label = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Center };
            var words = Text(L.T("Load order"), "Faint");
            words.VerticalAlignment = VerticalAlignment.Center;
            label.Children.Add(words);
            label.Children.Add(mark);
            // Over the numbers: the row's padding and its switch are to the right.
            var order = new Grid { MinWidth = OrderWidth, HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 0, 14 + 48, 0), Children = { label } };
            var titles = new Grid { Margin = new Thickness(0, 6, 0, 2) };
            titles.Children.Add(name);
            titles.Children.Add(order);
            return Line(_allBox, titles);
        }

        private void DrawMods()
        {
            _modsShown = ModsKey();
            _modList.Children.Clear();
            _rows.Clear();
            _shades.Clear();
            var mine = (Switching ?? CuratedMods.Mode(S)) == "my";
            var listed = Enumerable.Range(0, _mods.Count).Where(i => Listed(_mods[i])).ToList();
            for (var at = 0; at < listed.Count; at++)
            {
                var index = listed[at];
                var row = at;
                var mod = _mods[index];
                var tick = TickBox(L.T("Include in the merge"));
                tick.IsChecked = _picked.Contains(mod.Name);
                tick.Click += (_, _) =>
                {
                    if (tick.IsChecked == true) _picked.Add(mod.Name); else _picked.Remove(mod.Name);
                    SyncMerge();
                };
                var toggle = new ToggleSwitch { IsChecked = mod.Enabled, IsEnabled = mine, VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(8, 0, 0, 0) };
                toggle.Click += (_, _) =>
                {
                    _mods[index] = mod with { Enabled = toggle.IsChecked == true };
                    SaveMods();
                    RefreshClashes();
                };
                // The grip starts the drag (the mouse is captured, no OLE drag: the list never leaves the page).
                var grip = new Border
                {
                    Child = new SymbolIcon { Symbol = SymbolRegular.ReOrderDotsVertical24, FontSize = 18 }, Background = Brushes.Transparent,
                    Padding = new Thickness(6), Cursor = Cursors.SizeAll, IsEnabled = mine, Opacity = mine ? 1 : 0.4,
                    VerticalAlignment = VerticalAlignment.Center, ToolTip = L.T("Drag to change the load order"),
                    Focusable = true, FocusVisualStyle = null,
                };
                grip.MouseLeftButtonDown += (_, e) =>
                {
                    e.Handled = true;
                    if (_busy || _drag != null) return;
                    _drag = new RowDrag(grip, row, e.GetPosition(_modList).Y);
                    grip.Focus();
                    grip.CaptureMouse();
                };
                grip.MouseMove += (_, e) => { if (_drag?.Grip == grip) DragTo(e.GetPosition(_modList).Y); };
                grip.MouseLeftButtonUp += (_, e) => { if (_drag?.Grip == grip) { e.Handled = true; EndDrag(true); } };
                grip.LostMouseCapture += (_, _) => { if (_drag?.Grip == grip) EndDrag(false); }; // alt-tab, another window
                grip.KeyDown += (_, e) => { if (e.Key == Key.Escape && _drag?.Grip == grip) { e.Handled = true; EndDrag(false); } };
                var number = new TextBlock { Text = (at + 1).ToString(CultureInfo.CurrentCulture), Width = OrderWidth, TextAlignment = TextAlignment.Center, VerticalAlignment = VerticalAlignment.Center };

                var clash = ClashText(mod);
                var card = Card(SymbolRegular.Box24, mod.Name, clash.Length > 0 ? clash : null, Row(grip, number, toggle), out _);
                if (!mod.Enabled) card.Opacity = 0.5; // off: faint, so the mods that load stand out
                if (mine)
                    card.ContextMenu = new System.Windows.Controls.ContextMenu
                    {
                        Items =
                        {
                            MoveItem(L.T("Move to top"), () => MoveTo(row, 0)),
                            MoveItem(L.T("Move to bottom"), () => MoveTo(row, listed.Count)),
                        },
                    };
                var line = Line(tick, card);
                var shade = new Border
                {
                    Background = new SolidColorBrush(Color.FromArgb(0x55, 0x9A, 0x9A, 0x9A)), CornerRadius = new CornerRadius(14),
                    IsHitTestVisible = false, Visibility = Visibility.Collapsed,
                };
                Grid.SetColumn(shade, 1);
                line.Children.Add(shade);
                _shades.Add(shade);
                _rows.Add(line);
                _modList.Children.Add(line);
            }
            if (_header != null) _header.Visibility = listed.Count > 0 ? Visibility.Visible : Visibility.Collapsed;
            SyncMerge();
        }

        /// <summary>A drag of the mod at <see cref="From"/>: where the press was, the rows' places when it began (their layout
        /// slots, which the moving transforms do not change), and where the mod would land now.</summary>
        private sealed class RowDrag(FrameworkElement grip, int from, double startY)
        {
            public FrameworkElement Grip { get; } = grip;
            public int From { get; } = from;
            public double StartY { get; } = startY;
            public bool Live { get; set; }
            public Rect[] Slots { get; set; } = Array.Empty<Rect>();
            public int Final { get; set; } = from;
            public double[] Shift { get; set; } = Array.Empty<double>();
        }

        /// <summary>Follows the pointer. The drag starts only past the system's drag distance (a click is not a drag). The
        /// dragged mod rides under the pointer, greyed; the others slide out of the way, so the gap is where it lands: past
        /// the middle of a mod (upper half: above it, lower half: below it).</summary>
        private void DragTo(double y)
        {
            var d = _drag!;
            if (!d.Live)
            {
                if (Math.Abs(y - d.StartY) < SystemParameters.MinimumVerticalDragDistance) return;
                d.Live = true;
                d.Slots = _rows.Select(r => LayoutInformation.GetLayoutSlot(r)).ToArray();
                d.Shift = new double[_rows.Count];
                foreach (var r in _rows) r.RenderTransform = new TranslateTransform();
                Panel.SetZIndex(_rows[d.From], 1);
                _shades[d.From].Visibility = Visibility.Visible;
                _dragScroll.Start();
            }
            var own = d.Slots[d.From];
            var offset = Math.Clamp(y - d.StartY, d.Slots[0].Top - own.Top, d.Slots[^1].Bottom - own.Bottom);
            ((TranslateTransform)_rows[d.From].RenderTransform).Y = offset;
            d.Final = Enumerable.Range(0, _rows.Count).Count(j => j != d.From && d.Slots[j].Top + d.Slots[j].Height / 2 < y);
            for (var j = 0; j < _rows.Count; j++)
            {
                if (j == d.From) continue;
                var shift = j > d.From && j <= d.Final ? -own.Height : j < d.From && j >= d.Final ? own.Height : 0;
                if (shift == d.Shift[j]) continue;
                d.Shift[j] = shift;
                _rows[j].RenderTransform.BeginAnimation(TranslateTransform.YProperty,
                    new DoubleAnimation(shift, TimeSpan.FromMilliseconds(140)) { EasingFunction = new QuadraticEase() });
            }
        }

        /// <summary>Scrolls the page while the pointer is near its top or bottom edge, faster the closer it is.</summary>
        private void DragScroll()
        {
            if (_drag is not { Live: true }) return;
            const double edge = 48;
            var top = Mouse.GetPosition(Scroller).Y;
            var step = top < edge ? -(edge - top) / edge * 18
                : top > Scroller.ActualHeight - edge ? (top - Scroller.ActualHeight + edge) / edge * 18 : 0;
            if (step == 0) return;
            Scroller.ScrollToVerticalOffset(Scroller.VerticalOffset + step);
            Scroller.UpdateLayout();
            DragTo(Mouse.GetPosition(_modList).Y);
        }

        /// <summary>Drops (<paramref name="commit"/>) or cancels (Escape, lost capture): a cancel puts every mod back.</summary>
        private void EndDrag(bool commit)
        {
            var d = _drag;
            if (d == null) return;
            _drag = null; // first: releasing the capture comes back through LostMouseCapture
            _dragScroll.Stop();
            d.Grip.ReleaseMouseCapture();
            if (!d.Live) return;
            if (commit && d.Final != d.From)
            {
                MoveTo(d.From, d.Final < d.From ? d.Final : d.Final + 1); // draws the list again
                return;
            }
            foreach (var r in _rows)
            {
                r.RenderTransform = Transform.Identity;
                Panel.SetZIndex(r, 0);
            }
            foreach (var shade in _shades) shade.Visibility = Visibility.Collapsed;
        }

        /// <summary>Moves the listed mod at <paramref name="from"/> to before the one at <paramref name="slot"/>. Only the listed
        /// mods change places: a randomized world between them stays where it is.</summary>
        private void MoveTo(int from, int slot)
        {
            var places = Enumerable.Range(0, _mods.Count).Where(i => Listed(_mods[i])).ToList();
            slot = Math.Clamp(slot, 0, places.Count);
            if (from < 0 || from >= places.Count || slot == from || slot == from + 1) return;
            var order = places.Select(i => _mods[i]).ToList();
            var mod = order[from];
            order.RemoveAt(from);
            order.Insert(slot > from ? slot - 1 : slot, mod);
            for (var i = 0; i < places.Count; i++) _mods[places[i]] = order[i];
            SaveMods();
            DrawMods();
        }

        private static System.Windows.Controls.MenuItem MoveItem(string header, Action click)
        {
            var item = new System.Windows.Controls.MenuItem { Header = header };
            item.Click += (_, _) => click();
            return item;
        }

        /// <summary>The ticked mods in load order (the list's last first): what the merge takes, its later mods winning.</summary>
        private List<string> Picked() => Enumerable.Reverse(_mods).Where(m => Listed(m) && _picked.Contains(m.Name)).Select(m => m.Name).ToList();

        /// <summary>The select-all box, the Merge button and the line under the name: 2+ mods, and a name that can be a new folder.</summary>
        private void SyncMerge()
        {
            var listed = _mods.Count(Listed);
            var ticked = Picked().Count;
            _allBox.IsChecked = ticked == 0 ? false : ticked == listed ? true : null;
            _allBox.IsEnabled = listed > 0 && !_busy;
            _modList.IsEnabled = !_busy;
            if (_nameBox == null || _merge == null || _mergeStatus == null) return;
            var valid = Merger.ValidName(_nameBox.Text, GameEnvironment.ModsDir(S), out var error);
            _merge.IsEnabled = !_busy && ticked >= 2 && valid;
            _nameBox.IsEnabled = !_busy;
            if (_busy) return;
            SetHint(_mergeStatus, error.Length > 0 ? error : ticked < 2 ? L.T("Tick at least two mods to merge.") : valid ? "" : L.T("Type a name for the new mod."));
        }

        private async Task MergeNow()
        {
            if (_nameBox == null || _mergeStatus == null) return;
            var name = _nameBox.Text.Trim();
            var mods = Picked();
            if (_busy || mods.Count < 2 || !Merger.ValidName(name, GameEnvironment.ModsDir(S), out _)) return;
            _busy = true;
            SyncMerge();
            SetHint(_mergeStatus, L.T("Merging…"));
            _lines.Inlines.Clear();
            _shown = 0;
            int conflicts = 0, notMerged = 0;
            string? error;
            try
            {
                error = await Merger.Merge(S, name, mods, line =>
                {
                    if (line.StartsWith("CONFLICT ", StringComparison.Ordinal)) conflicts++;
                    else if (line.StartsWith("NOT MERGED ", StringComparison.Ordinal)) notMerged++;
                    AddLine(line);
                });
            }
            catch (Exception e)
            {
                error = e.Message; // never takes the launcher down
            }
            _busy = false;
            var done = L.F($"Merged into {name}. It is in the Mods folder: turn it on in the Mods tab.") + " " +
                L.F($"Conflicts: {conflicts}. Not merged: {notMerged}.");
            if (error == null)
            {
                AddLine("");
                AddLine(done);
                _nameBox.Text = "";
            }
            else
            {
                AddLine(error.StartsWith("ERROR", StringComparison.Ordinal) ? error : "ERROR " + error);
            }
            SyncMerge();
            SetHint(_mergeStatus, error == null ? done : L.T("The merge failed."));
            RefreshMods(); // the new mod joins the list, turned off
        }

        /// <summary>One log line, tinted by its prefix. Past ShownLines the box says so once and shows only warnings; the file has the rest.</summary>
        private void AddLine(string text)
        {
            if (_shown == ShownLines) _lines.Inlines.Add(new Run("\n…") { FontStyle = FontStyles.Italic });
            if (_shown++ >= ShownLines && !text.StartsWith("WARNING ", StringComparison.Ordinal)) return;
            var run = new Run((_lines.Inlines.Count > 0 ? "\n" : "") + text);
            if (text.StartsWith("CONFLICT ", StringComparison.Ordinal)) run.SetResourceReference(TextElement.ForegroundProperty, "WarningTextBrush");
            else if (text.StartsWith("NOT MERGED ", StringComparison.Ordinal))
            {
                run.SetResourceReference(TextElement.ForegroundProperty, "WarningTextBrush");
                run.FontStyle = FontStyles.Italic;
            }
            else if (text.StartsWith("ERROR", StringComparison.Ordinal) || text.StartsWith("WARNING ", StringComparison.Ordinal)) run.SetResourceReference(TextElement.ForegroundProperty, "DangerTextBrush");
            _lines.Inlines.Add(run);
            _log?.ScrollToEnd();
        }

        /// <summary>The log of an earlier merge, so the box is not empty after a restart.</summary>
        private void ShowPrevious()
        {
            try
            {
                if (!File.Exists(Merger.LogFile)) return;
                foreach (var line in File.ReadLines(Merger.LogFile).Take(ShownLines + 1)) AddLine(line.TrimEnd('\r'));
                _log?.ScrollToHome();
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }

        private void OpenLog()
        {
            try
            {
                if (!File.Exists(Merger.LogFile)) return;
                System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(Merger.LogFile) { UseShellExecute = true });
            }
            catch (Exception e) when (e is System.ComponentModel.Win32Exception or IOException or InvalidOperationException)
            {
                Ws.Log(L.T("Could not open the merge log: ") + e.Message, LogLevel.Warn);
            }
        }

        private void SaveMods()
        {
            try
            {
                Mods.Save(Enumerable.Reverse(_mods));
            }
            catch (Exception e)
            {
                Ws.Log(L.T("Could not save mods.json: ") + e.Message, LogLevel.Bad);
            }
        }

        /// <summary>Reads the patch files on a worker thread (every XML in the folder is parsed); the
        /// list is made again only when it changed.</summary>
        private async void RefreshPatches()
        {
            var read = ++_patchReads;
            var dir = GameEnvironment.PatchesDir(S);
            List<(Patches.Patch, bool)> patches;
            try
            {
                patches = await Task.Run(() =>
                {
                    var profile = Patches.LoadProfile();
                    return Patches.Discover(dir).Select(p => (p, Patches.IsOn(p, profile))).ToList();
                });
            }
            catch (Exception e)
            {
                Ws.Log(L.T("Could not read the patches folder: ") + e.Message, LogLevel.Warn);
                return;
            }
            if (read != _patchReads) return;
            _patches = patches;
            SetHint(_patchesHint, _patches.Count > 0 ? dir : L.F($"{dir} — no patches"));
            var shown = string.Join("\u0001", _patches.Select(p => $"{p.Patch.Key}|{p.Patch.Name}|{p.Patch.File}|{p.Patch.Author}|{p.Patch.Note}={p.On}"));
            if (shown == _patchesShown) return;
            _patchesShown = shown;

            _patchList.Children.Clear();
            for (var i = 0; i < _patches.Count; i++)
            {
                var index = i;
                var (patch, on) = _patches[i];
                var toggle = new ToggleSwitch { IsChecked = on, VerticalAlignment = VerticalAlignment.Center };
                toggle.Click += (_, _) =>
                {
                    _patches[index] = (patch, toggle.IsChecked == true);
                    try
                    {
                        Patches.Save(_patches);
                    }
                    catch (Exception e)
                    {
                        Ws.Log(L.T("Could not save patches.json: ") + e.Message, LogLevel.Bad);
                    }
                };
                var source = patch.File + (patch.Author.Length > 0 ? L.F($" · by {patch.Author}") : "");
                var hint = patch.Note.Length > 0 ? patch.Note + "\n\n" + source : source;
                var card = Card(SymbolRegular.DocumentText24, patch.Name, hint, toggle, out _);
                card.Margin = new Thickness(24, 0, 0, 4);
                if (!patch.Cosmetic) card.TitleLine.Children.Add(CoopBadge());
                if (patch.Note.Length > 0)
                    card.ToolTip = patch.Note;
                _patchList.Children.Add(card);
            }
        }
    }
}
