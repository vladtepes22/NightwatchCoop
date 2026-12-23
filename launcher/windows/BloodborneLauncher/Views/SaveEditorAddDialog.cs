using System.Globalization;
using System.IO;
using System.Text.Json;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Markup;
using System.Windows.Media;
using BloodborneLauncher.Core;
using Wpf.Ui.Controls;
using Button = Wpf.Ui.Controls.Button;
using TextBlock = System.Windows.Controls.TextBlock;
using TextBox = Wpf.Ui.Controls.TextBox;

namespace BloodborneLauncher.Views;

// Picks items to add to the open save from the game's own item list. Nothing is written here: the save editor
// window keeps the picks as unsaved changes until Apply.
internal sealed class SaveEditorAddDialog : Window
{
    internal sealed record Pick(int Category, int Number, string Name, int Count, int Shape = 1, SaveEditor.GemEffect[]? Effects = null, string? Icon = null, bool Storage = false);

    public sealed class Row(int number, string name, ImageSource? icon, int category = 0, string? iconPath = null, int shape = 1)
    {
        public int Shape { get; } = shape;
        public string? IconPath { get; } = iconPath;
        public int Category { get; } = category;
        public int Number { get; } = number;
        public string Name { get; } = name;
        public ImageSource? Icon { get; } = icon;
        public string Meta => L.T("Item ID") + " " + Number;
        public Visibility IconVisibility => Icon != null ? Visibility.Visible : Visibility.Collapsed;
    }
    private sealed record Found(int Number, string? Name, string? Icon, int Category = 0, int Shape = 1);
    // Every shape a new blood gem can have (the catalogue's ADD_SHAPES), in the order the list shows them.
    private static readonly int[] GemShapes = [1, 2, 4, 8, 63];

    // Category 2 is a local gem pick; category 8 is the rune catalogue. Both use add_gems.
    // Category 9 is the list of the Nocturne mod: each row carries its own category (goods, weapon or armour).
    // All (-1, the default; user 4 Nov) asks every list but the gem pick and merges them, each row keeping its category.
    private const int All = -1;
    // Category 10 is the game's gestures: a pick is learned (the save's gesture list), never held as an item.
    internal const int Gestures = 10;
    private static readonly int[] Categories = { All, 4, 0, 1, 2, 8, Gestures, 9 };
    private static readonly int[] AllLists = { 4, 0, 1, 8, Gestures, 9 };
    private const int SearchPauseMs = 200;
    private readonly Func<int, string, Task<string>> _catalog;
    private readonly ComboBox _kind = new(), _shape = new();
    private readonly StackPanel _gemPanel = new();
    private readonly TextBlock _gemSummary = LauncherPage.Text("", "Muted");
    private readonly Func<Task<SaveEditor.GemEffect[]>>? _effects;
    private SaveEditor.GemEffect[] _pickedEffects = [];
    private Grid _host = null!;
    private bool _loadingCatalog;
    private string? _catalogError;
    private readonly TextBox _search = new(), _count = new() { Text = "1", Width = 70 };
    private readonly ListBox _list = new();
    private readonly TextBlock _empty = LauncherPage.Text("", "Muted"), _countLabel = LauncherPage.Text(L.T("Count"), "StatLabel");
    private readonly Button _ok;
    private readonly TextBlock _heldText = new() { TextWrapping = TextWrapping.Wrap, Foreground = Brushes.White };
    private readonly Border _heldNote = new() { Background = NoteBrush, CornerRadius = new CornerRadius(6), Padding = new Thickness(12, 8, 12, 8),
        Margin = new Thickness(0, 10, 0, 0), Visibility = Visibility.Collapsed };
    private static readonly SolidColorBrush NoteBrush = FrozenBrush(Color.FromArgb(0xE6, 0x10, 0x10, 0x12));
    private static SolidColorBrush FrozenBrush(Color color)
    {
        var brush = new SolidColorBrush(color);
        brush.Freeze();
        return brush;
    }
    private readonly HashSet<(int, int)> _held;
    private readonly bool _storage;
    private int _run;
    // Decoded once per file: a search shows mostly the icons the last one did.
    private static readonly System.Collections.Concurrent.ConcurrentDictionary<string, ImageSource?> Icons = new();
    public Pick[] Result { get; private set; } = [];

