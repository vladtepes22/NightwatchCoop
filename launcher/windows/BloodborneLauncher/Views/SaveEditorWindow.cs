using System.IO;
using System.Globalization;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Threading;
using BloodborneLauncher.Core;
using Wpf.Ui.Controls;
using Button = Wpf.Ui.Controls.Button;
using CheckBox = System.Windows.Controls.CheckBox;
using TextBlock = System.Windows.Controls.TextBlock;
using TextBox = Wpf.Ui.Controls.TextBox;

namespace BloodborneLauncher.Views;

// The gallery supplies JSON fixtures through this boundary; it never starts Python or opens saves.
public interface ISaveEditorSource
{
    Task<string> Run(string command, string kind, int? slot = null, object? edit = null, string? backup = null);
    bool GameRunning { get; }
    /// <summary>The randomized worlds whose saves can be opened (the Randomized worlds save type), host and guest copies alike.</summary>
    Task<IReadOnlyList<WorldSaves.Entry>> Worlds() => Task.FromResult<IReadOnlyList<WorldSaves.Entry>>(Array.Empty<WorldSaves.Entry>());
    /// <summary>The folder of the world the game plays now (one of <see cref="Worlds"/>), or null.</summary>
    string? PlayingWorld => null;
    /// <summary>Which saves the next requests read: a world's folder from <see cref="Worlds"/>, or null for the profile's own.</summary>
    Task UseWorld(string? folder) => Task.CompletedTask;
    /// <summary>The "Enable Nocturne" switch: its state, or null when it is not offered (Nocturne is the game's mode already).</summary>
    bool? NocturneOn => null;
    /// <summary>Switches the editor to the newest Nocturne (downloaded after asking when missing or older) or back to the player's
    /// mods; the player's mod settings are never changed. Throws InvalidOperationException with a message to show.</summary>
    Task SetNocturne(bool on) => Task.CompletedTask;
}

public sealed partial class SaveEditorWindow : Window
{
    private sealed class LocalSource : ISaveEditorSource, IDisposable
    {
        private readonly LauncherSettings _settings;
        private readonly SaveEditor.Worker _worker;
        // Single player and Party are the profile's own saves; a randomized world's are in its folder under worlds\.
        private readonly string _profile;
        public LocalSource(LauncherSettings settings)
        {
            _settings = settings; _worker = new(settings);
            _profile = PlayerProfiles.Folder(settings, PlayerProfiles.Current(settings));
            _ = _worker.UseUserDir(_profile);  // no Python side runs yet: done at once
            if (NocturneOn == true)  // the switch stays as the player left it; an installed Nocturne is read, nothing is downloaded
                _ = _worker.UseModsConfig(SaveEditor.WriteNocturneOnlyConfig(GameEnvironment.ModsDir(settings), NocturneConfig));
        }
        public Task<string> Run(string command, string kind, int? slot = null, object? edit = null, string? backup = null)
            => _worker.Run(command, kind, slot, edit, backup);
        public void Dispose() => _worker.Dispose();
        public async Task<IReadOnlyList<WorldSaves.Entry>> Worlds()
        {
            var running = GameRunning;
            var profile = _profile;
            return await Task.Run(() =>
            {
                // An earlier launcher's world folder is copied first (never while a game runs); one that can't be stays listed.
                if (!running) WorldSaves.MigrateAll(new[] { profile });
                return (IReadOnlyList<WorldSaves.Entry>)WorldSaves.List(profile);
            });
        }
        public string? PlayingWorld => Randomizer.Active(_settings) is { } world
            ? WorldSaves.Find(_profile, world.Code, world.Hash)?.Folder ??
              (Directory.Exists(WorldSaves.LegacyFolder(_profile, world)) ? WorldSaves.LegacyFolder(_profile, world) : null)
            : null;
        public Task UseWorld(string? folder) => _worker.UseUserDir(folder ?? _profile);
        private const string NocturneKey = "save_editor_nocturne";
        private static string NocturneConfig => Path.Combine(Paths.DataDir, "save-editor-mods.json");
        public bool? NocturneOn => CuratedMods.Mode(_settings) == "nocturne" ? null : _settings.Bool(NocturneKey);
        public async Task SetNocturne(bool on)
        {
            var modsDir = GameEnvironment.ModsDir(_settings);
            if (on)
            {
                ModManifest? manifest = null; string? unreachable = null;
                try { manifest = await CuratedMods.FetchManifestAsync(); } catch (Exception e) { unreachable = e.Message; }
                var installed = await Task.Run(() => CuratedMods.Installed(modsDir, manifest));
                var newest = manifest?.Newest;
                var want = newest != null && (installed.Kind == InstalledKind.None ||
                    (installed.Kind == InstalledKind.Known && installed.Version != newest.Version)) ? newest : null;
                if (want == null && installed.Kind == InstalledKind.None)
                    throw new InvalidOperationException(unreachable != null
                        ? L.F($"Nocturne is not installed and its download could not be reached: {unreachable}")
                        : L.T("Nocturne is not installed and no download is set up."));
                if (want != null)
                {
                    var mb = (int)Math.Ceiling(want.Size / 1e6);
                    var ok = Prompt.Confirm(L.T("Nocturne"), installed.Kind == InstalledKind.None
                        ? L.F($"Nocturne {want.Version} is downloaded once ({mb} MB) and kept in your mods folder. Continue?")
                        : L.F($"Nocturne {want.Version} is available ({mb} MB). It replaces your installed version. Continue?"), L.T("Download"));
                    if (!ok && installed.Kind == InstalledKind.None) throw new InvalidOperationException(L.T("Nocturne was not downloaded."));
                    if (ok)
                        try { await CuratedMods.InstallAsync(want, modsDir, null, CancellationToken.None); }
                        catch (Exception e) { throw new InvalidOperationException(L.F($"Nocturne could not be set up: {e.Message}")); }
                }
                await _worker.UseModsConfig(await Task.Run(() => SaveEditor.WriteNocturneOnlyConfig(modsDir, NocturneConfig)));
            }
            else await _worker.UseModsConfig(null);
            _settings.Set(NocturneKey, on); _settings.Save();
        }
        public bool GameRunning
        {
            get
            {
                var games = ProcessTree.GamesIn(Paths.EngineDir);
                var running = games.Length > 0;
                foreach (var game in games) game.Dispose();
                return Workspace.Current.Game.Running || running;
            }
        }
    }
    public const int CharacterTab = 0, InventoryTab = 1, ProgressTab = 2, BackupsTab = 3;
    private static readonly string[] Stats = { "vigor", "endurance", "strength", "skill", "bloodtinge", "arcane" };
    private static string[] StatLabels => new[] { L.T("Vigor"), L.T("Endurance"), L.T("Strength"), L.T("Skill"), L.T("Bloodtinge"), L.T("Arcane") };

