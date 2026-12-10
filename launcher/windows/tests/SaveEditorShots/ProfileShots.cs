using System.IO;
using System.Reflection;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Media.Effects;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;
using Path = System.IO.Path;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Views;
using Wpf.Ui.Controls;
using Button = Wpf.Ui.Controls.Button;
using TextBlock = System.Windows.Controls.TextBlock;
using TextBox = Wpf.Ui.Controls.TextBox;

/// <summary>Mockups for the player's own name moving from the Play page's "Your name" row to a profile spot at the top
/// right (user, 10 Dec 2026; work/renders/profile/README.md). Three options, Classic and Eldritch, drawn off-screen in a
/// copy of the main window's title bar and tab row around the real Play page (with its "Your name" row hidden) and the real
/// friends column (demo friends). Nothing here changes the launcher: every new control lives in this file.
///   A: a profile chip in the title bar, left of Logs; a click opens a small card (name field, status, friend code, Friends).
///   B: the tab row's people button becomes the chip; a click opens the friends column, whose header name edits in place.
///   C: a split chip in the tab row (Battle.net's avatar menu + friends button, as one pill): the name half opens an account
///      menu (name and #tag with a pencil, status, copy friend code), the people half opens the column as today.</summary>
internal static class ProfileShots
{
    private const BindingFlags Private = BindingFlags.Instance | BindingFlags.NonPublic;
    private const int W = 1040, H = 780;
    private const string Name = "Hunter-3fa2";  // the shape of SeamlessSettings.DefaultName(): "Hunter-" + 4 hex digits

    private sealed class RenderHost : IFriendsColumnHost
    {
        public string OwnName => Name;
        public string OwnBuildPrefix => PartyDiscovery.BuildPrefix(Updater.ReleaseVersion());
        public bool SelfHosting => false;
        public string? ModsDoubt(FriendStatus status) => null;
        public void Join(Friend friend, JoinVerdict verdict) { }
        public void Invite(Friend friend) { }
        public void Copy(string text) { }
        public void Close() { }
    }

    private static FriendsService _service = null!;

    internal static void Run(string output)
    {
        Directory.CreateDirectory(output);
        var config = Path.Combine(Path.GetTempPath(), "nw-profile-shots-" + Guid.NewGuid().ToString("N"));
        Environment.SetEnvironmentVariable("BB_LAUNCHER_CONFIG_DIR", config);
        Environment.SetEnvironmentVariable(DemoFriendsTransport.Variable, "1");
        var settings = Workspace.Current.Settings;
        settings.Set("party_stun", "off");
        settings.Set("party_name", Name);
        settings.Set("party_mode", "host");
        settings.Set("party_host_public", "0");
        var shots = 0;
        foreach (var (theme, look) in new[] { ("default", "classic"), ("eldritch", "eldritch") })
        {
            settings.Set("ui_theme", theme);
            settings.Set("ui_theme_colour", "");
            LauncherTheme.Apply(settings, true);
            var shade = LauncherTheme.ShadeColour(settings);
            var eldritch = theme == "eldritch";

            foreach (var mode in new[] { "host", "join" })
            {
                settings.Set("party_mode", mode);
                PartySection(output, $"party-section-{mode}-{look}.png", shade); shots++;
            }
            settings.Set("party_mode", "host");
            foreach (var option in new[] { 'a', 'b', 'c' })
            {
                var (root, _) = Window(option, eldritch, open: false);
                Save(root, W, H, 1, null, Path.Combine(output, $"{option}-window-{look}.png")); shots++;
                var (openRoot, crop) = Window(option, eldritch, open: true);
                Save(openRoot, W, H, 1, null, Path.Combine(output, $"{option}-open-{look}.png")); shots++;
                if (option == 'b') { HeaderCloseUp(output, $"b-closeup-{look}.png", shade); shots++; }
                else { Save(openRoot, W, H, 2, crop, Path.Combine(output, $"{option}-closeup-{look}.png")); shots++; }
                if (option == 'c')
                {
                    var (editRoot, editCrop) = Window(option, eldritch, open: true, edit: true);
                    Save(editRoot, W, H, 2, editCrop, Path.Combine(output, $"c-closeup-editing-{look}.png")); shots++;
                }
            }
        }
        if (Directory.Exists(config)) Directory.Delete(config, true);
        Console.WriteLine("profile renders: " + shots);
    }

    // ---------------------------------------------------------------- the window

