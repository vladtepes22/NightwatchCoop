using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using BloodborneLauncher.Core;
using Wpf.Ui.Controls;
using Button = Wpf.Ui.Controls.Button;
using TextBlock = System.Windows.Controls.TextBlock;
using TextBox = Wpf.Ui.Controls.TextBox;

namespace BloodborneLauncher.Views
{
    /// <summary>
    /// One setting: its title on the left (descriptions in an ⓘ tooltip), its control on the right,
    /// or below it for wide controls such as segmented buttons. Hint is a line under the title for
    /// live status (a path, "not available on this GPU"); it stays hidden until something is set. Warning is a
    /// line under it in the warning colour, for a problem the player must act on.
    /// </summary>
    public sealed class SettingRow : Border
    {
        public SymbolIcon Icon { get; }
        public TextBlock Hint { get; }
        public TextBlock Warning { get; }
        /// <summary>The title and its (i) mark; a page can add small badges after them (Badge).</summary>
        public StackPanel TitleLine { get; }
        public string Title { get; }
        /// <summary>The description (the ⓘ tooltip).</summary>
        public string? Info { get; }

        /// <summary>A setting the settings search finds: set for rows a page puts in with LauncherPage.Add,
        /// not for list entries such as trophies, mods or connection test results.</summary>
        public bool Searchable { get; set; }
        /// <summary>The group header the row is under ("Experimental"), for the search results.</summary>
        public string? Section { get; set; }
        /// <summary>A choice row's options ("FSR 4 · DLSS · TAA"), so searching for an option finds its row.</summary>
        public string Choices { get; set; } = "";

        public bool ShowIcon
        {
            get => Icon.Visibility == Visibility.Visible;
            set => Icon.Visibility = value ? Visibility.Visible : Visibility.Collapsed;
        }

        public SettingRow(SymbolRegular icon, string title, string? info, object? control, bool wide)
        {
            Title = title;
            Info = info;
            Padding = new Thickness(14, 7, 14, 7);
            MinHeight = 38;
            BorderThickness = new Thickness(0, 1, 0, 0);
            SetResourceReference(BorderBrushProperty, "GlassDividerBrush");
            PlainBackground();

            Icon = new SymbolIcon { Symbol = icon, FontSize = 18, Margin = new Thickness(0, 0, 12, 0), VerticalAlignment = VerticalAlignment.Center,
                Visibility = Visibility.Collapsed };

            var name = new TextBlock { Text = title, FontSize = 13.5, VerticalAlignment = VerticalAlignment.Center, TextTrimming = TextTrimming.CharacterEllipsis };
            var titleLine = TitleLine = new StackPanel { Orientation = Orientation.Horizontal };
            titleLine.Children.Add(name);
            if (!string.IsNullOrWhiteSpace(info))
            {
                var mark = new SymbolIcon { Symbol = SymbolRegular.Info16, FontSize = 12, Margin = new Thickness(6, 1, 0, 0), VerticalAlignment = VerticalAlignment.Center, ToolTip = info, Cursor = Cursors.Help };
                mark.SetResourceReference(System.Windows.Documents.TextElement.ForegroundProperty, "TextFillColorTertiaryBrush");
                ToolTipService.SetInitialShowDelay(mark, 150);
                titleLine.Children.Add(mark);
            }

            Hint = new TextBlock { FontSize = 11.5, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 2, 0, 0), Visibility = Visibility.Collapsed };
            Hint.SetResourceReference(TextBlock.ForegroundProperty, "TextFillColorTertiaryBrush");
            Warning = new TextBlock { FontSize = 11.5, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 2, 0, 0), Visibility = Visibility.Collapsed };
            Warning.SetResourceReference(TextBlock.ForegroundProperty, "WarningTextBrush");
            var notes = new StackPanel();
            notes.Children.Add(Hint);
            notes.Children.Add(Warning);

            var text = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
            text.Children.Add(titleLine);

            var grid = new Grid();
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            grid.Children.Add(Icon);
            Grid.SetColumn(text, 1);
            grid.Children.Add(text);

            if (control is UIElement element)
            {
                if (wide)
                {
                    // Title on its own line, the control across the row, the hint under it.
                    grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
                    grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
                    if (element is FrameworkElement fe) fe.Margin = new Thickness(0, 8, 0, 0);
                    Grid.SetRow(element, 1);
                    Grid.SetColumn(element, 1);
                    Grid.SetColumnSpan(element, 2);
                    grid.Children.Add(element);
                    grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
                    Grid.SetRow(notes, 2);
                    Grid.SetColumn(notes, 1);
                    Grid.SetColumnSpan(notes, 2);
                    grid.Children.Add(notes);
                }
                else
                {
                    text.Children.Add(notes);
                    if (element is FrameworkElement fe) fe.Margin = new Thickness(12, 0, 0, 0);
                    Grid.SetColumn(element, 2);
                    grid.Children.Add(element);
                }
            }
            else
                text.Children.Add(notes);