    private readonly ISaveEditorSource _source;
    private readonly Grid _body = new() { Margin = new Thickness(24) };
    private readonly ListBox _slots = new();
    private readonly TextBlock _slotEmpty = LauncherPage.Text(L.T("No save found yet"), "Muted");
    private readonly TextBlock _name = LauncherPage.Text("", "PageTitle");
    private readonly TextBlock _level = LauncherPage.Text("", "Muted");
    private readonly TextBlock _status = LauncherPage.Text("", "Muted");
    private readonly ProgressRing _loadRing = new() { IsIndeterminate = true, Width = 16, Height = 16, Margin = new Thickness(0, 0, 8, 0), Visibility = Visibility.Collapsed };
    private readonly Border _warning;
    private readonly Button _apply, _revert;
    private readonly ContentControl _page = new();
    private readonly Dictionary<string, EditorField> _fields = new();
    private readonly StackPanel _backupRows = new();
    private readonly TextBox _search = new();
    private readonly DispatcherTimer _searchPause = new() { Interval = TimeSpan.FromMilliseconds(180) };
    private readonly CheckBox _changedOnly = new();
    private readonly ListBox _itemList = new(), _flagList = new();
    private readonly TextBlock _itemEmpty = LauncherPage.Text(L.T("No items found"), "Muted"), _itemCount = LauncherPage.Text("", "StatLabel");
    private readonly TextBlock _flagEmpty = LauncherPage.Text(L.T("Nothing to show here"), "Muted"), _flagNote = LauncherPage.Text("", "Muted");
    // The world's time of day (flags 9800..9802): Day, Evening, Night, Blood Moon; off when the save has no room for them.
    private readonly ComboBox _moon = new() { MinWidth = 160 };
    private readonly string[] MoonPhases = { L.T("Day"), L.T("Evening"), L.T("Night"), L.T("Blood Moon") };
    private readonly List<Button> _restoreButtons = new();
    private readonly DispatcherTimer _timer = new() { Interval = TimeSpan.FromSeconds(2) };
    private readonly UIElement[] _pages;
    private readonly string[] _tabLabels = { L.T("Character"), L.T("Inventory"), L.T("Progress"), L.T("Backups") };
    private ToggleSwitch? _nocturne;
    private Segments _kind = null!, _tabs = null!, _itemKinds = null!, _flagKinds = null!, _worldKind = null!;
    // The Randomized worlds save type: which world (by its local name), then single player or party saves in it.
    private readonly ComboBox _worldBox = new() { Margin = new Thickness(0, 6, 0, 8), HorizontalContentAlignment = HorizontalAlignment.Stretch };
    private readonly StackPanel _worldPick = new() { Visibility = Visibility.Collapsed };
    private readonly TextBlock _worldNote = LauncherPage.Text("", "Muted");
    private IReadOnlyList<WorldSaves.Entry> _worldList = Array.Empty<WorldSaves.Entry>();
    private WorldSaves.Entry? _world;
    private int _worldKindIndex = PartyKind;
    private List<ItemRow> _items = new();
    private List<FlagRow> _flags = new();
    // Items picked in the Add item dialog; written by Apply, dropped by Revert or a reload.
    private readonly List<SaveEditorAddDialog.Pick> _added = new();
    // Gems and runes to copy (a handle may repeat); written by Apply like _added.
    private readonly List<ItemRow> _gemCopies = new();
    private Button _addItem = null!;
    private readonly ComboBox _gender = new() { MinWidth = 150 }, _voice = new() { MinWidth = 150 }, _origin = new() { MinWidth = 190 };
    private readonly TextBlock _faceNote = LauncherPage.Text("", "Muted");
    private Button _faceExport = null!, _faceImport = null!, _fixGestures = null!;
    // An appearance file picked with Import (base64 of its 235 bytes) and its file name; written by Apply.
    private string? _newFace, _newFaceName;
    // Gestures held as items become learned gestures and leave the lists; written by Apply.
    private bool _repairGestures;
    private Segments _location = null!;
    private bool StorageShown => _location != null && _location.Selected == 1;
    private SaveEditor.GemEffect[]? _effectChoices;
    private SaveEditor.Snapshot? _snapshot;
    private SaveEditor.Slot? _selected;
    private bool _busy, _loading, _dirty;
    // Most players use the launcher for co-op, so the party saves open first (a world's party saves while one is played).
    public const int SoloKind = 0, PartyKind = 1, WorldsKind = 2;
    private int _kindIndex = PartyKind;
    private string Kind => (_kindIndex == WorldsKind ? _worldKindIndex : _kindIndex) == PartyKind ? "party" : "solo";