    /// <param name="catalog">Asks the save editor's worker for the items of a category matching a text (JSON rows).</param>
    /// <param name="held">(category, number) the open save already holds as goods: those are edited in the list, not added.</param>
    /// <param name="storage">The items go to the storage box, which takes more of some goods.</param>
    public SaveEditorAddDialog(Func<int, string, Task<string>> catalog, IEnumerable<(int Category, int Number)> held,
        Func<Task<SaveEditor.GemEffect[]>>? effects = null, bool storage = false)
    {
        _catalog = catalog; _held = held.ToHashSet(); _effects = effects; _storage = storage;
        Title = L.T("Add item"); Width = 600; Height = 660; MinWidth = 460; MinHeight = 460;
        WindowStartupLocation = WindowStartupLocation.CenterOwner;
        SetResourceReference(BackgroundProperty, "DialogBackgroundBrush");
        SetResourceReference(ForegroundProperty, "TextFillColorPrimaryBrush");
        SetResourceReference(FontFamilyProperty, "UiFont");
        UseLayoutRounding = true; SourceInitialized += (_, _) => WindowTheme.Apply(this);
        var body = new Grid { Margin = new Thickness(22) };
        foreach (var height in new[] { GridLength.Auto, GridLength.Auto, new GridLength(1, GridUnitType.Star), GridLength.Auto, GridLength.Auto })
            body.RowDefinitions.Add(new() { Height = height });
        void Put(UIElement element, int row) { Grid.SetRow(element, row); body.Children.Add(element); }

        var top = new Grid { Margin = new Thickness(0, 0, 0, 10) };
        top.ColumnDefinitions.Add(new() { Width = GridLength.Auto });
        top.ColumnDefinitions.Add(new() { Width = new GridLength(1, GridUnitType.Star) });
        foreach (var text in new[] { L.T("All"), L.T("Goods"), L.T("Weapons"), L.T("Armor"), L.T("Blood gem"), L.T("Caryll rune"), L.T("Gestures"), "Nocturne" }) _kind.Items.Add(text);
        _kind.SelectedIndex = 0; _kind.MinWidth = 150; _kind.Margin = new Thickness(0, 0, 12, 0);
        AutomationProperties.SetName(_kind, L.T("Add item"));
        Grid.SetColumn(_kind, 0); top.Children.Add(_kind);
        _search.PlaceholderText = L.T("Search items"); AutomationProperties.SetName(_search, L.T("Search items"));
        Grid.SetColumn(_search, 1); top.Children.Add(_search);
        Put(top, 0);
        var hint = LauncherPage.Text(L.T("Click an item, or tick the boxes to add several, then Add. For a blood gem, choose its effects."), "Muted");
        hint.TextWrapping = TextWrapping.Wrap; hint.Margin = new Thickness(0, 0, 0, 10); Put(hint, 1);

        // A click picks that one item; the check box on the left adds or removes items for a multiple pick (user, 4 Nov: no Ctrl or
        // Shift). Multiple mode is the check boxes' state; a click on the row itself clears the others first.
        _list.SelectionMode = SelectionMode.Multiple; _list.ItemTemplate = RowTemplate();
        _list.ItemContainerStyle = SaveEditorXaml.RowStyle(22, selectable: true); // the editor's scroll gutter: the bar draws over the rows
        _list.PreviewMouseLeftButtonDown += (_, e) =>
        {
            if (e.OriginalSource is not DependencyObject hit || Ancestor<CheckBox>(hit) != null) return;
            if (Ancestor<ListBoxItem>(hit) is not { DataContext: Row row }) return;
            if (e.ClickCount > 1) return; // the double click adds (MouseDoubleClick)
            _list.SelectedItems.Clear();
            _list.SelectedItems.Add(row);
            e.Handled = true;
            _list.Focus();
        };
        _list.BorderThickness = new Thickness(0); _list.Background = Brushes.Transparent;
        ScrollViewer.SetHorizontalScrollBarVisibility(_list, ScrollBarVisibility.Disabled);
        VirtualizingPanel.SetIsVirtualizing(_list, true);
        AutomationProperties.SetName(_list, L.T("Add item"));
        _list.SelectionChanged += (_, _) => Update(); _list.MouseDoubleClick += (_, _) => { if (_ok!.IsEnabled) Accept(); };
        var host = new Grid(); host.Children.Add(_list);
        _empty.Margin = new Thickness(12, 24, 12, 0); _empty.VerticalAlignment = VerticalAlignment.Top; host.Children.Add(_empty);
        _host = host; Put(host, 2);
        _gemPanel.Visibility = Visibility.Collapsed;
        _gemPanel.Children.Add(LauncherPage.Text(L.T("Shape"), "StatLabel"));
        foreach (var shape in GemShapes) _shape.Items.Add(ItemRow.ShapeName(shape));
        _shape.SelectedIndex = 0; _shape.Margin = new Thickness(0, 6, 0, 12);
        AutomationProperties.SetName(_shape, L.T("Shape")); _gemPanel.Children.Add(_shape);
        var chooseEffects = new Button { Content = L.T("Edit effects"), HorizontalAlignment = HorizontalAlignment.Left };
        chooseEffects.Click += async (_, _) =>
        {
            chooseEffects.IsEnabled = false;
            try
            {
                var choices = _effects == null ? [] : await _effects();
                if (choices.Length == 0) throw new InvalidOperationException(L.T("The game's gem list could not be read. Check the game folder in Settings."));
                var picker = new SaveEditorGemDialog(L.T("Blood gem"), _pickedEffects, choices) { Owner = this };
                if (picker.ShowDialog() == true && picker.Result is { } picked)
                {
                    _pickedEffects = picked;
                    _gemSummary.Text = string.Join("\n", picked.Select(e => e.Text));
                }
            }
            catch (Exception e) when (e is InvalidOperationException or IOException or JsonException)
            { Prompt.Tell(L.T("Edit effects"), e.Message); }
            finally { chooseEffects.IsEnabled = true; Update(); }
        };
        _gemPanel.Children.Add(chooseEffects);
        _gemSummary.TextWrapping = TextWrapping.Wrap; _gemSummary.Margin = new Thickness(0, 12, 0, 0);
        _gemPanel.Children.Add(_gemSummary); Put(_gemPanel, 2);

        var footer = new Grid { Margin = new Thickness(0, 14, 0, 0) };
        foreach (var width in new[] { GridLength.Auto, GridLength.Auto, new GridLength(1, GridUnitType.Star), GridLength.Auto, GridLength.Auto })
            footer.ColumnDefinitions.Add(new() { Width = width });
        void Place(UIElement element, int column) { Grid.SetColumn(element, column); footer.Children.Add(element); }
        _countLabel.VerticalAlignment = VerticalAlignment.Center; _countLabel.Margin = new Thickness(0, 0, 8, 0); Place(_countLabel, 0);
        AutomationProperties.SetName(_count, L.T("Count")); Place(_count, 1);
        var cancel = new Button { Content = L.T("Cancel"), MinWidth = 80, Margin = new Thickness(0, 0, 8, 0) };
        cancel.Click += (_, _) => Close(); Place(cancel, 3);
        _ok = new Button { Content = L.T("Add"), Appearance = ControlAppearance.Primary, MinWidth = 90, IsEnabled = false };
        _ok.Click += (_, _) => Accept(); Place(_ok, 4);
        // A picked item the save already holds: a dark note under the list, not over the rows (user, 4 Nov).
        _heldNote.Child = _heldText; Put(_heldNote, 3);
        Put(footer, 4);
        Content = body;

        _kind.SelectionChanged += async (_, _) => { _list.ItemsSource = null; Update(); await Load(); };
        // One search when typing pauses, not one per key: each asks the worker (requests queue) and decodes the icons it has not cached yet.
        _search.TextChanged += async (_, _) =>
        {
            var typed = ++_run;
            await Task.Delay(SearchPauseMs);
            if (typed == _run) await Load();
        };
        _count.TextChanged += (_, _) =>
        {
            Update();
        };
        PreviewKeyDown += (_, e) => { if (e.Key == Key.Escape) { e.Handled = true; Close(); } };
        Loaded += async (_, _) => await Load();
        UiScale.Attach(this, resize: true);
    }