    /// <summary>The main window's frame as MainWindow.xaml draws it (title bar, tab row, status bar; same styles), the real
    /// Play page in it. Returns the root and, for an open state, the part of the window a close-up shows.</summary>
    private static (Grid Root, Rect Crop) Window(char option, bool eldritch, bool open, bool edit = false)
    {
        var root = (Grid)XamlReader.Parse(ChromeXaml);
        T Part<T>(string name) => (T)root.FindName(name);
        var back = Part<Grid>("Back");
        if (eldritch) { var art = new EldritchArt(); art.Show(true); back.Children.Add(art); }
        Part<TextBlock>("Version").Text = "v" + Updater.ReleaseVersion();
        Part<Border>("PageHost").Child = PlayContent();
        var overlay = Part<Grid>("Overlay");
        var columnHost = Part<Border>("ColumnHost");
        var titleSlot = Part<ContentControl>("TitleChipSlot");
        var tabSlot = Part<ContentControl>("TabRight");

        _service = Service();
        var online = _service.Friends.Count(f => f.Online);
        var requests = _service.Incoming.Count > 0;
        FrameworkElement chip;
        switch (option)
        {
            case 'a':
                chip = TitleChip();
                titleSlot.Content = chip;
                tabSlot.Content = PeopleButton(online, requests);
                break;
            case 'b':
                chip = TabChip(online, requests, split: false);
                tabSlot.Content = chip;
                break;
            default:
                chip = TabChip(online, requests, split: true);
                tabSlot.Content = chip;
                break;
        }
        Layout(root, W, H);
        var at = Bounds(chip, root);
        Require(at.Right <= W - 2 && at.Left >= 0, $"{option}: the chip is outside the window");
        if (option == 'a') Require(!at.IntersectsWith(Bounds(Part<TextBlock>("Title"), root)), "a: the chip runs into the window title");
        else Require(!at.IntersectsWith(Bounds(Part<Border>("TabStrip"), root)), $"{option}: the chip runs into the tab strip");

        var crop = Rect.Empty;
        if (!open)
        {
            // First start: a one-time hint under the chip says what the name is (and that it was picked for the player).
            var hint = Hint(option == 'a' ? 0 : 1);
            Hang(overlay, hint, at, W);
        }
        else if (option == 'a')
        {
            var card = CardA(online, requests);
            Hang(overlay, card, at, W);
            Layout(root, W, H);
            crop = Union(at, Bounds(card, root), Bounds(Part<StackPanel>("TitleTools"), root));
        }
        else if (option == 'b')
        {
            var column = Column(editing: true);
            columnHost.Child = column;
        }
        else
        {
            var name = (FrameworkElement)((Grid)((Border)chip).Child).Children[0];
            var menu = MenuC(editing: edit);
            var half = Bounds(name, root);
            Hang(overlay, menu, at, W, half.Left + half.Width / 2);
            Layout(root, W, H);
            crop = Union(at, Bounds(menu, root));
        }
        Layout(root, W, H);
        foreach (var card in overlay.Children.OfType<StackPanel>().Select(h => (FrameworkElement)h.Children[1]))
        {
            var b = Bounds(card, root);
            Require(b.Left >= 0 && b.Right <= W + 0.5 && b.Bottom <= H, $"{option}: the open part is outside the window");
        }
        if (!crop.IsEmpty) crop = new Rect(Math.Max(0, crop.Left - 24), Math.Max(0, crop.Top - 8), 0, 0) with
        {
            Width = Math.Min(W, crop.Right + 24) - Math.Max(0, crop.Left - 24),
            Height = Math.Min(H, crop.Bottom + 24) - Math.Max(0, crop.Top - 8),
        };
        return (root, crop);
    }

    /// <summary>The real Play page, sectionized without Loaded (no timers or network), its "Your name" row hidden: the row
    /// moves to the profile in every option.</summary>
    private static UIElement PlayContent()
    {
        var page = new PlayPage(false);
        typeof(LauncherPage).GetMethod("Sectionize", Private)!.Invoke(page, null);
        var content = (UIElement)page.Content; page.Content = null;
        var row = Logical(content).OfType<SettingRow>().FirstOrDefault(r => r.Title == ("Your name"))
                  ?? throw new InvalidOperationException("Play page: the Your name row is missing");
        row.Visibility = Visibility.Collapsed;
        return content;
    }

    private static FriendsService Service()
    {
        var demo = new DemoFriendsTransport(PartyDiscovery.BuildPrefix(Updater.ReleaseVersion()));
        var service = new FriendsService(demo);
        demo.Replay();
        return service;
    }

    /// <summary>The real friends column; in B its header name edits in place (hover: a pencil; click: a text box).</summary>
    private static FriendsColumn Column(bool editing, bool hover = false)
    {
        var column = new FriendsColumn(_service, new RenderHost()) { Height = double.NaN };
        column.Refresh();
        var own = (TextBlock)typeof(FriendsColumn).GetField("_ownName", Private)!.GetValue(column)!;
        var line = (StackPanel)own.Parent;
        var who = (StackPanel)line.Parent;
        if (editing)
        {
            own.Visibility = Visibility.Collapsed;
            line.Children.Add(NameBox(14, 190));
            who.Children.Insert(1, Small("1–16 letters, numbers, _ or -\nEnter saves, Esc cancels", 10.5, "TextFillColorTertiaryBrush", new Thickness(16, 3, 0, 0)));
        }
        else if (hover)
        {
            var pencil = Icon(SymbolRegular.Edit16, 13, "TextFillColorSecondaryBrush");
            pencil.Margin = new Thickness(8, 1, 0, 0);
            line.Children.Add(pencil);
            line.Background = Brush("SidebarItemHoverBrush");
            line.ToolTip = ("Click to change your name");
        }
        return column;
    }

    // ---------------------------------------------------------------- chips

    /// <summary>A round initial with the status dot on its corner (Discord, Xbox).</summary>
    private static FrameworkElement Avatar(double size, string ring = "DialogBackgroundBrush", bool hidden = false)
    {
        var grid = new Grid { Width = size, Height = size, VerticalAlignment = VerticalAlignment.Center };
        var face = new Ellipse(); face.SetResourceReference(Shape.FillProperty, "SegmentSelectedBrush");
        grid.Children.Add(face);
        grid.Children.Add(new TextBlock
        {
            Text = Name[..1].ToUpperInvariant(), FontSize = size * 0.48, FontWeight = FontWeights.SemiBold,
            HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center,
            Foreground = Brush("SegmentSelectedTextBrush"),
        });
        var dotSize = Math.Max(8, size * 0.34);
        var dot = new Ellipse { Width = dotSize, Height = dotSize, StrokeThickness = Math.Max(1.5, size * 0.07),
                                HorizontalAlignment = HorizontalAlignment.Right, VerticalAlignment = VerticalAlignment.Bottom,
                                Margin = new Thickness(0, 0, -1, -1) };
        dot.SetResourceReference(Shape.FillProperty, hidden ? "TextFillColorTertiaryBrush" : "GoodTextBrush");
        dot.SetResourceReference(Shape.StrokeProperty, ring);
        grid.Children.Add(dot);
        return grid;
    }