    public SaveEditorWindow(LauncherSettings settings) : this(new LocalSource(settings)) { }
    public SaveEditorWindow(ISaveEditorSource source)
    {
        _source = source;
        if (Application.Current.MainWindow is { } owner && owner != this) Owner = owner;
        Title = L.T("Save editor"); Width = 1060; Height = 780; MinWidth = 700; MinHeight = 560;
        WindowStartupLocation = WindowStartupLocation.CenterOwner;
        SetResourceReference(BackgroundProperty, "DialogBackgroundBrush");
        SetResourceReference(ForegroundProperty, "TextFillColorPrimaryBrush");
        SetResourceReference(FontFamilyProperty, "UiFont");
        UseLayoutRounding = true; Content = _body;
        SourceInitialized += (_, _) => WindowTheme.Apply(this);
        foreach (var height in new[] { GridLength.Auto, GridLength.Auto, new GridLength(1, GridUnitType.Star), GridLength.Auto })
            _body.RowDefinitions.Add(new() { Height = height });
        var heading = new StackPanel { Margin = new Thickness(0, 0, 0, 18) };
        heading.Children.Add(LauncherPage.Text(L.T("Save editor"), "PageTitle"));
        heading.Children.Add(LauncherPage.Text(L.T("Saves are backed up before every change."), "Muted"));
        _body.Children.Add(heading);
        _warning = Surface(LauncherPage.Text(L.T("The game is running. It keeps the loaded character in memory and saves over edits to it: quit to the title screen before Apply, then load the character again."), "Muted"), 12);
        _warning.SetResourceReference(Border.BorderBrushProperty, "WarningTextBrush");
        _warning.Margin = new Thickness(0, 0, 0, 14); _warning.Visibility = Visibility.Collapsed;
        Place(_body, _warning, 1);
        var columns = new Grid();
        foreach (var width in new[] { new GridLength(210), new GridLength(20), new GridLength(1, GridUnitType.Star) })
            columns.ColumnDefinitions.Add(new() { Width = width });
        Place(_body, columns, 2);
        _body.SizeChanged += (_, _) => columns.ColumnDefinitions[0].Width = new GridLength(_body.ActualWidth < 802 ? 184 : 210);

        var sidebar = new DockPanel();
        var pick = new StackPanel { Margin = new Thickness(0, 0, 0, 14) };
        pick.Children.Add(LauncherPage.Text(L.T("Save type"), "StatLabel"));
        _kind = new Segments(new[] { L.T("Single player"), L.T("Party"), L.T("Randomized worlds") }, async index =>
        {
            if (_loading || _busy || index == _kindIndex) { _kind.Select(_kindIndex); return; }
            if (!CanDiscard()) { _kind.Select(_kindIndex); return; }
            await Guard(() => SelectKind(index));
        }, 0, 8);
        var kindGrid = (Grid)_kind.Panel;
        kindGrid.ColumnDefinitions.Clear();
        for (var i = 0; i < _kind.Buttons.Count; i++)
        {
            kindGrid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            var button = _kind.Buttons[i];
            Grid.SetColumn(button, 0); Grid.SetRow(button, i);
            button.CornerRadius = i == 0 ? new CornerRadius(6, 6, 0, 0)
                : i == _kind.Buttons.Count - 1 ? new CornerRadius(0, 0, 6, 6) : new CornerRadius(0);
            button.HorizontalContentAlignment = HorizontalAlignment.Left;
            button.FontSize = 12.5;
        }
        _kind.Select(_kindIndex); _kind.Panel.Margin = new Thickness(0, 6, 0, 14);
        pick.Children.Add(_kind.Panel);
        _worldPick.Children.Add(LauncherPage.Text(L.T("World"), "StatLabel"));
        _worldPick.Children.Add(_worldBox);
        _worldKind = new Segments(new[] { L.T("Single player"), L.T("Party") }, async index =>
        {
            if (_loading || _busy || index == _worldKindIndex) { _worldKind.Select(_worldKindIndex); return; }
            if (!CanDiscard()) { _worldKind.Select(_worldKindIndex); return; }
            _worldKindIndex = index; await Guard(() => Refresh());
        }, 4, 6);
        _worldKind.Select(_worldKindIndex); _worldKind.Panel.Margin = new Thickness(0, 0, 0, 12);
        _worldPick.Children.Add(_worldKind.Panel);
        _worldNote.TextWrapping = TextWrapping.Wrap; _worldNote.Margin = new Thickness(0, 0, 0, 14);
        _worldPick.Children.Add(_worldNote);
        _worldBox.SelectionChanged += async (_, _) =>
        {
            if (_loading || _busy || (_worldBox.SelectedItem as ComboBoxItem)?.Tag is not WorldSaves.Entry chosen || chosen == _world) return;
            if (!CanDiscard()) { SelectWorldItem(_world); return; }
            await Guard(() => OpenWorld(chosen));
        };
        pick.Children.Add(_worldPick);
        if (_source.NocturneOn is { } nocturneOn)
        {
            _nocturne = new ToggleSwitch { IsChecked = nocturneOn, Content = L.T("Enable Nocturne"), Margin = new Thickness(0, 0, 0, 12),
                ToolTip = L.T("Use the newest Nocturne in the editor: its items and its Scorched Beast boss. Your mod settings stay as they are.") };
            _nocturne.Click += async (_, _) =>
            {
                var want = _nocturne.IsChecked == true;
                if (_loading || _busy || !CanDiscard()) { _nocturne.IsChecked = !want; return; }
                var ok = false;
                await Guard(async () => { await _source.SetNocturne(want); ok = true; await Refresh(_selected?.SlotNumber); });
                if (!ok) _nocturne.IsChecked = !want;
            };
            pick.Children.Add(_nocturne);
        }
        pick.Children.Add(LauncherPage.Text(L.T("Character slots"), "GroupHeader"));
        DockPanel.SetDock(pick, Dock.Top); sidebar.Children.Add(pick);
        var refresh = LauncherPage.SmallButton(L.T("Refresh"), SymbolRegular.ArrowClockwise24,
            async (_, _) => { if (CanDiscard()) await Guard(() => Refresh(_selected?.SlotNumber)); });
        refresh.Margin = new Thickness(0, 12, 0, 0); DockPanel.SetDock(refresh, Dock.Bottom); sidebar.Children.Add(refresh);
        var slotHost = new Grid(); StyleList(_slots); slotHost.Children.Add(_slots);
        _slotEmpty.Margin = new Thickness(8, 14, 8, 0); slotHost.Children.Add(_slotEmpty);
        sidebar.Children.Add(slotHost); columns.Children.Add(sidebar);

        var detail = new Grid();
        foreach (var height in new[] { GridLength.Auto, GridLength.Auto, new GridLength(1, GridUnitType.Star) })
            detail.RowDefinitions.Add(new() { Height = height });
        Place(columns, detail, 0, 2);
        var identity = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 0, 16) };
        _name.FontSize = 26; _name.TextTrimming = TextTrimming.CharacterEllipsis;
        identity.Children.Add(_name); identity.Children.Add(_level); Place(detail, identity, 0);
        _tabs = new Segments(_tabLabels, SelectTab, 6, 8); _tabs.Panel.Margin = new Thickness(0, 0, 0, 14);
        Place(detail, _tabs.Panel, 1); Place(detail, _page, 2);
        _pages = new[] { CharacterPage(), InventoryPage(), ProgressPage(), BackupsPage() }; SelectTab(CharacterTab);

        var footer = new Grid { Margin = new Thickness(0, 18, 0, 0) };
        foreach (var width in new[] { new GridLength(1, GridUnitType.Star), GridLength.Auto, GridLength.Auto, GridLength.Auto })
            footer.ColumnDefinitions.Add(new() { Width = width });
        _status.VerticalAlignment = VerticalAlignment.Center; _status.Margin = new Thickness(0, 0, 14, 0);
        _status.TextTrimming = TextTrimming.CharacterEllipsis;
        footer.Children.Add(new DockPanel { Children = { _loadRing, _status } });
        _revert = new Button { Content = L.T("Revert"), Margin = new Thickness(0, 0, 8, 0), MinWidth = 80, IsEnabled = false };
        _revert.Click += async (_, _) => await Guard(OpenSlot); Place(footer, _revert, 0, 1);
        var close = new Button { Content = L.T("Close"), Margin = new Thickness(0, 0, 8, 0), MinWidth = 80 };
        close.Click += (_, _) => Close(); Place(footer, close, 0, 2);
        _apply = new Button { Content = L.T("Apply"), Appearance = ControlAppearance.Primary, MinWidth = 110, IsEnabled = false };
        _apply.Click += async (_, _) => await Guard(Apply); Place(footer, _apply, 0, 3); Place(_body, footer, 3);

        _slots.SelectionChanged += async (_, _) =>
        {
            if (_loading || _busy) return;
            if (!CanDiscard())
            {
                _loading = true;
                _slots.SelectedItem = _slots.Items.Cast<ListBoxItem>().FirstOrDefault(i => Equals(i.Tag, _selected));
                _loading = false; return;
            }
            await Guard(OpenSlot);
        };
        PreviewKeyDown += (_, e) => { if (e.Key == Key.Escape) { e.Handled = true; Close(); } };
        Closing += (_, e) => { if (_busy || !CanDiscard()) e.Cancel = true; };
        _timer.Tick += (_, _) => UpdateRunning();
        Loaded += async (_, _) => { await LoadAsync(); _timer.Start(); };
        Closed += (_, _) => { _timer.Stop(); (_source as IDisposable)?.Dispose(); };
        UiScale.Attach(this, resize: true);
    }

    public Task LoadAsync() => Guard(async () =>
    {
        // While a randomized world is played, its saves open first.
        if (_source.PlayingWorld is { } playing) await SelectKind(WorldsKind, playing);
        else await Refresh();
    });

    /// <summary>The save type: Single player and Party read the profile's own saves, Randomized worlds a world's (first the one
    /// <paramref name="world"/> names, else the one open before, else the first).</summary>
    public async Task SelectKind(int index, string? world = null)
    {
        _kindIndex = index; _kind.Select(index);
        _worldPick.Visibility = index == WorldsKind ? Visibility.Visible : Visibility.Collapsed;
        if (index != WorldsKind)
        {
            _world = null;
            await _source.UseWorld(null);
            await Refresh();
            return;
        }
        _worldList = await _source.Worlds();
        _loading = true;
        try
        {
            _worldBox.Items.Clear();
            foreach (var entry in _worldList)
            {
                var item = new ComboBoxItem { Content = WorldLabel(entry), Tag = entry, ToolTip = WorldLabel(entry) };
                item.SetResourceReference(Control.ForegroundProperty, entry.Joined ? "TextFillColorTertiaryBrush" : "TextFillColorPrimaryBrush");
                _worldBox.Items.Add(item);
            }
        }
        finally { _loading = false; }
        var pickFolder = world ?? _world?.Folder;
        var next = _worldList.FirstOrDefault(e => string.Equals(e.Folder, pickFolder, StringComparison.OrdinalIgnoreCase)) ?? _worldList.FirstOrDefault();
        _worldNote.Text = _worldList.Count == 0 ? L.T("No randomized worlds yet. Play one to make its saves.") : "";
        _worldNote.Visibility = _worldNote.Text.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        _worldBox.IsEnabled = _worldList.Count > 0;
        await OpenWorld(next);
    }

    /// <summary>A world in the list: its local name, and "(joined)" for a copy made to join a host.</summary>
    public static string WorldLabel(WorldSaves.Entry entry) => entry.Joined ? L.F($"{entry.Name} (joined)") : entry.Name;

    private void SelectWorldItem(WorldSaves.Entry? entry)
    {
        _loading = true;
        try { _worldBox.SelectedItem = _worldBox.Items.Cast<ComboBoxItem>().FirstOrDefault(i => Equals(i.Tag, entry)); }
        finally { _loading = false; }
    }

    private async Task OpenWorld(WorldSaves.Entry? entry)
    {
        _world = entry; SelectWorldItem(entry);
        if (entry != null) await _source.UseWorld(entry.Folder);
        await Refresh();
    }
    public void SelectTab(int index)
    {
        if (index < 0 || index >= _pages.Length) return;
        _page.Content = _pages[index]; _tabs.Select(index);
    }
    private async Task<T> Run<T>(string command, int? slot = null, object? edit = null, string? backup = null)
        => SaveEditor.Parse<T>(await _source.Run(command, Kind, slot, edit, backup));
    private async Task Guard(Func<Task> action)
    {
        if (_busy) return;
        // Clicks wait, the page stays as it is until the new data arrives: greying it out on every slot change reads as lag.
        _busy = true; _body.IsHitTestVisible = false; _loadRing.Visibility = Visibility.Visible;
        try { await action(); }
        catch (Exception e) { Prompt.Tell(L.T("Save editor"), e is InvalidOperationException ? e.Message : L.T("Could not open the save editor data.")); }
        finally { _busy = false; _body.IsHitTestVisible = true; _loadRing.Visibility = Visibility.Collapsed; UpdateState(); }
    }
    private bool CanDiscard() => !_dirty || Prompt.Confirm(L.T("Save editor"), L.T("Discard unsaved changes?"), L.T("Discard"));
    // keepSlot: the slot to select again after a write or a refresh (the first one when it is gone or not given).
    private async Task Refresh(int? keepSlot = null)
    {
        _loading = true;
        try
        {
            _snapshot = null; _selected = null; _dirty = false;
            // Randomized worlds without a world to open: nothing to read.
            var none = _kindIndex == WorldsKind && _world == null;
            var rows = none ? Array.Empty<SaveEditor.Slot>() : await Run<SaveEditor.Slot[]>("slots"); _slots.Items.Clear();
            foreach (var slot in rows) _slots.Items.Add(SlotCard(slot));
            _slotEmpty.Visibility = rows.Length == 0 ? Visibility.Visible : Visibility.Collapsed;
            BuildBackups(none ? Array.Empty<SaveEditor.Backup>() : await Run<SaveEditor.Backup[]>("backups"));
            var kept = Array.FindIndex(rows, r => r.SlotNumber == keepSlot);
            _slots.SelectedIndex = rows.Length == 0 ? -1 : Math.Max(kept, 0);
        }
        finally { _loading = false; }
        await OpenSlot(); UpdateRunning();
    }
    private async Task OpenSlot()
    {
        _snapshot = null; _dirty = false; _added.Clear(); _gemCopies.Clear();
        _newFace = _newFaceName = null; _repairGestures = false;
        _selected = (_slots.SelectedItem as ListBoxItem)?.Tag as SaveEditor.Slot;
        if (_selected == null) { ClearEditors(); ShowHunter(); UpdateState(); return; }
        _loading = true;
        try
        {
            var data = await Run<SaveEditor.Snapshot>("show", _selected.SlotNumber); _snapshot = data;
            var c = data.Character; _fields["name"].Load(c.Name);
            foreach (var stat in Stats) _fields[stat].Load(c.Stats[stat].ToString(CultureInfo.InvariantCulture));
            _fields["echoes"].Load(c.Echoes.ToString(CultureInfo.InvariantCulture));
            _fields["insight"].Load(c.Insight.ToString(CultureInfo.InvariantCulture));
            _fields["ng_cycle"].Load(c.NgCycle.ToString(CultureInfo.InvariantCulture));
            _gender.SelectedIndex = InRange(c.Gender, _gender); _voice.SelectedIndex = InRange(c.Voice, _voice);
            _origin.SelectedIndex = InRange(c.Origin, _origin);
            _items = data.Items.Select(i => new ItemRow(i, UpdateState, row => _ = Guard(() => EditGem(row)), QueueGemCopy)).ToList();
            _flags = (data.Flags ?? []).Select(f => new FlagRow(f, UpdateState)).ToList();
            // Learned gestures are listed with the items (their own group); more are learned through Add item.
            _items.AddRange((data.Gestures ?? []).Where(g => g.On).Select(g => new ItemRow(new SaveEditor.Item
                { Kind = ItemRow.GestureKind, Number = g.Id, Name = g.Name, Icon = g.Icon, Count = 1 }, UpdateState)));
            _location.Select(0); _location.Panel.Visibility = data.Storage ? Visibility.Visible : Visibility.Collapsed;
            _moon.SelectedIndex = data.Moon ?? -1; _moon.IsEnabled = data.Moon != null;
            _itemList.ItemsSource = null;  // no refilter of the old list on the resets below
            _search.Text = ""; _changedOnly.IsChecked = false; _itemKinds.Select(0); _flagKinds.Select(0);
            BindItems(); ShowItemCount(); BindFlags();
        }
        finally { _loading = false; }
        ShowHunter(); UpdateState();
    }
    private static int InRange(int value, ComboBox box) => value >= 0 && value < box.Items.Count ? value : -1;
    private void ClearEditors()
    {
        _items = new(); _flags = new(); BindItems(); BindFlags(); RefreshItems();
        _gender.SelectedIndex = _voice.SelectedIndex = _origin.SelectedIndex = -1;
        _moon.SelectedIndex = -1; _moon.IsEnabled = false;
    }
    private void ShowHunter()
    {
        bool found = _snapshot != null;
        _name.Text = found ? _snapshot!.Character.Name : L.T("No save found yet");
        _level.Text = found ? L.T("Level") + " " + _snapshot!.Character.Level : L.T("Choose a save type to find your characters.");
        for (int i = 0; i < BackupsTab; i++) _tabs.Buttons[i].IsEnabled = found;
        if (!found) SelectTab(BackupsTab);
    }
    private void UpdateRunning()
    {
        _warning.Visibility = _source.GameRunning ? Visibility.Visible : Visibility.Collapsed;
    }

    // What differs from the opened save, per tab, as readable lines (also the apply confirmation).
    private (List<string> Lines, int[] PerTab) Changes()
    {
        var lines = new List<string>(); var perTab = new int[4];
        if (_snapshot == null) return (lines, perTab);
        foreach (var field in _fields.Values.Where(f => f.Changed))
        {
            lines.Add(field.Label + ": " + field.Original + " → " + field.Value); perTab[CharacterTab]++;
        }
        foreach (var (box, label, was) in new[] { (_gender, L.T("Gender"), _snapshot.Character.Gender),
                     (_voice, L.T("Voice"), _snapshot.Character.Voice), (_origin, L.T("Origin"), _snapshot.Character.Origin) })
            if (ChoiceChanged(box, was))
            {
                lines.Add(label + ": " + (InRange(was, box) < 0 ? was.ToString(CultureInfo.InvariantCulture) : box.Items[was]) + " → " + box.SelectedItem);
                perTab[CharacterTab]++;
            }
        if (_newFace != null) { lines.Add(L.T("Appearance") + ": " + _newFaceName); perTab[CharacterTab]++; }
        foreach (var row in _items.Where(r => !r.IsPending && r.Changed))
        {
            var before = lines.Count; lines.AddRange(row.Describe());
            perTab[InventoryTab] += Math.Max(1, lines.Count - before);
        }
        foreach (var pick in _added)
        {
            var detail = pick.Category == 2 ? " · " + ItemRow.ShapeName(pick.Shape) + ": " +
                string.Join(", ", (pick.Effects ?? []).Select(e => e.Text ?? e.Id.ToString(CultureInfo.InvariantCulture))) : "";
            lines.Add((pick.Category == SaveEditorAddDialog.Gestures ? L.T("Learn gesture") : pick.Storage ? L.T("Add to storage") : L.T("Add item")) + ": " + pick.Name + (pick.Category == 4 && pick.Count > 1 ? " × " + pick.Count : "") + detail); perTab[InventoryTab]++;
        }
        foreach (var copy in _gemCopies)
        {
            lines.Add(L.T("Copy") + ": " + copy.Title); perTab[InventoryTab]++;
        }
        foreach (var row in _flags.Where(f => f.Changed))
        {
            lines.Add(row.Label + ": " + (row.On ? L.T("set") : L.T("cleared"))); perTab[ProgressTab]++;
        }
        if (_repairGestures)
        {
            lines.Add(L.T("Gestures held as items become learned gestures") + ": " + string.Join(", ", _snapshot.Findings?.GestureItems ?? [])); perTab[InventoryTab]++;
        }
        if (MoonChanged)
        {
            lines.Add(L.T("Moon phase") + ": " + MoonPhases[_snapshot!.Moon!.Value] + " → " + MoonPhases[_moon.SelectedIndex]); perTab[ProgressTab]++;
        }
        return (lines, perTab);
    }
    private static bool ChoiceChanged(ComboBox box, int was) => box.SelectedIndex >= 0 && box.SelectedIndex != was;
    private bool MoonChanged => _snapshot?.Moon is { } moon && _moon.SelectedIndex >= 0 && _moon.SelectedIndex != moon;
    private void UpdateState()
    {
        if (_loading || _apply == null) return;
        var (lines, perTab) = Changes();
        _dirty = lines.Count > 0;
        bool valid = _fields.Values.All(f => f.Valid) && _items.All(r => r.CountValid);
        if (_addItem != null) _addItem.IsEnabled = !_busy && _snapshot != null;
        var face = _snapshot?.Character.Face != null;
        _gender.IsEnabled = _voice.IsEnabled = _origin.IsEnabled = _snapshot != null;
        _faceExport.IsEnabled = _faceImport.IsEnabled = !_busy && face;
        _faceNote.Text = _snapshot == null ? "" : !face ? L.T("This save keeps no appearance where the editor looks for it.")
            : _newFace != null ? string.Format(L.T("{0} replaces this character's appearance on Apply."), _newFaceName)
            : L.T("Export saves this character's face and body sliders to a file; Import puts a file's onto this character.");
        var heldGestures = _snapshot?.Findings?.GestureItems?.Length ?? 0;
        _fixGestures.Visibility = heldGestures > 0 ? Visibility.Visible : Visibility.Collapsed;
        _fixGestures.Content = _repairGestures ? L.T("Keep the gesture items") : string.Format(L.T("Fix gesture items ({0})"), heldGestures);
        _apply.IsEnabled = !_busy && _dirty && valid; _revert.IsEnabled = !_busy && (_dirty || !valid);
        _status.Text = _snapshot != null && !_fields["name"].Valid ? L.T("Use a name of 1 to 16 characters.") :
            !valid && _snapshot != null ? L.T("Enter whole numbers within the allowed range.") :
            _dirty ? L.T("Unsaved changes") + ": " + lines.Count : "";
        _status.SetResourceReference(TextBlock.ForegroundProperty, _dirty ? "AccentTextFillColorPrimaryBrush" : "TextFillColorSecondaryBrush");
        for (int i = 0; i < _tabLabels.Length; i++)
            _tabs.Buttons[i].Content = _tabLabels[i] + (perTab[i] > 0 ? "  ●" : "");
        foreach (var button in _restoreButtons) button.IsEnabled = !_busy;
        if (_snapshot != null && Stats.All(s => _fields[s].Valid))
        {
            var result = Stats.Sum(s => _fields[s].Number) - 50;
            var text = L.T("Level") + " " + _snapshot.Character.Level + (result != _snapshot.Character.Level ? " → " + result : "");
            _resultLevel.Text = _level.Text = text;
        }
    }
    private async Task Apply()
    {
        if (_snapshot == null || _selected == null || !_dirty) return;
        if (_fields.Values.Any(f => !f.Valid) || _items.Any(r => !r.CountValid))
            throw new InvalidOperationException(L.T("Enter whole numbers within the allowed range."));
        var (lines, _) = Changes();
        var summary = string.Join("\n", lines.Take(14).Select(l => "• " + l));
        if (lines.Count > 14) summary += "\n" + string.Format(L.T("…and {0} more"), lines.Count - 14);
        if (_items.Any(r => r.Removed && r.IsKey)) summary += "\n\n" + L.T("Removing a key item can block story progress.");
        var items = _items.Where(r => !r.IsPending && !r.IsGesture && r.Changed && (r.Removed || r.CountChanged || r.LevelChanged)).Select(r =>
        {
            var change = new Dictionary<string, object> { ["section"] = r.Item.Section, ["slot"] = r.Item.Slot };
            if (r.Removed) change["remove"] = true;
            else
            {
                if (r.CountChanged) change["count"] = r.CountNumber;
                if (r.LevelChanged) change["level"] = r.Level;
            }
            return change;
        }).ToArray();
        var gems = _items.Where(r => r.GemChanged)
            .Select(r => new { r.Item.Gem!.Handle, Effects = r.Effects.Select(e => e.Id).ToArray() }).ToArray();
        var pending = BuildPendingPayload(_added, _gemCopies);
        var edit = new { _snapshot.Revision, Name = _fields["name"].Value,
            Stats = Stats.ToDictionary(s => s, s => _fields[s].Number), Echoes = _fields["echoes"].Number,
            Insight = _fields["insight"].Number, NgCycle = _fields["ng_cycle"].Number, Items = items, Gems = gems,
            pending.Add, pending.CopyGems, pending.AddGems,
            Flags = _flags.Where(f => f.Changed).Select(f => new { f.Flag.Id, f.On }).ToArray(),
            Gestures = _items.Where(r => r.IsGesture && !r.IsPending && r.Removed).Select(r => new { Id = r.Item.Number, On = false })
                .Concat(_added.Where(a => a.Category == SaveEditorAddDialog.Gestures).Select(a => new { Id = a.Number, On = true })).ToArray(),
            Gender = ChoiceChanged(_gender, _snapshot.Character.Gender) ? _gender.SelectedIndex : (int?)null,
            Voice = ChoiceChanged(_voice, _snapshot.Character.Voice) ? _voice.SelectedIndex : (int?)null,
            Origin = ChoiceChanged(_origin, _snapshot.Character.Origin) ? _origin.SelectedIndex : (int?)null,
            Face = _newFace,
            Moon = MoonChanged ? _moon.SelectedIndex : (int?)null,
            Repair = _repairGestures ? new[] { "gesture_items" } : Array.Empty<string>() };
        if (!Prompt.Confirm(L.T("Apply these edits?"), summary + "\n\n" + L.F($"All saves related to {_snapshot.Character.Name} will be backed up first."), L.T("Apply"))) return;
        var result = await Run<SaveEditor.WriteResult>("apply", _selected.SlotNumber, edit);
        Prompt.Tell(L.T("Backup folder"), result.Backup ?? ""); await Refresh(_selected.SlotNumber);
    }
    private void AddItems()
    {
        if (_snapshot == null) return;
        // The list shown is the one added to: the inventory or the storage box (each holds its own stack of a goods item).
        var storage = StorageShown;
        var held = _items.Where(r => !r.IsPending && r.Item.Section == (storage ? SaveEditor.StorageSection : 0) && r.Item.Kind == "goods").Select(r => (4, r.Item.Number))
            .Concat(_added.Where(a => a.Category == 4 && a.Storage == storage).Select(a => (4, a.Number)))
            .Concat(_items.Where(r => r.IsGesture).Select(r => (SaveEditorAddDialog.Gestures, r.Item.Number)));
        var gemsToInventory = false;
        var dialog = new SaveEditorAddDialog((category, text) => _source.Run("catalog", Kind, edit: new { category, text }), held, GemEffects, storage) { Owner = this };
        if (dialog.ShowDialog() != true) return;
        foreach (var picked in dialog.Result)
        {
            // New gems and runes are made in the inventory only.
            var pick = picked with { Storage = storage && picked.Category is 0 or 1 or 4 };
            gemsToInventory |= storage && pick.Category is 2 or 8;
            if (!_added.Any(a => a.Category == pick.Category && a.Number == pick.Number && a.Category is 4 or SaveEditorAddDialog.Gestures && a.Storage == pick.Storage))
            {
                _added.Add(pick);
                var item = new SaveEditor.Item { Section = pick.Storage ? SaveEditor.StorageSection : 0,
                    Kind = pick.Category switch { 0 => "weapon", 1 => "armor", 4 => "goods", SaveEditorAddDialog.Gestures => ItemRow.GestureKind, _ => "gem" },
                    Number = pick.Number, Name = pick.Name, Count = pick.Count, Icon = pick.Icon,
                    // A rune's shape is its slot: 2 is the oath slot (the catalogue's RUNE_ROWS), 1 a Caryll rune.
                    Gem = pick.Category == 8 ? new(0, 2, pick.Shape, pick.Shape == 2 ? 2 : 1, false, [new(pick.Number, pick.Name)]) :
                        pick.Category == 2 ? new(0, 1, pick.Shape, 0, false, pick.Effects ?? []) : null };
                ItemRow? pending = null;
                pending = new ItemRow(item, UpdateState, removePending: () =>
                {
                    _added.RemoveAt(_added.FindIndex(a => ReferenceEquals(a, pick)));
                    _items.Remove(pending!); BindItems(); RefreshItems(); UpdateState();
                });
                _items.Add(pending);
                if (pick.Category == 2) _ = ShowGemPreview(pending);  // a new blood gem's name and icon come from its effects
            }
        }
        BindItems(); RefreshItems();
        UpdateState();
        if (gemsToInventory) Prompt.Tell(L.T("Save editor"), L.T("New gems and runes are added to the inventory, not the storage box."));
    }
    internal sealed record PendingPayload(object[] Add, long[] CopyGems, Dictionary<string, object>[] AddGems);
    internal static PendingPayload BuildPendingPayload(IEnumerable<SaveEditorAddDialog.Pick> adds, IEnumerable<ItemRow> copies)
    {
        var picks = adds.ToArray();
        return new(picks.Where(a => a.Category is 0 or 1 or 4)
            .Select(a => a.Storage
                ? new { a.Category, a.Number, Count = a.Category == 4 ? a.Count : (int?)null, Storage = true }
                : (object)new { a.Category, a.Number, Count = a.Category == 4 ? a.Count : (int?)null }).ToArray(),
            copies.Select(c => c.Item.Gem!.Handle).ToArray(),
            picks.Where(a => a.Category is 2 or 8).Select(a => a.Category == 8
                ? new Dictionary<string, object> { ["type"] = 2, ["effect"] = a.Number }
                : new Dictionary<string, object> { ["type"] = 1, ["shape"] = a.Shape,
                    ["effects"] = (a.Effects ?? []).Select(e => e.Id).ToArray() }).ToArray());
    }
    private void QueueGemCopy(ItemRow source)
    {
        var original = source.Item;
        var gem = original.Gem!;
        var item = new SaveEditor.Item { Kind = "gem", Name = original.Name, Count = 1, Icon = original.Icon,
            Gem = gem with { SocketedIn = null } };
        ItemRow? pending = null;
        pending = new ItemRow(item, UpdateState, removePending: () =>
        {
            _gemCopies.Remove(source); _items.Remove(pending!); BindItems(); RefreshItems(); UpdateState();
        });
        _gemCopies.Add(source); _items.Add(pending);
        BindItems(); RefreshItems(); UpdateState();
    }
    private async Task<SaveEditor.GemEffect[]> GemEffects()
    {
        var first = _effectChoices == null;
        _effectChoices ??= await Run<SaveEditor.GemEffect[]>("effects");
        if (first) _ = PreloadGemIcons();
        if (_effectChoices.Length == 0) throw new InvalidOperationException(L.T("The game's gem list could not be read. Check the game folder in Settings."));
        return _effectChoices;
    }
    private async Task EditGem(ItemRow row)
    {
        var choices = await GemEffects();
        var gem = row.Item.Gem!;
        Task<SaveEditor.GemPreview?> Preview(int[] effects) => GemPreview(gem, effects);
        var dialog = new SaveEditorGemDialog(row.Title, row.Effects, choices, Preview) { Owner = this };
        if (dialog.ShowDialog() == true && dialog.Result is { } result)
        {
            row.Effects = result;
            if (await Preview(result.Select(e => e.Id).ToArray()) is { } preview) row.ShowPreview(preview);
        }
    }
    private async Task<SaveEditor.GemPreview?> GemPreview(SaveEditor.Gem gem, int[] effects)
    {
        // Only a nicety: without it the dialog and the row keep their text, and Apply still checks the effects.
        try { return await Run<SaveEditor.GemPreview>("gem_preview", edit: new { gem.Gen, gem.Shape, Effects = effects }); }
        catch (Exception e) when (e is InvalidOperationException or IOException or JsonException) { return null; }
    }
    private async Task ShowGemPreview(ItemRow row)
    {
        if (await GemPreview(row.Item.Gem!, row.Item.Gem!.Effects.Select(e => e.Id).ToArray()) is { } preview) row.ShowPreview(preview);
    }
    private async Task PreloadGemIcons()
    {
        try { await _source.Run("gem_icons", Kind); }
        catch (Exception e) when (e is InvalidOperationException or IOException or JsonException) { }
    }
    private void ExportFace()
    {
        if (_snapshot?.Character.Face is not { } face) return;
        var dialog = new Microsoft.Win32.SaveFileDialog { Title = L.T("Export appearance"), FileName = _snapshot.Character.Name + ".face",
            Filter = L.T("Appearance files") + "|*.face|" + L.T("All files") + "|*.*" };
        if (dialog.ShowDialog(this) != true) return;
        try { File.WriteAllBytes(dialog.FileName, Convert.FromBase64String(face)); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or FormatException)
        {
            Prompt.Tell(L.T("Save editor"), L.T("The appearance file could not be written."));
        }
    }
    private void ImportFace()
    {
        if (_snapshot?.Character.Face == null) return;
        var dialog = new Microsoft.Win32.OpenFileDialog { Title = L.T("Import appearance"),
            Filter = L.T("Appearance files") + "|*.face|" + L.T("All files") + "|*.*" };
        if (dialog.ShowDialog(this) != true) return;
        byte[] bytes;
        try { bytes = new FileInfo(dialog.FileName).Length == SaveEditor.FaceBytes ? File.ReadAllBytes(dialog.FileName) : []; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { bytes = []; }
        if (bytes.Length != SaveEditor.FaceBytes)
        {
            Prompt.Tell(L.T("Save editor"), string.Format(L.T("This is not an appearance file: one is exactly {0} bytes."), SaveEditor.FaceBytes));
            return;
        }
        var face = Convert.ToBase64String(bytes);
        // The character's own appearance picked again is no change.
        (_newFace, _newFaceName) = face == _snapshot.Character.Face ? (null, null) : (face, Path.GetFileName(dialog.FileName));
        UpdateState();
    }
    private async Task Restore(SaveEditor.Backup backup)
    {
        if (!CanDiscard()) return;
        if (!Prompt.Confirm(L.T("Restore backup"), L.T("Restore this backup? All current saves of this type will be backed up first."), L.T("Restore"))) return;
        var result = await Run<SaveEditor.WriteResult>("restore", backup: backup.Name);
        Prompt.Tell(L.T("Backup folder"), result.Backup ?? ""); await Refresh(_selected?.SlotNumber);
    }
}