    private static T? Ancestor<T>(DependencyObject? node) where T : DependencyObject
    {
        for (; node != null; node = node is Visual or System.Windows.Media.Media3D.Visual3D ? VisualTreeHelper.GetParent(node) : LogicalTreeHelper.GetParent(node))
            if (node is T found) return found;
        return null;
    }

    private int Category => Categories[Math.Max(0, _kind.SelectedIndex)];
    private bool IsGoods => Category is 4 or 9 or All;
    // The category an item is added in: its own in the merged lists (All, Nocturne), else the list's.
    private int RowCategory(Row r) => Category is 9 or All ? r.Category : Category;
    private bool IsGem => Category == 2;
    // Goods the list already holds and gestures already learned are not picked again.
    private bool Held(Row r) => RowCategory(r) is 4 or Gestures && _held.Contains((RowCategory(r), r.Number));
    private int? CountNumber => int.TryParse(_count.Text.Trim(), NumberStyles.None, CultureInfo.InvariantCulture, out var n) && n >= 1 && n <= MaxCount ? n : null;
    // One count for every goods item picked: the lowest of their limits. Nothing picked yet: the highest the list shown takes.
    private int MaxCount => _list.SelectedItems.Cast<Row>().Where(r => RowCategory(r) == 4)
        .Select(r => SaveEditor.MaxCount(true, r.Number, _storage)).DefaultIfEmpty(_storage ? SaveEditor.MaxStoredRefills : 99).Min();