    /// <summary>A: the chip in the title bar, left of Logs (same height and fill as Logs / Play, a pill so it reads as "me").</summary>
    private static FrameworkElement TitleChip()
    {
        var row = new StackPanel { Orientation = Orientation.Horizontal };
        row.Children.Add(Avatar(20, "TitleButtonBrush"));
        row.Children.Add(new TextBlock { Text = Name, FontSize = 12.5, Margin = new Thickness(6, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center,
                                         MaxWidth = 100, TextTrimming = TextTrimming.CharacterEllipsis, Foreground = Brush("TextFillColorPrimaryBrush") });
        var chevron = Icon(SymbolRegular.ChevronDown16, 10, "TextFillColorTertiaryBrush");
        chevron.Margin = new Thickness(6, 1, 0, 0);
        row.Children.Add(chevron);
        var chip = new Border { Height = 28, CornerRadius = new CornerRadius(14), Padding = new Thickness(4, 0, 9, 0), Margin = new Thickness(0, 0, 6, 0),
                                BorderThickness = new Thickness(1), Child = row, ToolTip = ("Your name and status: click to change") };
        chip.SetResourceReference(Border.BackgroundProperty, "TitleButtonBrush");
        chip.SetResourceReference(Border.BorderBrushProperty, "CardStrokeColorDefaultBrush");
        return chip;
    }

    /// <summary>Today's people button at the right end of the tab row (A keeps it).</summary>
    private static FrameworkElement PeopleButton(int online, bool requests)
    {
        var row = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(10, 0, 10, 0) };
        row.Children.Add(Icon(SymbolRegular.People24, 16, "TextFillColorSecondaryBrush"));
        if (online > 0) row.Children.Add(new TextBlock { Text = online.ToString(), FontSize = 12, Margin = new Thickness(5, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center, Foreground = Brush("TextFillColorPrimaryBrush") });
        if (requests) row.Children.Add(Dot(6, "AccentTextFillColorPrimaryBrush", new Thickness(5, 0, 0, 0)));
        var button = new Border { Height = 32, CornerRadius = new CornerRadius(6), BorderThickness = new Thickness(1), Child = row };
        button.SetResourceReference(Border.BackgroundProperty, "TitleButtonBrush");
        button.SetResourceReference(Border.BorderBrushProperty, "GlassPaneStrokeBrush");
        return button;
    }

    /// <summary>B and C: the chip at the right end of the tab row, where the people button is. B: one button (opens the column).
    /// C: two halves in one pill, the name (account menu) and the people count (the column).</summary>
    private static FrameworkElement TabChip(int online, bool requests, bool split)
    {
        var grid = new Grid();
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        var me = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(4, 0, 10, 0), VerticalAlignment = VerticalAlignment.Center };
        me.Children.Add(Avatar(22, "TitleButtonBrush"));
        me.Children.Add(new TextBlock { Text = Name, FontSize = 12.5, Margin = new Thickness(7, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center,
                                        MaxWidth = 100, TextTrimming = TextTrimming.CharacterEllipsis, Foreground = Brush("TextFillColorPrimaryBrush") });
        if (split)
        {
            var chevron = Icon(SymbolRegular.ChevronDown16, 10, "TextFillColorTertiaryBrush");
            chevron.Margin = new Thickness(6, 1, 0, 0);
            me.Children.Add(chevron);
        }
        var meCell = new Border { Child = me, Background = Brushes.Transparent, CornerRadius = new CornerRadius(15, 0, 0, 15),
                                  ToolTip = split ? ("Your name and status: click to change") : ("Friends (Ctrl+Shift+F)") };
        grid.Children.Add(meCell);
        var divider = new Rectangle { Width = 1, Height = 16, VerticalAlignment = VerticalAlignment.Center };
        divider.SetResourceReference(Shape.FillProperty, "GlassPaneStrokeBrush");
        Grid.SetColumn(divider, 1);
        grid.Children.Add(divider);
        var people = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(10, 0, 11, 0), VerticalAlignment = VerticalAlignment.Center };
        people.Children.Add(Icon(SymbolRegular.People24, 15, "TextFillColorSecondaryBrush"));
        if (online > 0) people.Children.Add(new TextBlock { Text = online.ToString(), FontSize = 12, Margin = new Thickness(5, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center, Foreground = Brush("TextFillColorPrimaryBrush") });
        if (requests) people.Children.Add(Dot(6, "AccentTextFillColorPrimaryBrush", new Thickness(5, 0, 0, 0)));
        var peopleCell = new Border { Child = people, Background = Brushes.Transparent, ToolTip = ("Friends (Ctrl+Shift+F)") };
        Grid.SetColumn(peopleCell, 2);
        grid.Children.Add(peopleCell);
        var chip = new Border { Height = 32, CornerRadius = new CornerRadius(16), BorderThickness = new Thickness(1), Child = grid };
        chip.SetResourceReference(Border.BackgroundProperty, "TitleButtonBrush");
        chip.SetResourceReference(Border.BorderBrushProperty, "GlassPaneStrokeBrush");
        return chip;
    }

    // ---------------------------------------------------------------- the open parts

    /// <summary>A: the card under the title-bar chip. The name is a field (Enter or a click away saves, Esc puts it back),
    /// with today's rules under it; status, My friend code, and Friends (opens the column).</summary>
    private static FrameworkElement CardA(int online, bool requests)
    {
        var stack = new StackPanel();
        var head = new Grid();
        head.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        head.ColumnDefinitions.Add(new ColumnDefinition());
        head.Children.Add(Avatar(40));
        var nameCol = new StackPanel { Margin = new Thickness(12, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center };
        nameCol.Children.Add(Small(("Your name"), 11.5, "TextFillColorTertiaryBrush", new Thickness(0, 0, 0, 3)));
        nameCol.Children.Add(NameBox(14, double.NaN));
        Grid.SetColumn(nameCol, 1);
        head.Children.Add(nameCol);
        stack.Children.Add(head);
        stack.Children.Add(Small("1–16 letters, numbers, _ or -\nEnter saves, Esc cancels", 11, "TextFillColorTertiaryBrush", new Thickness(52, 5, 0, 0)));
        stack.Children.Add(Small(("Friends, the lobby and the name plate above you in game show this name."), 11.5, "TextFillColorSecondaryBrush", new Thickness(0, 12, 0, 0)));

        stack.Children.Add(Small(("Status"), 11.5, "TextFillColorTertiaryBrush", new Thickness(0, 14, 0, 5)));
        var status = new Segmented(new[] { new Choice(("Online"), "online"), new Choice(("Appear offline"), "hidden") });
        status.Select(0, notify: false);
        stack.Children.Add(status);

        stack.Children.Add(Small(("My friend code"), 11.5, "TextFillColorTertiaryBrush", new Thickness(0, 14, 0, 3)));
        stack.Children.Add(CodeLine());

        stack.Children.Add(Rule(new Thickness(-14, 12, -14, 10)));
        stack.Children.Add(FriendsButton(online, requests));
        return Card(stack, 300);
    }

    /// <summary>C: Battle.net's account menu. Header: the name with a pencil (a click edits it in place) and the #tag friends
    /// see beside it; then the status as menu items with their dots, Copy my friend code, and Friends.</summary>
    private static FrameworkElement MenuC(bool editing)
    {
        var stack = new StackPanel { Margin = new Thickness(0, 2, 0, 2) };
        var head = new Grid { Margin = new Thickness(12, 8, 12, 10) };
        head.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        head.ColumnDefinitions.Add(new ColumnDefinition());
        head.Children.Add(Avatar(40));
        var nameCol = new StackPanel { Margin = new Thickness(12, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center };
        if (editing)
        {
            nameCol.Children.Add(NameBox(14, double.NaN));
            nameCol.Children.Add(Small("1–16 letters, numbers, _ or -\nEnter saves, Esc cancels", 10.5, "TextFillColorTertiaryBrush", new Thickness(0, 4, 0, 0)));
        }
        else
        {
            var line = new StackPanel { Orientation = Orientation.Horizontal, Background = Brush("SidebarItemHoverBrush") };
            line.Children.Add(new TextBlock { Text = Name, FontSize = 15, FontWeight = FontWeights.SemiBold, Foreground = Brush("TextFillColorPrimaryBrush"), Margin = new Thickness(2, 0, 0, 0) });
            var pencil = Icon(SymbolRegular.Edit16, 13, "TextFillColorSecondaryBrush");
            pencil.Margin = new Thickness(8, 2, 4, 0);
            line.Children.Add(pencil);
            line.HorizontalAlignment = HorizontalAlignment.Left;
            nameCol.Children.Add(line);
            var tag = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(2, 3, 0, 0) };
            var mono = Small("#" + Tail(_service.OwnCode), 11.5, "TextFillColorSecondaryBrush", new Thickness(0));
            mono.SetResourceReference(TextBlock.FontFamilyProperty, "MonoFont");
            tag.Children.Add(mono);
            tag.Children.Add(Small("  " + ("how friends see you"), 11, "TextFillColorTertiaryBrush", new Thickness(0)));
            nameCol.Children.Add(tag);
        }
        Grid.SetColumn(nameCol, 1);
        head.Children.Add(nameCol);
        stack.Children.Add(head);
        stack.Children.Add(Small(("Friends, the lobby and the name plate above you in game show this name."), 11, "TextFillColorTertiaryBrush", new Thickness(12, 0, 12, 8)));
        stack.Children.Add(Rule(new Thickness(0, 0, 0, 4)));
        stack.Children.Add(MenuItem(Dot(9, "GoodTextBrush", new Thickness(0)), ("Online"), null, check: true));
        stack.Children.Add(MenuItem(Dot(9, "TextFillColorTertiaryBrush", new Thickness(0)), ("Appear offline"), null, check: false));
        stack.Children.Add(Rule(new Thickness(0, 4, 0, 4)));
        stack.Children.Add(MenuItem(Icon(SymbolRegular.Copy16, 14, "TextFillColorSecondaryBrush"), ("Copy my friend code"), Tail(_service.OwnCode, 9), check: false, mono: true));
        var online = _service.Friends.Count(f => f.Online);
        stack.Children.Add(MenuItem(Icon(SymbolRegular.People16, 14, "TextFillColorSecondaryBrush"), ("Friends"), $"{online} online   Ctrl+Shift+F", check: false));
        return Card(stack, 290, new Thickness(4, 6, 4, 6));
    }

    private static FrameworkElement MenuItem(FrameworkElement lead, string label, string? right, bool check, bool mono = false)
    {
        var grid = new Grid();
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(22) });
        grid.ColumnDefinitions.Add(new ColumnDefinition());
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        lead.HorizontalAlignment = HorizontalAlignment.Left;
        lead.VerticalAlignment = VerticalAlignment.Center;
        grid.Children.Add(lead);
        var text = Small(label, 12.5, "TextFillColorPrimaryBrush", new Thickness(6, 0, 0, 0));
        text.VerticalAlignment = VerticalAlignment.Center;
        Grid.SetColumn(text, 1);
        grid.Children.Add(text);
        if (check || right != null)
        {
            FrameworkElement tail = check ? Icon(SymbolRegular.Checkmark16, 13, "AccentTextFillColorPrimaryBrush")
                                          : Small(right!, 11, "TextFillColorTertiaryBrush", new Thickness(0));
            if (mono) tail.SetResourceReference(TextBlock.FontFamilyProperty, "MonoFont");
            tail.VerticalAlignment = VerticalAlignment.Center;
            Grid.SetColumn(tail, 2);
            grid.Children.Add(tail);
        }
        return new Border { Child = grid, Padding = new Thickness(10, 7, 10, 7), CornerRadius = new CornerRadius(5) };
    }