            Child = grid;
        }

        /// <summary>A picture in the icon's place (a trophy's own), <paramref name="size"/> pixels
        /// square; grey when <paramref name="grey"/>.</summary>
        public void SetPicture(string file, double size, bool grey)
        {
            if (Icon.Parent is not Grid grid || Picture(file, (int)(size * 2), grey) is not { } source) return;
            var image = new System.Windows.Controls.Image
            {
                Source = source, Width = size, Height = size, Margin = Icon.Margin, VerticalAlignment = VerticalAlignment.Center,
            };
            RenderOptions.SetBitmapScalingMode(image, BitmapScalingMode.HighQuality);
            grid.Children.Add(image);
            Icon.Visibility = Visibility.Collapsed;
        }

        /// <summary>A picture file decoded at <paramref name="pixels"/> wide, frozen; null if it cannot be read.</summary>
        public static ImageSource? Picture(string file, int pixels, bool grey = false)
        {
            try
            {
                var bitmap = new System.Windows.Media.Imaging.BitmapImage();
                bitmap.BeginInit();
                bitmap.CacheOption = System.Windows.Media.Imaging.BitmapCacheOption.OnLoad;
                bitmap.DecodePixelWidth = pixels;
                bitmap.UriSource = new Uri(file);
                bitmap.EndInit();
                bitmap.Freeze();
                if (!grey) return bitmap;
                var gray = new System.Windows.Media.Imaging.FormatConvertedBitmap(bitmap, PixelFormats.Gray8, null, 0);
                gray.Freeze();
                return gray;
            }
            catch (Exception)
            {
                return null;
            }
        }

        /// <summary>No background of its own: the group's glass box shows through.</summary>
        private void PlainBackground() => ClearValue(BackgroundProperty);

        /// <summary>Lights the row up in the accent colour for a moment, then fades back: the settings
        /// search found it.</summary>
        public void Flash()
        {
            var accent = TryFindResource("AccentTextFillColorPrimaryBrush") is SolidColorBrush { Color: var c } ? c : Colors.SteelBlue;
            var glow = new SolidColorBrush(Color.FromArgb(0x55, accent.R, accent.G, accent.B));
            Background = glow;
            var fade = new System.Windows.Media.Animation.DoubleAnimation(1, 0, TimeSpan.FromSeconds(1.2)) { BeginTime = TimeSpan.FromSeconds(0.9) };
            // A second search for the same row while this one fades has its own glow: leave that one be.
            fade.Completed += (_, _) => { if (ReferenceEquals(Background, glow)) PlainBackground(); };
            glow.BeginAnimation(Brush.OpacityProperty, fade);
        }
    }

    /// <summary>A row of options where one is chosen, like the PS4/macOS segmented control.</summary>
    /// <summary>A setting whose only two choices are On and Off: a switch, not a drop-down. Select and Changed
    /// work by choice index, as on Segmented, so a page treats both alike.</summary>
    public sealed class ChoiceSwitch : ToggleSwitch
    {
        private readonly int _on;
        public IReadOnlyList<Choice> Choices { get; }
        public event Action<int>? Changed;

        private ChoiceSwitch(IReadOnlyList<Choice> choices, int on)
        {
            Choices = choices;
            _on = on;
            // A subclass gets no implicit style of its own: take the switch's.
            SetResourceReference(StyleProperty, typeof(ToggleSwitch));
            VerticalAlignment = VerticalAlignment.Center;
            Click += (_, _) => Changed?.Invoke(SelectedIndex);
        }

        /// <summary>A switch for these choices, or null when they are not exactly On and Off.</summary>
        public static ChoiceSwitch? For(IReadOnlyList<Choice> choices)
        {
            if (choices.Count != 2) return null;
            string on = L.T("On"), off = L.T("Off");
            if (choices[0].Label == on && choices[1].Label == off) return new ChoiceSwitch(choices, 0);
            if (choices[0].Label == off && choices[1].Label == on) return new ChoiceSwitch(choices, 1);
            return null;
        }

        public int SelectedIndex => IsChecked == true ? _on : 1 - _on;

        public void Select(int index, bool notify)
        {
            IsChecked = index == _on;
            if (notify) Changed?.Invoke(SelectedIndex);
        }
    }

    public sealed class Segmented : Border
    {
        private readonly List<Border> _items = new();
        private readonly IReadOnlyList<Choice> _choices;
        public int SelectedIndex { get; private set; } = -1;
        public event Action<int>? Changed;

        public Segmented(IReadOnlyList<Choice> choices, Func<Choice, bool>? enabled = null)
        {
            _choices = choices;
            CornerRadius = new CornerRadius(14);
            Padding = new Thickness(3);
            SetResourceReference(BackgroundProperty, "PillTrackBrush");

            var grid = new Grid();
            for (var i = 0; i < choices.Count; i++)
            {
                grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                var index = i;
                var choice = choices[i];
                var label = new TextBlock
                {
                    Text = Short(choice.Label),
                    FontSize = 12.5,
                    HorizontalAlignment = HorizontalAlignment.Center,
                    VerticalAlignment = VerticalAlignment.Center,
                    TextTrimming = TextTrimming.CharacterEllipsis,
                };
                var item = new Border
                {
                    CornerRadius = new CornerRadius(11),
                    Padding = new Thickness(8, 5, 8, 5),
                    Child = label,
                    Cursor = Cursors.Hand,
                    Background = Brushes.Transparent,
                    ToolTip = choice.Label != Short(choice.Label) || choice.Note != null
                        ? string.Join("\n", new[] { choice.Label, choice.Note }.Where(t => t != null))
                        : null,
                };
                var on = enabled?.Invoke(choice) ?? true;
                item.IsEnabled = on;
                if (!on) label.Opacity = 0.35;
                item.MouseLeftButtonUp += (_, _) => Select(index, notify: true);
                item.MouseEnter += (_, _) => { if (index != SelectedIndex) item.SetResourceReference(BackgroundProperty, "SidebarItemHoverBrush"); };
                item.MouseLeave += (_, _) => { if (index != SelectedIndex) item.Background = Brushes.Transparent; };
                Grid.SetColumn(item, i);
                grid.Children.Add(item);
                _items.Add(item);
            }
            Child = grid;
        }

        /// <summary>"TAA (native anti-aliasing)" → "TAA": the full label is in the tooltip. Full-width and
        /// unspaced brackets count too, as Chinese and Korean write them.</summary>
        public static string Short(string label) =>
            label.IndexOfAny(new[] { '(', '（' }) is > 0 and var i ? label[..i].TrimEnd() : label;

        /// <summary>Shows or hides one choice; a hidden one takes no room.</summary>
        public void SetVisible(int index, bool visible)
        {
            _items[index].Visibility = visible ? Visibility.Visible : Visibility.Collapsed;
            ((Grid)Child).ColumnDefinitions[index].Width = visible ? new GridLength(1, GridUnitType.Star) : new GridLength(0);
        }

        public void Select(int index, bool notify)
        {
            if (index < 0 || index >= _items.Count || !_items[index].IsEnabled) return;
            SelectedIndex = index;
            for (var i = 0; i < _items.Count; i++)
            {
                var label = (TextBlock)_items[i].Child;
                if (i == index)
                {
                    _items[i].SetResourceReference(BackgroundProperty, "SegmentSelectedBrush");
                    label.SetResourceReference(TextBlock.ForegroundProperty, "SegmentSelectedTextBrush");
                    label.FontWeight = FontWeights.SemiBold;
                }
                else
                {
                    _items[i].Background = Brushes.Transparent;
                    label.SetResourceReference(TextBlock.ForegroundProperty, "TextFillColorPrimaryBrush");
                    label.FontWeight = FontWeights.Normal;
                }
            }
            if (notify) Changed?.Invoke(index);
        }
    }

    /// <summary>The rows inside an Advanced section (folded away until it is opened).</summary>
    public sealed class AdvancedRows : StackPanel { }

    /// <summary>
    /// One of a page's own tabs (the Randomizer's Play and Create world): the page shows one at a time. Its groups get their
    /// panes like the page's, and the settings search still finds its rows: Open shows it.
    /// </summary>
    public sealed class PageTab : StackPanel
    {
        public Action? Open { get; init; }
    }

    /// <summary>
    /// A folded part of a group: an "Advanced (n)" line that opens and closes the rows under it.
    /// Rows put in Rows stay searchable; the search opens the section to show one.
    /// </summary>
    public sealed class AdvancedSection : StackPanel
    {
        public AdvancedRows Rows { get; } = new() { Visibility = Visibility.Collapsed };
        private readonly SymbolIcon _chevron;
        private readonly TextBlock _label;
        private readonly string _title;

        public AdvancedSection(string title, string? tip = null)
        {
            _title = title;
            _chevron = new SymbolIcon { Symbol = SymbolRegular.ChevronRight16, FontSize = 12, Margin = new Thickness(0, 0, 8, 0), VerticalAlignment = VerticalAlignment.Center };
            _chevron.SetResourceReference(System.Windows.Documents.TextElement.ForegroundProperty, "TextFillColorSecondaryBrush");
            _label = new TextBlock { Text = title, FontSize = 12.5, VerticalAlignment = VerticalAlignment.Center };
            _label.SetResourceReference(TextBlock.ForegroundProperty, "TextFillColorSecondaryBrush");
            var header = new Border
            {
                Padding = new Thickness(14, 7, 14, 7),
                BorderThickness = new Thickness(0, 1, 0, 0),
                Background = Brushes.Transparent,
                Cursor = Cursors.Hand,
                Focusable = true,
                ToolTip = tip ?? L.T("Settings most players never need to change"),
                Child = LauncherPage.Row(_chevron, _label),
            };
            header.SetResourceReference(Border.BorderBrushProperty, "GlassDividerBrush");
            header.MouseLeftButtonUp += (_, _) => IsOpen = !IsOpen;
            header.KeyDown += (_, e) =>
            {
                if (e.Key is Key.Enter or Key.Space) { IsOpen = !IsOpen; e.Handled = true; }
            };
            header.MouseEnter += (_, _) => _label.SetResourceReference(TextBlock.ForegroundProperty, "TextFillColorPrimaryBrush");
            header.MouseLeave += (_, _) => _label.SetResourceReference(TextBlock.ForegroundProperty, "TextFillColorSecondaryBrush");
            Children.Add(header);
            Children.Add(Rows);
            Loaded += (_, _) => ShowCount();
        }

        public bool IsOpen
        {
            get => Rows.Visibility == Visibility.Visible;
            set
            {
                Rows.Visibility = value ? Visibility.Visible : Visibility.Collapsed;
                _chevron.Symbol = value ? SymbolRegular.ChevronDown16 : SymbolRegular.ChevronRight16;
                ShowCount();
            }
        }

        public void ShowCount()
        {
            var count = Rows.Children.OfType<SettingRow>().Count(r => r.Visibility == Visibility.Visible);
            _label.Text = count > 0 ? $"{_title} ({count})" : _title;
        }
    }

    /// <summary>
    /// A settings page: groups of compact rows, each group one rounded box (Sectionize puts the
    /// rows of a group into it once the page is built). The helpers bind a control straight to a
    /// settings.json or bbport.ini key and save on change.
    /// </summary>
    public abstract class LauncherPage : Page
    {
        protected static Workspace Ws => Workspace.Current;
        protected static LauncherSettings S => Ws.Settings;
        protected static IniFile Ini => Ws.Ini;

        protected StackPanel Body { get; }
        /// <summary>Where groups and rows go when no panel is given: Body, or the tab a page is filling.</summary>
        protected Panel Target { get; set; } = null!;
        protected ScrollViewer Scroller { get; }
        private bool _sectioned;

        protected LauncherPage(string title, string subtitle)
        {
            Background = Brushes.Transparent;
            // A Frame does not pass inherited properties on to its page: the window's crisp text
            // settings stopped at it, and every page drew WPF's default "Ideal" text (soft, blurry
            // at small sizes). Set again here.
            TextOptions.SetTextFormattingMode(this, TextFormattingMode.Display);
            TextOptions.SetTextRenderingMode(this, TextRenderingMode.ClearType);
            TextOptions.SetTextHintingMode(this, TextHintingMode.Fixed);
            RenderOptions.SetClearTypeHint(this, ClearTypeHint.Enabled);
            SetResourceReference(FontFamilyProperty, "UiFont");
            SetResourceReference(System.Windows.Documents.TextElement.FontFamilyProperty, "UiFont");
            UseLayoutRounding = true;
            SnapsToDevicePixels = true;
            SetResourceReference(ForegroundProperty, "TextFillColorPrimaryBrush");
            SetResourceReference(System.Windows.Documents.TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");

            // The tab says which page this is; no page title.
            Body = new StackPanel { Margin = new Thickness(20, 6, 20, 24), MaxWidth = 880 };
            Target = Body;
            Scroller = new ScrollViewer { VerticalScrollBarVisibility = ScrollBarVisibility.Auto, Content = Body };
            Content = Scroller;
            PageScroll.Attach(Scroller);
            Loaded += (_, _) =>
            {
                if (_sectioned) return;
                _sectioned = true;
                Sectionize();
            };
        }

        /// <summary>Called each time the page is shown; refresh anything read from disk.</summary>
        public virtual void OnShown() { }

        private readonly List<Action> _retire = new();
        /// <summary>Puts each bound row's control back on the value its setting has now.</summary>
        private readonly List<Action> _sync = new();
        /// <summary>A control is being set from its setting: its change event saves nothing.</summary>
        private bool _syncing;

        /// <summary><paramref name="remove"/> runs when the page is dropped: every handler a page puts on something that
        /// outlives it, and every timer it starts, or the page stays alive behind the one built in its place.</summary>
        protected void OnRetire(Action remove) => _retire.Add(remove);

        /// <summary>The page is dropped for good.</summary>
        public virtual void Retire()
        {
            foreach (var remove in _retire) remove();
            _retire.Clear();
        }

        /// <summary>bbport.ini changed: true when the page showed the new values itself and stays.</summary>
        public virtual bool RefreshIni() => false;

        protected void SyncRows()
        {
            _syncing = true;
            try { foreach (var sync in _sync) sync(); }
            finally { _syncing = false; }
        }

        /// <summary>The page has controls showing bbport.ini: it is built again when the game changes the file.</summary>
        public virtual bool ShowsIni => false;

        /// <summary>The page is listening for a key or a pad button.</summary>
        public virtual bool Capturing => false;

        /// <summary>Where the player is on a page, carried over to the page built in its place.</summary>
        public sealed record PageView(double Scroll, bool[] Open);

        public PageView View() => new(Scroller.VerticalOffset, Under(Body).OfType<AdvancedSection>().Select(s => s.IsOpen).ToArray());

        /// <summary>Applies <paramref name="view"/> to a page that is laid out.</summary>
        public void ApplyView(PageView view)
        {
            foreach (var (section, open) in Under(Body).OfType<AdvancedSection>().Zip(view.Open))
                section.IsOpen = open;
            Scroller.UpdateLayout();
            Scroller.ScrollToVerticalOffset(view.Scroll);
        }

        /// <summary><see cref="ApplyView"/> once the new page is loaded and laid out.</summary>
        public void RestoreView(PageView view)
        {
            RoutedEventHandler? loaded = null;
            loaded = (_, _) =>
            {
                Loaded -= loaded;
                Dispatcher.BeginInvoke(System.Windows.Threading.DispatcherPriority.Loaded, () => ApplyView(view));
            };
            Loaded += loaded;
        }

        /// <summary>Everything under <paramref name="at"/>, what is inside the rows too.</summary>
        internal static IEnumerable<DependencyObject> Under(DependencyObject at)
        {
            foreach (var child in LogicalTreeHelper.GetChildren(at).OfType<DependencyObject>())
            {
                yield return child;
                foreach (var below in Under(child))
                    yield return below;
            }
        }

        /// <summary>
        /// Puts the rows that follow each group header into one rounded box. Rows, panels of rows
        /// and short captions go in; anything else (an info bar, a table, a summary card) ends the box.
        /// A page's tab is sorted the same way inside.
        /// </summary>
        private void Sectionize() => Sectionize(Body);

        private static void Sectionize(Panel panel)
        {
            var children = panel.Children.Cast<UIElement>().ToList();
            panel.Children.Clear();
            StackPanel? box = null;
            foreach (var child in children)
            {
                if (child is PageTab tab)
                {
                    Sectionize(tab);
                    box = null;
                    panel.Children.Add(tab);
                    continue;
                }
                if (child is TextBlock { Tag: "group" })
                {
                    panel.Children.Add(child);
                    box = new StackPanel { Margin = new Thickness(0, -1, 0, 0) };
                    var frame = Pane(box);
                    // A hidden header hides its whole group (Co-op's groups per mode).
                    frame.SetBinding(VisibilityProperty, new System.Windows.Data.Binding(nameof(Visibility)) { Source = child });
                    panel.Children.Add(frame);
                    continue;
                }
                var fits = child is SettingRow || child is StackPanel || child is WrapPanel ||
                           (child is TextBlock && box != null);
                if (box != null && fits)
                {
                    // A caption in the group, or in a panel of its rows (Co-op's rows per mode).
                    var captions = child is StackPanel rows ? rows.Children.OfType<TextBlock>() : new[] { child }.OfType<TextBlock>();
                    foreach (var caption in captions) caption.Margin = new Thickness(14, 8, 14, 4);
                    if (child is WrapPanel wrap) wrap.Margin = new Thickness(10, 4, 10, 10);
                    box.Children.Add(child);
                }
                else
                {
                    box = null;
                    panel.Children.Add(child);
                }
            }
        }

        // ---------------------------------------------------------------- building blocks

        /// <summary>The rounded glass pane a group's rows sit in.</summary>
        protected static Border Pane(UIElement child)
        {
            var frame = new Border { CornerRadius = new CornerRadius(16), BorderThickness = new Thickness(1), Child = child };
            // Clip to the rounded shape (ClipToBounds is a plain rectangle, which let the
            // first row's divider run across the rounded corners).
            frame.SizeChanged += (_, e) =>
                frame.Clip = new RectangleGeometry(new Rect(0, 0, e.NewSize.Width, e.NewSize.Height), 16, 16);
            frame.SetResourceReference(Border.BackgroundProperty, "GlassPaneBrush");
            frame.SetResourceReference(Border.BorderBrushProperty, "GlassPaneStrokeBrush");
            return frame;
        }

        public static TextBlock Text(string text, string style)
        {
            var block = new TextBlock { Text = text };
            block.SetResourceReference(StyleProperty, style);
            return block;
        }

        protected TextBlock Group(string text, Panel? into = null)
        {
            var header = Text(text, "GroupHeader");
            header.Tag = "group";
            (into ?? Target).Children.Add(header);
            _group = text;
            return header;
        }

        /// <summary>
        /// A folded "Advanced" part of the current group, for settings few players change. Put rows in
        /// with into: the panel this returns. The settings search still finds them and opens it.
        /// </summary>
        protected Panel Advanced(string title = "Advanced", Panel? into = null)
        {
            var section = new AdvancedSection(title == "Advanced" ? L.T("Advanced") : title);
            (into ?? Target).Children.Add(section);
            return section.Rows;
        }

        /// <summary>The first sentence of a long description, for a line under a row (the whole
        /// text goes in its tooltip). Short text is returned as it is.</summary>
        public static string Brief(string text, int max = 90)
        {
            if (text.Length <= max) return text;
            foreach (var end in new[] { ". ", "; ", ": " })
            {
                var at = text.IndexOf(end, StringComparison.Ordinal);
                if (at >= 20 && at < max) return text[..at] + (end == ". " ? "." : "…");
            }
            var cut = text.LastIndexOf(' ', max);
            return (cut > 20 ? text[..cut] : text[..max]).TrimEnd(',', ';', ':', ' ') + "…";
        }

        /// <summary>The last group header, which the rows added after it belong to.</summary>
        private string? _group;

        public static SymbolIcon Icon(SymbolRegular symbol) => new() { Symbol = symbol };

        /// <summary>A setting row. info goes in the ⓘ tooltip; hintBlock is a visible status line, empty until set.</summary>
        public static SettingRow Card(SymbolRegular icon, string title, string? info, object? control, out TextBlock hintBlock, bool wide = false)
        {
            var row = new SettingRow(icon, title, info, control, wide);
            hintBlock = row.Hint;
            return row;
        }

        /// <summary>A small rounded label for a row's title line (SettingRow.TitleLine): a state at a glance.</summary>
        public static Border Badge(string text, bool warning = false)
        {
            var label = new TextBlock { Text = text, FontSize = 11 };
            label.SetResourceReference(TextBlock.ForegroundProperty, warning ? "WarningTextBrush" : "AccentTextFillColorPrimaryBrush");
            var badge = new Border { CornerRadius = new CornerRadius(8), Padding = new Thickness(7, 1, 7, 1), Margin = new Thickness(8, 0, 0, 0),
                                     BorderThickness = new Thickness(1), VerticalAlignment = VerticalAlignment.Center, Child = label };
            badge.SetResourceReference(Border.BorderBrushProperty, warning ? "WarningTextBrush" : "AccentTextFillColorPrimaryBrush");
            return badge;
        }

        public static void SetHint(TextBlock hint, string? text)
        {
            hint.Text = text ?? "";
            hint.Visibility = string.IsNullOrEmpty(text) ? Visibility.Collapsed : Visibility.Visible;
        }

        /// <summary>Puts a setting on the page; the settings search finds every row added here.</summary>
        protected SettingRow Add(SettingRow row, Panel? into = null)
        {
            (into ?? Target).Children.Add(row);
            row.Searchable = true;
            row.Section = _group;
            _searchRows.Add(row);
            return row;
        }

        // ---------------------------------------------------------------- settings search

        /// <summary>Every row put in with Add, in page order: the settings search's index of this
        /// page, built as the page is (no walk through the page's tree at each search).</summary>
        private readonly List<SettingRow> _searchRows = new();

        /// <summary>
        /// This page's settings that can be seen right now: the rows put in with Add, minus those a
        /// choice hides (Custom resolution while a named size is chosen, a cheat's amount while it is
        /// off) and those no longer on the page.
        /// </summary>
        public IEnumerable<SettingRow> SearchRows() =>
            _searchRows.Where(row => row.Searchable && Shown(row));

        private bool Shown(DependencyObject? at)
        {
            for (; at != null && !ReferenceEquals(at, this); at = LogicalTreeHelper.GetParent(at))
                if (at is UIElement { Visibility: not Visibility.Visible } && at is not AdvancedRows && at is not PageTab)
                    return false; // a folded Advanced section or a page's other tab still counts: the search opens it
            return at != null;
        }

        /// <summary>
        /// Scrolls a row of this page to the middle of the view, flashes it and puts the keyboard on
        /// its control, so Space or the arrow keys change it. False when it has no control to focus.
        /// </summary>
        public bool Reveal(SettingRow row)
        {
            for (DependencyObject? at = row; at != null; at = LogicalTreeHelper.GetParent(at))
                if (at is AdvancedSection section) section.IsOpen = true;
                else if (at is PageTab { Visibility: not Visibility.Visible, Open: { } open }) open();
            UpdateLayout();
            if (!row.IsVisible) return false;
            // Focus first: focusing scrolls the control into view, and the centring below comes after it.
            var focused = SettingSearch.Descendants(row).OfType<System.Windows.Controls.Control>()
                .FirstOrDefault(c => c is { Focusable: true, IsTabStop: true, IsEnabled: true, IsVisible: true })?.Focus() == true;
            try
            {
                var top = row.TransformToAncestor(Scroller).Transform(new Point(0, 0)).Y + Scroller.VerticalOffset;
                Scroller.ScrollToVerticalOffset(Math.Max(0, top - Math.Max(0, Scroller.ViewportHeight - row.ActualHeight) / 2));
            }
            catch (InvalidOperationException)
            {
                row.BringIntoView(); // not under this page's scroller after all
            }
            row.Flash();
            return focused;
        }

        public static Button SmallButton(string text, SymbolRegular icon, RoutedEventHandler click, ControlAppearance look = ControlAppearance.Secondary)
        {
            var button = new Button
            {
                Content = text,
                Icon = Icon(icon),
                Appearance = look,
                Margin = new Thickness(6, 0, 0, 0),
                Padding = new Thickness(10, 5, 10, 5),
                VerticalAlignment = VerticalAlignment.Center,
            };
            if (look == ControlAppearance.Secondary)
            {
                // The library's own ButtonBackground is 6% white, which our surfaces never recolour: a row's
                // action button drew see-through. ActionButton* (Charcoal.xaml / Glass.xaml) is a filled dark grey.
                button.SetResourceReference(Control.BackgroundProperty, "ActionButtonBrush");
                button.SetResourceReference(Button.MouseOverBackgroundProperty, "ActionButtonHoverBrush");
                button.SetResourceReference(Button.PressedBackgroundProperty, "ActionButtonPressedBrush");
            }
            button.Click += click;
            return button;
        }

        private static SolidColorBrush Fixed(byte r, byte g, byte b)
        {
            var brush = new SolidColorBrush(Color.FromRgb(r, g, b));
            brush.Freeze();
            return brush;
        }
        private static readonly SolidColorBrush[] GoBrushes = { Fixed(0x2E, 0x7D, 0x32), Fixed(0x38, 0x8E, 0x3C), Fixed(0x1B, 0x5E, 0x20) };
        private static readonly SolidColorBrush[] StopBrushes = { Fixed(0xB3, 0x26, 0x1E), Fixed(0xC6, 0x28, 0x28), Fixed(0x8E, 0x1B, 0x15) };

        /// <summary>A button's colour: green (go), red (stop, e.g. the lobby's Invade), or the plain action grey of
        /// <see cref="SmallButton"/> for null.</summary>
        public static void Tint(Button button, bool? stop)
        {
            if (stop is not { } red)
            {
                button.SetResourceReference(Control.BackgroundProperty, "ActionButtonBrush");
                button.SetResourceReference(Button.MouseOverBackgroundProperty, "ActionButtonHoverBrush");
                button.SetResourceReference(Button.PressedBackgroundProperty, "ActionButtonPressedBrush");
                button.ClearValue(Control.ForegroundProperty);
                return;
            }
            var brushes = red ? StopBrushes : GoBrushes;
            button.Background = brushes[0];
            button.MouseOverBackground = brushes[1];
            button.PressedBackground = brushes[2];
            button.Foreground = Brushes.White;
        }

        /// <summary>Gives a button a tooltip and returns it, for use inline.</summary>
        public static Button Tip(Button button, string tooltip)
        {
            button.ToolTip = tooltip;
            return button;
        }

        public static Button IconButton(SymbolRegular icon, string tooltip, RoutedEventHandler click)
        {
            var button = new Button
            {
                Icon = Icon(icon),
                ToolTip = tooltip,
                Appearance = ControlAppearance.Transparent,
                Padding = new Thickness(6),
                Margin = new Thickness(2, 0, 0, 0),
                VerticalAlignment = VerticalAlignment.Center,
            };
            button.Click += click;
            return button;
        }

        public static StackPanel Row(params UIElement[] children)
        {
            var panel = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
            foreach (var child in children)
                panel.Children.Add(child);
            return panel;
        }

        // ---------------------------------------------------------------- bound rows

        /// <summary>A choice: a drop-down, or with buttons segmented buttons (for a few short options that
        /// change what the page shows, such as the co-op mode). The chosen option's note shows under the row.</summary>
        protected FrameworkElement ComboRow(SymbolRegular icon, string title, string? hint, IReadOnlyList<Choice> choices,
            Func<string> get, Action<string> set, Panel? into = null, double width = 280, Action? changed = null,
            Func<Choice, bool>? enabled = null, bool buttons = false)
        {
            TextBlock note = null!;
            void ShowNote(int index)
            {
                var full = index >= 0 ? choices[index].Note : null;
                var brief = full == null ? null : Brief(full, 110);
                SetHint(note, brief);
                note.ToolTip = brief == full ? null : full;
            }
            void Picked(int index)
            {
                if (_syncing) return;
                set(choices[index].Value);
                ShowNote(index);
                Ws.SaveSoon();
                changed?.Invoke();
            }

            void Sync(int shown, Action<int> select)
            {
                var index = Choices.IndexOf(choices, get());
                if (index == shown) return;  // the line under the row may say something else by now
                select(index);
                ShowNote(index);
            }

            var options = string.Join(" · ", choices.Select(c => c.Label));
            var shortLabels = choices.Sum(c => Segmented.Short(c.Label).Length);
            if (buttons && choices.Count is >= 2 and <= 6 && shortLabels <= 72)
            {
                var segmented = new Segmented(choices, enabled);
                var row = Add(Card(icon, title, hint, segmented, out note, wide: true), into);
                row.Choices = options;
                segmented.Select(Choices.IndexOf(choices, get()), notify: false);
                ShowNote(segmented.SelectedIndex);
                segmented.Changed += Picked;
                _sync.Add(() => Sync(segmented.SelectedIndex, i => segmented.Select(i, notify: false)));
                row.Tag = note;
                return segmented;
            }

            if (!buttons && ChoiceSwitch.For(choices) is { } toggle)
            {
                var row = Add(Card(icon, title, hint, toggle, out note), into);
                row.Choices = options;
                toggle.Select(Choices.IndexOf(choices, get()), notify: false);
                ShowNote(toggle.SelectedIndex);
                toggle.Changed += Picked;
                _sync.Add(() => Sync(toggle.SelectedIndex, i => toggle.Select(i, notify: false)));
                row.Tag = note;
                return toggle;
            }

            var box = new ComboBox { Width = width, VerticalAlignment = VerticalAlignment.Center };
            foreach (var choice in choices)
                box.Items.Add(new ComboBoxItem { Content = choice.Label, Tag = choice.Value });
            ComboSearch.Attach(box);
            var card = Add(Card(icon, title, hint, box, out note), into);
            card.Choices = options;
            box.SelectedIndex = Choices.IndexOf(choices, get());
            ShowNote(box.SelectedIndex);
            box.SelectionChanged += (_, _) => { if (box.SelectedIndex >= 0) Picked(box.SelectedIndex); };
            card.Tag = note;
            _sync.Add(() => Sync(box.SelectedIndex, i => box.SelectedIndex = i));
            return box;
        }

        protected FrameworkElement SettingCombo(SymbolRegular icon, string title, string? hint, IReadOnlyList<Choice> choices,
            string key, Panel? into = null, Action? changed = null, bool buttons = false) =>
            ComboRow(icon, title, hint, choices, () => S.Str(key), v => S.Set(key, v), into, changed: changed, buttons: buttons);

        protected FrameworkElement IniCombo(SymbolRegular icon, string title, string? hint, IReadOnlyList<Choice> choices,
            string key, Panel? into = null, Action? changed = null, Func<Choice, bool>? enabled = null) =>
            ComboRow(icon, title, hint, choices, () => Ini.Get(key), v => Ini.Set(key, v), into, changed: changed, enabled: enabled);

        protected ToggleSwitch ToggleRow(SymbolRegular icon, string title, string? hint, Func<bool> get, Action<bool> set,
            Panel? into = null, Action? changed = null)
        {
            var toggle = new ToggleSwitch { IsChecked = get(), VerticalAlignment = VerticalAlignment.Center };
            toggle.Click += (_, _) =>
            {
                set(toggle.IsChecked == true);
                Ws.SaveSoon();
                changed?.Invoke();
            };
            _sync.Add(() => toggle.IsChecked = get());
            Add(Card(icon, title, hint, toggle, out _), into);
            return toggle;
        }

        protected ToggleSwitch SettingToggle(SymbolRegular icon, string title, string? hint, string key, Panel? into = null, Action? changed = null) =>
            ToggleRow(icon, title, hint, () => S.Bool(key), v => S.Set(key, v), into, changed);

        /// <summary>A bbport.ini switch; <paramref name="on"/> is the engine's default, shown while the key is not in the file yet.</summary>
        protected ToggleSwitch IniToggle(SymbolRegular icon, string title, string? hint, string key, Panel? into = null, Action? changed = null,
            bool on = false) =>
            ToggleRow(icon, title, hint, () => Ini.Get(key, on ? "1" : "0") == "1", v => Ini.Set(key, v ? "1" : "0"), into, changed);

        /// <summary>A slider with a small number box beside it: type a value and press Enter (or click
        /// away) to set it exactly. The value is kept in the slider's range and on its steps; text that
        /// is not a number puts the current value back.</summary>
        protected Slider SliderRow(SymbolRegular icon, string title, string? hint, double min, double max, double step,
            Func<double> get, Action<double> set, string format = "0.00", Panel? into = null, double valueWidth = 44)
        {
            var slider = new Slider
            {
                Minimum = min,
                Maximum = max,
                SmallChange = step,
                LargeChange = step * 4,
                TickFrequency = step,
                IsSnapToTickEnabled = true,
                Width = 240,
                VerticalAlignment = VerticalAlignment.Center,
                Value = Math.Clamp(get(), min, max),
            };
            var culture = System.Globalization.CultureInfo.InvariantCulture;
            var value = new TextBox
            {
                Width = Math.Max(valueWidth + 24, 66),
                MinHeight = 0,
                Padding = new Thickness(6, 3, 6, 3),
                TextAlignment = TextAlignment.Right,
                VerticalAlignment = VerticalAlignment.Center,
                VerticalContentAlignment = VerticalAlignment.Center,
                ClearButtonEnabled = false,
                Margin = new Thickness(10, 0, 0, 0),
            };
            // The range, shown at once when a typed value was outside it (it is then kept at the
            // nearest end, e.g. 0 for an opacity typed as -0.5) instead of changing silently.
            var rangeTip = new System.Windows.Controls.ToolTip
            {
                Content = L.F($"Type a value from {min.ToString(format, culture)} to {max.ToString(format, culture)} and press Enter"),
                PlacementTarget = value,
                Placement = System.Windows.Controls.Primitives.PlacementMode.Bottom,
            };
            value.ToolTip = rangeTip;
            var tipTimer = new System.Windows.Threading.DispatcherTimer { Interval = TimeSpan.FromSeconds(3) };
            tipTimer.Tick += (_, _) => { tipTimer.Stop(); rangeTip.IsOpen = false; };
            value.SetResourceReference(System.Windows.Controls.Control.FontFamilyProperty, "MonoFont");
            void Show() => value.Text = slider.Value.ToString(format, culture);
            void Commit()
            {
                var match = System.Text.RegularExpressions.Regex.Match(value.Text, @"-?(\d+([.,]\d*)?|[.,]\d+)");
                if (!match.Success ||
                    !double.TryParse(match.Value.Replace(',', '.'), System.Globalization.NumberStyles.Float, culture, out var typed))
                {
                    Show(); // not a number: back to the current value
                    return;
                }
                if (typed < min || typed > max)
                {
                    rangeTip.IsOpen = true;
                    tipTimer.Stop();
                    tipTimer.Start();
                }
                typed = Math.Clamp(typed, min, max);
                if (step > 0) typed = Math.Clamp(min + Math.Round((typed - min) / step) * step, min, max);
                typed = Math.Round(typed, 6);
                if (Math.Abs(slider.Value - typed) > 1e-9) slider.Value = typed; // saves through ValueChanged
                Show();
            }
            Show();
            value.KeyDown += (_, e) =>
            {
                if (e.Key == Key.Enter) { Commit(); value.SelectAll(); e.Handled = true; }
                else if (e.Key == Key.Escape) { Show(); value.SelectAll(); e.Handled = true; }
            };
            value.LostKeyboardFocus += (_, _) => Commit();
            value.GotKeyboardFocus += (_, _) => value.SelectAll();
            slider.ValueChanged += (_, _) =>
            {
                Show();
                set(slider.Value);
                Ws.SaveSoon();
            };
            Add(Card(icon, title, hint, Row(slider, value), out _), into);
            return slider;
        }

        /// <summary>A text field row; saves as you type.</summary>
        protected TextBox TextRow(SymbolRegular icon, string title, string? hint, string placeholder,
            Func<string> get, Action<string> set, Panel? into = null, double width = 300)
        {
            var box = new TextBox
            {
                Text = get(),
                PlaceholderText = placeholder,
                PlaceholderEnabled = true,
                Width = width,
                VerticalAlignment = VerticalAlignment.Center,
            };
            _sync.Add(() => { if (box.Text != get()) box.Text = get(); });
            box.TextChanged += (_, _) =>
            {
                if (_syncing) return;
                set(box.Text);
                Ws.SaveSoon();
            };
            Add(Card(icon, title, hint, box, out _), into);
            return box;
        }

        protected static string Fmt(double value) => value.ToString("0.00", System.Globalization.CultureInfo.InvariantCulture);

        protected static double ParseDouble(string text, double fallback) =>
            double.TryParse(text, System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out var v)
                ? v
                : fallback;

        protected static string? PickFolder(string title, string current)
        {
            var dialog = new Microsoft.Win32.OpenFolderDialog { Title = title };
            try
            {
                if (System.IO.Directory.Exists(current))
                    dialog.InitialDirectory = System.IO.Path.GetFullPath(current);
                return dialog.ShowDialog() == true ? dialog.FolderName : null;
            }
            catch (ArgumentException)
            {
                // The shell refused the starting folder (a path it cannot parse): open without it.
                dialog = new Microsoft.Win32.OpenFolderDialog { Title = title };
                return dialog.ShowDialog() == true ? dialog.FolderName : null;
            }
        }
    }
}