    private static DataTemplate RowTemplate() => (DataTemplate)XamlReader.Parse(
        "<DataTemplate xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation'>" +
        "<Grid Margin='8,5' Background='Transparent'><Grid.ColumnDefinitions><ColumnDefinition Width='Auto'/><ColumnDefinition Width='Auto'/><ColumnDefinition Width='*'/></Grid.ColumnDefinitions>" +
        "<CheckBox VerticalAlignment='Center' Margin='0,0,10,0' MinWidth='0' Focusable='False' " +
        "IsChecked='{Binding IsSelected, Mode=TwoWay, RelativeSource={RelativeSource AncestorType=ListBoxItem}}'/>" +
        "<Image Grid.Column='1' Source='{Binding Icon}' Width='36' Height='36' Margin='0,0,12,0' Visibility='{Binding IconVisibility}'/>" +
        "<StackPanel Grid.Column='2' VerticalAlignment='Center'><TextBlock Text='{Binding Name}' TextTrimming='CharacterEllipsis'/>" +
        "<TextBlock Text='{Binding Meta}' Opacity='0.65' FontSize='12'/></StackPanel></Grid></DataTemplate>");

    private async Task Load()
    {
        var run = ++_run;
        var category = Category;
        if (IsGem) { _loadingCatalog = false; Update(); return; }
        _loadingCatalog = true; _catalogError = null; _list.ItemsSource = null; Update();
        try
        {
            var text = _search.Text.Trim();
            var lists = category == All ? AllLists : [category];
            var answers = new List<(int List, string Json)>();
            foreach (var list in lists) answers.Add((list, await _catalog(list, text))); // the worker takes one request at a time
            if (run != _run) return;
            // A plain list's rows are its category; the Nocturne list's rows carry their own (goods, weapon or armour).
            var found = answers.SelectMany(a => (JsonSerializer.Deserialize<Found[]>(a.Json, SaveEditor.Json) ?? [])
                    .Select(f => a.List == 9 || category == 9 ? f : f with { Category = a.List }))
                .DistinctBy(f => (f.Category, f.Number)).ToList();
            var rows = await Task.Run(() => found.Select(f => new Row(f.Number, f.Name ?? "", CachedIcon(f.Icon), f.Category, f.Icon, f.Shape)).ToList());
            if (run != _run) return;
            _list.ItemsSource = rows;
            _empty.Text = rows.Count == 0 ? L.T("No items found") : "";
        }
        catch (Exception e) when (e is InvalidOperationException or IOException or JsonException)
        {
            if (run != _run) return;
            _list.ItemsSource = null; _catalogError = L.T("The game's item list could not be read. Check the game folder in Settings.");
        }
        _loadingCatalog = false; Update();
    }
    private static ImageSource? CachedIcon(string? path)
    {
        if (string.IsNullOrEmpty(path)) return null;
        if (Icons.TryGetValue(path, out var known)) return known;
        var icon = ItemRow.LoadIcon(path);  // a file that failed is tried again next time: it may have been half written
        if (icon != null) Icons[path] = icon;
        return icon;
    }