    private static FrameworkElement CodeLine()
    {
        var grid = new Grid();
        grid.ColumnDefinitions.Add(new ColumnDefinition());
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        var code = Small(_service.OwnCode, 12.5, "TextFillColorPrimaryBrush", new Thickness(0));
        code.SetResourceReference(TextBlock.FontFamilyProperty, "MonoFont");
        code.VerticalAlignment = VerticalAlignment.Center;
        grid.Children.Add(code);
        var copy = new Button { Icon = new SymbolIcon { Symbol = SymbolRegular.Copy16 }, Appearance = ControlAppearance.Transparent,
                                Padding = new Thickness(6), ToolTip = ("Copy") };
        Grid.SetColumn(copy, 1);
        grid.Children.Add(copy);
        return grid;
    }

    private static FrameworkElement FriendsButton(int online, bool requests)
    {
        var grid = new Grid();
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        grid.ColumnDefinitions.Add(new ColumnDefinition());
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        grid.Children.Add(Icon(SymbolRegular.People24, 16, "TextFillColorSecondaryBrush"));
        var label = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(8, 0, 0, 0) };
        label.Children.Add(Small(("Friends"), 12.5, "TextFillColorPrimaryBrush", new Thickness(0)));
        label.Children.Add(Small($"  {online} online", 12, "TextFillColorSecondaryBrush", new Thickness(0)));
        if (requests) label.Children.Add(Small("  ·  1 request", 12, "AccentTextFillColorPrimaryBrush", new Thickness(0)));
        Grid.SetColumn(label, 1);
        grid.Children.Add(label);
        var keys = Small("Ctrl+Shift+F", 11, "TextFillColorTertiaryBrush", new Thickness(0));
        keys.VerticalAlignment = VerticalAlignment.Center;
        Grid.SetColumn(keys, 2);
        grid.Children.Add(keys);
        return new Button { Content = grid, HorizontalAlignment = HorizontalAlignment.Stretch, HorizontalContentAlignment = HorizontalAlignment.Stretch,
                            Padding = new Thickness(10, 7, 10, 7) };
    }

    /// <summary>The first-start hint under the chip, shown once (then the tooltip keeps the same words).</summary>
    private static FrameworkElement Hint(int variant)
    {
        var stack = new StackPanel();
        stack.Children.Add(Small(("Your co-op name"), 13, "TextFillColorPrimaryBrush", new Thickness(0, 0, 0, 4), FontWeights.SemiBold));
        stack.Children.Add(Small(($"{Name} was picked for you. Friends, the lobby and the name plate above you in game show it. Click it to pick your own."),
                                 12, "TextFillColorSecondaryBrush", new Thickness(0)));
        var ok = new Button { Content = ("Got it"), Appearance = ControlAppearance.Primary, HorizontalAlignment = HorizontalAlignment.Right,
                              Padding = new Thickness(14, 4, 14, 4), Margin = new Thickness(0, 10, 0, 0) };
        stack.Children.Add(ok);
        var card = Card(stack, 270, accent: true);
        card.Tag = "accent";
        return card;
    }

    /// <summary>A pop-up card in the dialog brushes, with a soft shadow.</summary>
    private static Border Card(UIElement child, double width, Thickness? padding = null, bool accent = false)
    {
        var card = new Border
        {
            Width = width, CornerRadius = new CornerRadius(8), BorderThickness = new Thickness(1), Padding = padding ?? new Thickness(14), Child = child,
            Effect = new DropShadowEffect { BlurRadius = 18, ShadowDepth = 4, Opacity = 0.45, Color = Colors.Black },
        };
        card.SetResourceReference(Border.BackgroundProperty, "DialogBackgroundBrush");
        card.SetResourceReference(Border.BorderBrushProperty, accent ? "AccentTextFillColorPrimaryBrush" : "DialogStrokeBrush");
        return card;
    }

    /// <summary>Hangs a card under an anchor, right edges in line, with a small arrow under arrowX (default: the anchor's middle).</summary>
    private static void Hang(Grid overlay, FrameworkElement card, Rect anchor, double width, double? arrowX = null)
    {
        var holder = new StackPanel { VerticalAlignment = VerticalAlignment.Top, HorizontalAlignment = HorizontalAlignment.Right,
                                      Margin = new Thickness(0, anchor.Bottom + 4, width - anchor.Right, 0) };
        var arrow = new System.Windows.Shapes.Path { Data = Geometry.Parse("M0,7 L7,0 L14,7"), Width = 14, Height = 7, HorizontalAlignment = HorizontalAlignment.Right };
        arrow.SetResourceReference(Shape.FillProperty, "DialogBackgroundBrush");
        arrow.SetResourceReference(Shape.StrokeProperty, card is Border { Tag: "accent" } ? "AccentTextFillColorPrimaryBrush" : "DialogStrokeBrush");
        arrow.Margin = new Thickness(0, 0, Math.Max(10, anchor.Right - (arrowX ?? anchor.Left + anchor.Width / 2) - 7), -1);
        card.HorizontalAlignment = HorizontalAlignment.Right;
        holder.Children.Add(arrow);
        holder.Children.Add(card);
        overlay.Children.Add(holder);
    }

    // ---------------------------------------------------------------- close-ups

    /// <summary>B: the column's header at 2x, three states: as it is, on hover (a pencil), after a click (a field).</summary>
    private static void HeaderCloseUp(string output, string name, Color shade)
    {
        var stack = new StackPanel { Margin = new Thickness(12) };
        foreach (var (label, editing, hover) in new[] { ("Closed", false, false), ("Hover: a pencil", false, true), ("Click: edit in place", true, false) })
        {
            stack.Children.Add(Small(label, 11, "TextFillColorTertiaryBrush", new Thickness(2, 8, 0, 4)));
            var column = Column(editing, hover);
            stack.Children.Add(new Border { Child = column, Height = 128, ClipToBounds = true, Width = FriendsColumn.ColumnWidth });
        }
        var root = new Border { Child = stack, Background = new SolidColorBrush(shade) };
        root.SetResourceReference(TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
        root.SetResourceReference(TextElement.FontFamilyProperty, "UiFont");
        root.Measure(new Size(FriendsColumn.ColumnWidth + 24, double.PositiveInfinity));
        var h = (int)Math.Ceiling(root.DesiredSize.Height);
        Save(root, (int)FriendsColumn.ColumnWidth + 24, h, 2, null, Path.Combine(output, name));
    }

    /// <summary>The Play page's Party section (Host or Join) without the "Your name" row, as all three options leave it.</summary>
    private static void PartySection(string output, string name, Color shade)
    {
        var content = PlayContent();
        var root = new Border { Child = content, Width = 820, Background = new SolidColorBrush(shade) };
        root.SetResourceReference(TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
        root.SetResourceReference(TextElement.FontFamilyProperty, "UiFont");
        root.Measure(new Size(820, double.PositiveInfinity));
        var height = (int)Math.Ceiling(Math.Min(root.DesiredSize.Height, 4000));
        Layout(root, 820, height);
        var group = Logical(content).OfType<TextBlock>().FirstOrDefault(t => t.Text == "Party" && t.ActualHeight > 0)
                    ?? throw new InvalidOperationException("Play page: no Party group");
        var top = Bounds(group, root).Top - 12;
        var crop = new Rect(0, Math.Max(0, top), 820, Math.Min(330, height - top));
        Save(root, 820, height, 1, crop, Path.Combine(output, name));
    }

    // ---------------------------------------------------------------- small parts

    private static TextBox NameBox(double size, double width)
    {
        var box = new TextBox { Text = Name, MaxLength = 16, FontSize = size, Width = width, ClearButtonEnabled = false, HorizontalAlignment = HorizontalAlignment.Stretch };
        box.SetResourceReference(Control.BorderBrushProperty, "AccentTextFillColorPrimaryBrush");
        box.BorderThickness = new Thickness(0, 0, 0, 2);
        return box;
    }

    private static TextBlock Small(string text, double size, string brush, Thickness margin, FontWeight? weight = null) => new()
    {
        Text = text, FontSize = size, Margin = margin, TextWrapping = TextWrapping.Wrap, FontWeight = weight ?? FontWeights.Normal,
        Foreground = Brush(brush),
    };

    private static SymbolIcon Icon(SymbolRegular symbol, double size, string brush) =>
        new() { Symbol = symbol, FontSize = size, VerticalAlignment = VerticalAlignment.Center, Foreground = Brush(brush) };

    private static Ellipse Dot(double size, string brush, Thickness margin)
    {
        var dot = new Ellipse { Width = size, Height = size, Margin = margin, VerticalAlignment = VerticalAlignment.Center };
        dot.SetResourceReference(Shape.FillProperty, brush);
        return dot;
    }

    private static Rectangle Rule(Thickness margin)
    {
        var line = new Rectangle { Height = 1, Margin = margin };
        line.SetResourceReference(Shape.FillProperty, "DialogStrokeBrush");
        return line;
    }

    private static Brush Brush(string key) => (Brush)Application.Current.FindResource(key);

    private static string Tail(string code, int n = 4) => code.Length >= n ? code[^n..] : code;

    private static Rect Bounds(FrameworkElement e, Visual root) => e.TransformToAncestor(root).TransformBounds(new Rect(e.RenderSize));

    private static Rect Union(params Rect[] rects) { var r = rects[0]; foreach (var x in rects.Skip(1)) r.Union(x); return r; }

    private static void Require(bool ok, string what) { if (!ok) throw new InvalidOperationException("Profile render: " + what); }

    private static void Layout(FrameworkElement root, int width, int height)
    {
        root.Width = width; root.Height = height;
        root.Measure(new Size(width, height)); root.Arrange(new Rect(0, 0, width, height)); root.UpdateLayout();
    }

    private static void Save(FrameworkElement root, int width, int height, double scale, Rect? crop, string file)
    {
        Layout(root, width, height);
        var bitmap = new RenderTargetBitmap((int)(width * scale), (int)(height * scale), 96 * scale, 96 * scale, PixelFormats.Pbgra32);
        bitmap.Render(root);
        BitmapSource picture = bitmap;
        if (crop is { IsEmpty: false } c)
            picture = new CroppedBitmap(bitmap, new Int32Rect((int)(c.X * scale), (int)(c.Y * scale),
                                                              (int)Math.Min(c.Width * scale, bitmap.PixelWidth - c.X * scale),
                                                              (int)Math.Min(c.Height * scale, bitmap.PixelHeight - c.Y * scale)));
        var png = new PngBitmapEncoder();
        png.Frames.Add(BitmapFrame.Create(picture));
        using var stream = File.Create(file);
        png.Save(stream);
    }

    private static IEnumerable<DependencyObject> Logical(DependencyObject root)
    {
        foreach (var child in LogicalTreeHelper.GetChildren(root).OfType<DependencyObject>())
        {
            yield return child;
            foreach (var deeper in Logical(child)) yield return deeper;
        }
    }

    /// <summary>MainWindow.xaml's frame (title bar, tab row, status bar) with the same styles; handlers, the search results
    /// and the activity log left out. Slots: TitleChipSlot (left of Logs), TabRight (the people button's place), PageHost,
    /// ColumnHost (the friends column) and Overlay (pop-ups).</summary>
    private const string ChromeXaml = """
<Grid xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation"
      xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml"
      xmlns:ui="http://schemas.lepo.co/wpfui/2022/xaml"
      UseLayoutRounding="True" SnapsToDevicePixels="True" TextElement.FontFamily="{DynamicResource UiFont}"
      TextOptions.TextFormattingMode="Display" TextElement.Foreground="{DynamicResource TextFillColorPrimaryBrush}">
    <Grid.Resources>
        <Style x:Key="CaptionButton" TargetType="Button">
            <Setter Property="Width" Value="46" />
            <Setter Property="Foreground" Value="{DynamicResource TextFillColorPrimaryBrush}" />
            <Setter Property="Background" Value="Transparent" />
            <Setter Property="Template">
                <Setter.Value>
                    <ControlTemplate TargetType="Button">
                        <Border Background="{TemplateBinding Background}">
                            <Path Data="{Binding Tag, RelativeSource={RelativeSource TemplatedParent}}"
                                  Stroke="{TemplateBinding Foreground}" StrokeThickness="1" Stretch="None"
                                  HorizontalAlignment="Center" VerticalAlignment="Center" SnapsToDevicePixels="True" />
                        </Border>
                    </ControlTemplate>
                </Setter.Value>
            </Setter>
        </Style>
        <Style x:Key="TitleIcon" TargetType="Button">
            <Setter Property="Height" Value="28" />
            <Setter Property="MinWidth" Value="32" />
            <Setter Property="Background" Value="{DynamicResource TitleButtonBrush}" />
            <Setter Property="BorderBrush" Value="Transparent" />
            <Setter Property="BorderThickness" Value="0" />
            <Setter Property="Foreground" Value="{DynamicResource TextFillColorSecondaryBrush}" />
            <Setter Property="Template">
                <Setter.Value>
                    <ControlTemplate TargetType="Button">
                        <Border Background="{TemplateBinding Background}" BorderBrush="{TemplateBinding BorderBrush}"
                                BorderThickness="{TemplateBinding BorderThickness}" CornerRadius="6">
                            <ContentPresenter Margin="10,0" HorizontalAlignment="Center" VerticalAlignment="Center" />
                        </Border>
                    </ControlTemplate>
                </Setter.Value>
            </Setter>
        </Style>
        <Style x:Key="TabItem" TargetType="RadioButton">
            <Setter Property="GroupName" Value="Pages" />
            <Setter Property="FontSize" Value="12.5" />
            <Setter Property="Foreground" Value="{DynamicResource TextFillColorSecondaryBrush}" />
            <Setter Property="Template">
                <Setter.Value>
                    <ControlTemplate TargetType="RadioButton">
                        <Border x:Name="Bg" Background="Transparent" CornerRadius="16" Padding="18,6" MinWidth="80">
                            <Grid>
                                <TextBlock Text="{Binding Content, RelativeSource={RelativeSource TemplatedParent}}"
                                           FontWeight="SemiBold" Visibility="Hidden" HorizontalAlignment="Center" />
                                <ContentPresenter HorizontalAlignment="Center" VerticalAlignment="Center" />
                            </Grid>
                        </Border>
                        <ControlTemplate.Triggers>
                            <Trigger Property="IsChecked" Value="True">
                                <Setter TargetName="Bg" Property="Background" Value="{DynamicResource SegmentSelectedBrush}" />
                                <Setter Property="Foreground" Value="{DynamicResource SegmentSelectedTextBrush}" />
                                <Setter Property="FontWeight" Value="SemiBold" />
                            </Trigger>
                        </ControlTemplate.Triggers>
                    </ControlTemplate>
                </Setter.Value>
            </Setter>
        </Style>
    </Grid.Resources>
    <Grid.RowDefinitions>
        <RowDefinition Height="40" />
        <RowDefinition Height="*" />
        <RowDefinition Height="Auto" />
    </Grid.RowDefinitions>

    <Grid x:Name="Back" Grid.RowSpan="3" Background="{DynamicResource WindowBaseBrush}" ClipToBounds="True" />

    <Border Grid.Row="0" BorderBrush="{DynamicResource CardStrokeColorDefaultBrush}" BorderThickness="0,0,0,1">
        <Grid>
            <StackPanel Orientation="Horizontal" HorizontalAlignment="Right" Margin="0,0,0,1">
                <Button Style="{StaticResource CaptionButton}" Tag="M 0,0.5 L 10,0.5" />
                <Button Style="{StaticResource CaptionButton}" Tag="M 0.5,0.5 L 9.5,0.5 L 9.5,9.5 L 0.5,9.5 Z" />
                <Button Style="{StaticResource CaptionButton}" Tag="M 0,0 L 10,10 M 10,0 L 0,10" />
            </StackPanel>
            <Border HorizontalAlignment="Left" VerticalAlignment="Center" Width="220" Height="28" Margin="12,0,0,0" CornerRadius="14"
                    Background="{DynamicResource PillTrackBrush}" BorderBrush="{DynamicResource CardStrokeColorDefaultBrush}" BorderThickness="1">
                <Grid Margin="10,0,9,0">
                    <Grid.ColumnDefinitions>
                        <ColumnDefinition Width="Auto" />
                        <ColumnDefinition Width="*" />
                        <ColumnDefinition Width="Auto" />
                    </Grid.ColumnDefinitions>
                    <ui:SymbolIcon Symbol="Search24" FontSize="13" Margin="0,0,6,0" VerticalAlignment="Center"
                                   Foreground="{DynamicResource TextFillColorTertiaryBrush}" />
                    <TextBlock Grid.Column="1" Text="Search settings" FontSize="13" VerticalAlignment="Center" Foreground="{DynamicResource TextFillColorTertiaryBrush}" />
                    <TextBlock Grid.Column="2" Text="Ctrl+F" FontSize="11" VerticalAlignment="Center" Foreground="{DynamicResource TextFillColorTertiaryBrush}" />
                </Grid>
            </Border>
            <TextBlock x:Name="Title" HorizontalAlignment="Center" VerticalAlignment="Center" FontSize="14"
                       Text="Nightwatch Co-op" FontWeight="SemiBold" Foreground="{DynamicResource TextFillColorPrimaryBrush}" />
            <StackPanel x:Name="TitleTools" Orientation="Horizontal" HorizontalAlignment="Right" VerticalAlignment="Center" Margin="0,0,148,0">
                <ContentControl x:Name="TitleChipSlot" VerticalAlignment="Center" />
                <Button Style="{StaticResource TitleIcon}" Margin="0,0,6,0">
                    <StackPanel Orientation="Horizontal">
                        <ui:SymbolIcon Symbol="DocumentCopy24" FontSize="15" Margin="0,0,5,0" Foreground="{DynamicResource TextFillColorSecondaryBrush}" />
                        <TextBlock Text="Logs" FontSize="12.5" VerticalAlignment="Center" Foreground="{DynamicResource TextFillColorPrimaryBrush}" />
                    </StackPanel>
                </Button>
                <Button Style="{StaticResource TitleIcon}" Margin="0,0,6,0" Background="{DynamicResource TitlePlayBrush}"
                        BorderBrush="{DynamicResource CardStrokeColorDefaultBrush}" BorderThickness="1">
                    <StackPanel Orientation="Horizontal">
                        <ui:SymbolIcon Symbol="Play24" FontSize="15" Margin="0,0,5,0" Foreground="{DynamicResource AccentTextFillColorPrimaryBrush}" />
                        <TextBlock Text="Play" FontSize="12.5" VerticalAlignment="Center" Foreground="{DynamicResource TextFillColorPrimaryBrush}" />
                    </StackPanel>
                </Button>
                <Button Style="{StaticResource TitleIcon}">
                    <ui:SymbolIcon Symbol="Pulse24" FontSize="16" Foreground="{DynamicResource TextFillColorSecondaryBrush}" />
                </Button>
            </StackPanel>
        </Grid>
    </Border>

    <Grid Grid.Row="1" Background="{DynamicResource ContentAreaBrush}">
        <Grid.RowDefinitions>
            <RowDefinition Height="Auto" />
            <RowDefinition Height="*" />
        </Grid.RowDefinitions>
        <Border x:Name="TabStrip" HorizontalAlignment="Center" Margin="0,12,0,4" Padding="4" CornerRadius="20"
                Background="{DynamicResource PillTrackBrush}" BorderBrush="{DynamicResource GlassPaneStrokeBrush}" BorderThickness="1">
            <StackPanel Orientation="Horizontal">
                <RadioButton Style="{StaticResource TabItem}" Content="Play" IsChecked="True" />
                <RadioButton Style="{StaticResource TabItem}" Content="Display" />
                <RadioButton Style="{StaticResource TabItem}" Content="Graphics" />
                <RadioButton Style="{StaticResource TabItem}" Content="Controls" />
                <RadioButton Style="{StaticResource TabItem}" Content="Workshop" />
                <RadioButton Style="{StaticResource TabItem}" Content="Launcher" />
                <RadioButton Style="{StaticResource TabItem}" Content="More" />
            </StackPanel>
        </Border>
        <ContentControl x:Name="TabRight" HorizontalAlignment="Right" VerticalAlignment="Center" Margin="0,12,14,4" />
        <Border x:Name="PageHost" Grid.Row="1" ClipToBounds="True" />
    </Grid>

    <Border Grid.Row="2" Height="24" BorderBrush="{DynamicResource CardStrokeColorDefaultBrush}" BorderThickness="0,1,0,0">
        <Grid Margin="12,0">
            <StackPanel Orientation="Horizontal" VerticalAlignment="Center">
                <Ellipse Width="5" Height="5" Fill="{DynamicResource StatusDotIdleBrush}" VerticalAlignment="Center" />
                <TextBlock Text="Ready" FontSize="10.5" Margin="8,0,0,0" VerticalAlignment="Center" Foreground="{DynamicResource TextFillColorSecondaryBrush}" />
            </StackPanel>
            <TextBlock x:Name="Version" HorizontalAlignment="Right" FontSize="10.5" VerticalAlignment="Center" FontFamily="{DynamicResource MonoFont}"
                       Foreground="{DynamicResource TextFillColorTertiaryBrush}" />
        </Grid>
    </Border>

    <Border x:Name="ColumnHost" Grid.Row="1" HorizontalAlignment="Right" Panel.ZIndex="8" />
    <Grid x:Name="Overlay" Grid.RowSpan="3" Panel.ZIndex="9" />
</Grid>
""";
}