    private void Update()
    {
        if (_ok == null) return;
        // Over the limit becomes the limit, when typing and when another item is picked.
        if (int.TryParse(_count.Text.Trim(), NumberStyles.None, CultureInfo.InvariantCulture, out var typed) && typed > MaxCount)
        {
            _count.Text = MaxCount.ToString(CultureInfo.InvariantCulture); _count.CaretIndex = _count.Text.Length;
            return;  // the change raises TextChanged, which comes back here
        }
        _countLabel.Visibility = _count.Visibility = IsGoods ? Visibility.Visible : Visibility.Collapsed;
        _gemPanel.Visibility = IsGem ? Visibility.Visible : Visibility.Collapsed;
        _host.Visibility = _search.Visibility = IsGem ? Visibility.Collapsed : Visibility.Visible;
        if (IsGem)
        {
            _ok.IsEnabled = _pickedEffects.Length is >= 1 and <= ItemRow.MaxGemEffects;
            _heldNote.Visibility = Visibility.Collapsed;
            return;
        }
        var chosen = _list.SelectedItems.Cast<Row>().ToList();
        _ok.IsEnabled = !_loadingCatalog && chosen.Count > 0 && (!IsGoods || CountNumber != null) &&
            chosen.All(r => !Held(r));
        _empty.Text = _catalogError ?? (_list.ItemsSource is List<Row> { Count: 0 } ? L.T("No items found") : "");
        var held = chosen.Any(Held);
        _heldText.Text = !held ? "" : chosen.Where(Held).All(r => RowCategory(r) == Gestures) ? L.T("This gesture is already learned.")
            : L.T("Already in your save: change its count in the inventory instead.");
        _heldNote.Visibility = held ? Visibility.Visible : Visibility.Collapsed;
    }
    private void Accept()
    {
        if (!_ok.IsEnabled) return;
        if (IsGem)
        {
            Result = [new Pick(2, 0, L.T("Blood gem"), 1, GemShapes[_shape.SelectedIndex], _pickedEffects.ToArray())];
            DialogResult = true; return;
        }
        var count = IsGoods ? CountNumber ?? 1 : 1;
        Result = _list.SelectedItems.Cast<Row>().Select(r => new Pick(RowCategory(r), r.Number, r.Name, RowCategory(r) == 4 ? count : 1, r.Shape, Icon: r.IconPath)).ToArray();
        DialogResult = true;
    }
}
