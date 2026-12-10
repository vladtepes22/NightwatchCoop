using System.IO;
using System.Reflection;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;
using BloodborneLauncher.Core;
using BloodborneLauncher.Views;
using Wpf.Ui.Controls;
using TextBlock = System.Windows.Controls.TextBlock;
using ComboBox = System.Windows.Controls.ComboBox;
using ComboBoxItem = System.Windows.Controls.ComboBoxItem;
using PasswordBox = Wpf.Ui.Controls.PasswordBox;
using Image = System.Windows.Controls.Image;

/// <summary>MOCKUP ONLY (user, 10 Dec 2026; work/renders/who-joins/README.md): one "Who can join" choice in place of the
/// Host tab's Password / "Show my party in the lobby browser" / "Friends can see and join my party" / "Allow invasions".
/// The real PlayPage is built, then its host rows are swapped in the render only: A a three-way segmented selector,
/// B PS5-style choice cards with invasions inside Public, C a Steam-style drop-down with descriptions. Nothing is saved.</summary>
internal static class WhoJoinsShots
{
    private const BindingFlags Private = BindingFlags.Instance | BindingFlags.NonPublic;
    private const int Width = 820;

    private static readonly string[] Keys = { "invite", "friends", "public" };
    private static readonly string[] Labels = { "Invite only", "Friends", "Public" };
    private static readonly SymbolRegular[] Icons = { SymbolRegular.Mail24, SymbolRegular.PeopleCommunity24, SymbolRegular.Globe24 };
    private static readonly string[] Notes =
    {
        "Only players you invite or give the party code. Friends see that you host, without Join.",
        "Your friends can also join from the friends list. Not listed in the lobby browser.",
        "Also listed in the lobby browser for everyone.",
    };
    private const string IpNote = "As on PS4, players who join from the lobby see your IP address.";
    private const string PasswordNote = "Asked of anyone who joins with a typed code or from the lobby browser. Players you invite skip it, and so do your friends under Friends or Public.";

    internal static void Run(string output)
    {
        Directory.CreateDirectory(output);
        Environment.SetEnvironmentVariable("BB_FRIENDS_DEMO", "1");  // so the friends rows exist (and get replaced)
        var config = System.IO.Path.Combine(System.IO.Path.GetTempPath(), "nw-who-joins-" + Guid.NewGuid().ToString("N"));
        Environment.SetEnvironmentVariable("BB_LAUNCHER_CONFIG_DIR", config);
        var settings = Workspace.Current.Settings;
        settings.Set("party_stun", "off");
        settings.Set("party_name", "Example");
        settings.Set("party_mode", "host");
        settings.Set(HostTypes.TypeKey, HostTypes.Online);
        settings.Set(HostTypes.RouteKey, "0");
        settings.Set(HostTypes.WhyKey, HostTypes.WhyPlayer);
        var count = 0;
        var defaults = new Dictionary<string, BitmapSource>();
        foreach (var (theme, look) in new[] { ("default", "classic"), ("eldritch", "eldritch") })
        {
            settings.Set("ui_theme", theme);
            settings.Set("ui_theme_colour", "");
            LauncherTheme.Apply(settings, true);
            var shade = LauncherTheme.ShadeColour(settings);
            Save(Render(Build(null, 0), shade, page: false), System.IO.Path.Combine(output, $"today-{look}.png")); count++;
            foreach (var option in new[] { 'a', 'b', 'c' })
            {
                Save(Render(Build(option, 1), shade, page: true), System.IO.Path.Combine(output, $"{option}-{look}-page.png")); count++;
                for (var pick = 0; pick < 3; pick++)
                {
                    if (look == "eldritch" && pick != 2) continue;  // Eldritch: the Public close-up only (the page shows Friends)
                    var shot = Render(Build(option, pick), shade, page: false);
                    Save(shot, System.IO.Path.Combine(output, $"{option}-{look}-{Keys[pick]}.png")); count++;
                    if (look == "classic" && option != 'c') defaults[$"{option}{pick}"] = shot;
                }
                if (option == 'c' && look == "classic")
                {
                    Save(Render(Build('c', 1), shade, page: false, open: true), System.IO.Path.Combine(output, "c-classic-open.png")); count++;
                }
            }
            if (look == "classic")
                foreach (var option in new[] { 'a', 'b' })
                {
                    Save(SideBySide(defaults[$"{option}1"], defaults[$"{option}2"], shade,
                        "Default 1: Friends (review: friends + code; Public is a choice)",
                        "Default 2: Public (9 Dec decision: Internet parties listed, no opt-in)"),
                        System.IO.Path.Combine(output, $"defaults-{option}.png"));
                    count++;
                }
        }
        if (Directory.Exists(config)) Directory.Delete(config, true);
        Console.WriteLine($"who-joins renders: {count}");
    }

    private sealed record Built(PlayPage Page, FrameworkElement First, FrameworkElement Last, FrameworkElement? Combo);

    /// <summary>The real page; with an option, its "who can join" rows swapped for the mock with choice <paramref name="pick"/>.</summary>
    private static Built Build(char? option, int pick)
    {
        var page = new PlayPage(false) { PreviewVpn = (true, false) };
        foreach (var name in new[] { "ShowMode", "UpdateInvite", "UpdateVpn" })
            typeof(PlayPage).GetMethod(name, Private)!.Invoke(page, null);
        var all = Logical((DependencyObject)page.Content).OfType<SettingRow>().ToList();
        SettingRow Row(string title) => all.First(r => r.Title == title);
        var partyType = Row("Party type");
        var password = Row("Password (optional)");
        var host = (Panel)password.Parent;
        // The grids that hold today's two-column rows, in host order.
        Grid GridOf(SettingRow row) { DependencyObject p = row; while (p is not Grid g || g.Parent != host) p = LogicalTreeHelper.GetParent(p); return (Grid)p; }
        var options = GridOf(Row("Player limit"));
        var invade = GridOf(Row("Allow invasions"));
        var friends = GridOf(Row("Friends can see and join my party"));
        if (option == null)
            return new Built(page, partyType, friends, null);

        var limit = Detach(Row("Player limit"));
        var mods = Detach(Row("Mods"));
        var invasions = Detach(Row("Allow invasions"));
        var maxInvaders = Detach(Row("Max invaders"));
        var renew = Detach(friends.Children.OfType<Panel>().SelectMany(p => p.Children.OfType<SettingRow>()).First(r => r.Title == "Party code"));
        var at = host.Children.IndexOf(password);
        foreach (var gone in new UIElement[] { password, options, invade, friends }) host.Children.Remove(gone);

        var isPublic = pick == 2;
        var parts = new List<UIElement>();
        FrameworkElement? combo = null;
        switch (option)
        {
            case 'a':
                parts.Add(SegmentedRow(pick));
                parts.Add(PasswordRow());
                parts.Add(Pair(limit, mods));
                Invasions(invasions, maxInvaders, isPublic);
                parts.Add(Pair(invasions, maxInvaders));
                parts.Add(renew);
                break;
            case 'b':
                parts.Add(CardsRow(pick));
                parts.Add(PasswordRow());
                parts.Add(Pair(limit, mods));
                parts.Add(renew);
                break;
            default:
                var (who, box) = DropRow(pick);
                combo = box;
                parts.Add(PasswordRow());
                parts.Add(Pair(limit, who));
                Invasions(invasions, maxInvaders, isPublic);
                parts.Add(Pair(invasions, maxInvaders));
                parts.Add(Pair(mods, renew));
                break;
        }
        for (var i = 0; i < parts.Count; i++) host.Children.Insert(at + i, parts[i]);
        return new Built(page, partyType, (FrameworkElement)parts[^1], combo);
    }

    private static SettingRow Detach(SettingRow row)
    {
        ((Panel)row.Parent).Children.Remove(row);
        return row;
    }

    /// <summary>Two rows side by side, as the page's own two-column grids.</summary>
    private static Grid Pair(UIElement left, UIElement right)
    {
        var grid = new Grid();
        grid.ColumnDefinitions.Add(new ColumnDefinition());
        grid.ColumnDefinitions.Add(new ColumnDefinition());
        var l = new StackPanel(); l.Children.Add(left);
        var r = new StackPanel(); r.Children.Add(right);
        Grid.SetColumn(r, 1);
        grid.Children.Add(l); grid.Children.Add(r);
        return grid;
    }

    /// <summary>The invasion rows: a game rule that only works for a listed party (invaders find hosts in the lobby browser,
    /// engine/docs/party/invasions.md "Allow invaders (listed games)"), so they are greyed out unless Public.</summary>
    private static void Invasions(SettingRow invasions, SettingRow maxInvaders, bool isPublic)
    {
        foreach (var toggle in Logical(invasions).OfType<ToggleSwitch>()) toggle.IsEnabled = isPublic;
        foreach (var box in Logical(maxInvaders).OfType<ComboBox>()) box.IsEnabled = false;
        LauncherPage.SetHint(invasions.Hint, isPublic ? null : "Needs Public: invaders find you in the lobby browser.");
    }

    private static SettingRow PasswordRow()
    {
        var box = new PasswordBox { Width = 300, PlaceholderText = "Party password", PlaceholderEnabled = true };
        var row = LauncherPage.Card(SymbolRegular.Password24, "Password (optional)", null, box, out var hint);
        LauncherPage.SetHint(hint, PasswordNote);
        return row;
    }

    private static TextBlock Note(string text, double size = 11.5)
    {
        var block = new TextBlock { Text = text, FontSize = size, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 2, 0, 0) };
        block.SetResourceReference(TextBlock.ForegroundProperty, "TextFillColorTertiaryBrush");
        return block;
    }

    private static TextBlock Warn(string text)
    {
        var block = new TextBlock { Text = text, FontSize = 11.5, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 2, 0, 0) };
        block.SetResourceReference(TextBlock.ForegroundProperty, "WarningTextBrush");
        return block;
    }

    // ---- A: three-way segmented selector (Xbox "Joinable by", Epic party privacy) ----
    private static SettingRow SegmentedRow(int pick)
    {
        var choices = Labels.Select((l, i) => new Choice(l, Keys[i], Notes[i])).ToArray();
        var segmented = new Segmented(choices);
        segmented.Select(pick, notify: false);
        var row = LauncherPage.Card(SymbolRegular.People24, "Who can join", null, segmented, out var hint, wide: true);
        LauncherPage.SetHint(hint, Notes[pick]);
        if (pick == 2) row.Warning.Text = IpNote;
        row.Warning.Visibility = pick == 2 ? Visibility.Visible : Visibility.Collapsed;
        return row;
    }

    // ---- B: choice cards with the full description (PS5 "Who can join", Xbox), invasions inside Public ----
    private static SettingRow CardsRow(int pick)
    {
        var list = new StackPanel();
        for (var i = 0; i < 3; i++)
        {
            var on = i == pick;
            var text = new StackPanel();
            var title = new TextBlock { Text = Labels[i], FontSize = 13.5, FontWeight = on ? FontWeights.SemiBold : FontWeights.Normal };
            text.Children.Add(title);
            text.Children.Add(Note(Notes[i]));
            if (i == 2) text.Children.Add(on ? Warn(IpNote) : Note(IpNote));
            if (i == 2 && on) text.Children.Add(InvasionLine());
            var grid = new Grid();
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            grid.ColumnDefinitions.Add(new ColumnDefinition());
            var radio = Radio(on);
            var icon = new SymbolIcon { Symbol = Icons[i], FontSize = 18, Margin = new Thickness(12, 0, 12, 0), VerticalAlignment = VerticalAlignment.Top };
            Grid.SetColumn(icon, 1); Grid.SetColumn(text, 2);
            grid.Children.Add(radio); grid.Children.Add(icon); grid.Children.Add(text);
            var card = new Border
            {
                CornerRadius = new CornerRadius(8), BorderThickness = new Thickness(on ? 1.5 : 1), Padding = new Thickness(12, 9, 12, 9),
                Margin = new Thickness(0, i == 0 ? 8 : 6, 0, 0), Child = grid,
            };
            card.SetResourceReference(Border.BorderBrushProperty, on ? "AccentTextFillColorPrimaryBrush" : "GlassDividerBrush");
            if (on) card.SetResourceReference(Border.BackgroundProperty, "PillTrackBrush");
            list.Children.Add(card);
        }
        return LauncherPage.Card(SymbolRegular.People24, "Who can join", null, list, out _, wide: true);
    }

    private static FrameworkElement Radio(bool on)
    {
        var ring = new Ellipse { Width = 18, Height = 18, StrokeThickness = on ? 5 : 1.5 };
        ring.SetResourceReference(Shape.StrokeProperty, on ? "AccentTextFillColorPrimaryBrush" : "TextFillColorTertiaryBrush");
        return new Grid { Children = { ring }, VerticalAlignment = VerticalAlignment.Top, Margin = new Thickness(0, 1, 0, 0) };
    }

    /// <summary>Public's own line in B: Allow invasions and Max invaders (1 / 2), shown only while Public is chosen.</summary>
    private static FrameworkElement InvasionLine()
    {
        var line = new Grid { Margin = new Thickness(0, 8, 0, 0) };
        line.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        line.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        line.ColumnDefinitions.Add(new ColumnDefinition());
        line.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        line.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        var toggle = new ToggleSwitch { IsChecked = false, VerticalAlignment = VerticalAlignment.Center };
        var label = new TextBlock { Text = "Allow invasions (hostile phantoms from the lobby, no password)", FontSize = 12.5, Margin = new Thickness(8, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center };
        var maxLabel = new TextBlock { Text = "Max invaders", FontSize = 12.5, Margin = new Thickness(0, 0, 8, 0), VerticalAlignment = VerticalAlignment.Center, Opacity = 0.5 };
        var max = new Segmented(new[] { new Choice("1", "1"), new Choice("2", "2") }) { Width = 90, IsEnabled = false, Opacity = 0.5 };
        max.Select(0, notify: false);
        Grid.SetColumn(label, 1); Grid.SetColumn(maxLabel, 3); Grid.SetColumn(max, 4);
        line.Children.Add(toggle); line.Children.Add(label); line.Children.Add(maxLabel); line.Children.Add(max);
        return line;
    }

    // ---- C: drop-down with descriptions (Steam lobby type, Deep Rock Galactic, Epic) ----
    private static (SettingRow Row, ComboBox Box) DropRow(int pick)
    {
        var box = new ComboBox { Width = 150, VerticalAlignment = VerticalAlignment.Center };
        foreach (var label in Labels) box.Items.Add(new ComboBoxItem { Content = label });
        box.SelectedIndex = pick;
        var row = LauncherPage.Card(SymbolRegular.People24, "Who can join", null, box, out var hint);
        LauncherPage.SetHint(hint, pick == 2 ? "Listed in the lobby. Joiners see your IP." : pick == 1 ? "Friends and invites. Not listed." : "Invites and the party code only.");
        return (row, box);
    }

    /// <summary>C's list as it opens: each choice with its description (drawn over the page; a real popup does not render
    /// off-screen).</summary>
    private static Border OpenList(int pick)
    {
        var list = new StackPanel();
        for (var i = 0; i < 3; i++)
        {
            var item = new StackPanel { Margin = new Thickness(0, 0, 0, 0) };
            var title = new TextBlock { Text = Labels[i], FontSize = 13.5, FontWeight = i == pick ? FontWeights.SemiBold : FontWeights.Normal };
            item.Children.Add(title);
            item.Children.Add(Note(Notes[i]));
            if (i == 2) item.Children.Add(Warn(IpNote));
            var cell = new Border { Child = item, Padding = new Thickness(12, 7, 12, 7), CornerRadius = new CornerRadius(6), Margin = new Thickness(0, 1, 0, 1) };
            if (i == pick) cell.SetResourceReference(Border.BackgroundProperty, "SidebarItemHoverBrush");
            list.Children.Add(cell);
        }
        var frame = new Border { Width = 330, Child = list, Padding = new Thickness(4), CornerRadius = new CornerRadius(8), BorderThickness = new Thickness(1) };
        frame.SetResourceReference(Border.BackgroundProperty, "DialogBackgroundBrush");
        frame.SetResourceReference(Border.BorderBrushProperty, "DialogStrokeBrush");
        frame.Effect = new System.Windows.Media.Effects.DropShadowEffect { BlurRadius = 14, ShadowDepth = 3, Opacity = 0.5 };
        return frame;
    }

    // ---- rendering ----
    private static BitmapSource Render(Built built, Color shade, bool page, bool open = false)
    {
        typeof(LauncherPage).GetMethod("Sectionize", Private)!.Invoke(built.Page, null);
        var content = (UIElement)built.Page.Content; built.Page.Content = null;
        var overlay = new Canvas();
        var stack = new Grid { Children = { content, overlay } };
        var root = new Border { Child = stack, Width = Width, Background = new SolidColorBrush(shade) };
        root.SetResourceReference(TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
        root.Measure(new Size(Width, double.PositiveInfinity));
        var height = (int)Math.Ceiling(Math.Min(root.DesiredSize.Height, 4000));
        root.Height = height;
        root.Measure(new Size(Width, height)); root.Arrange(new Rect(0, 0, Width, height)); root.UpdateLayout();
        if (open && built.Combo != null)
        {
            var at = built.Combo.TransformToAncestor(root).TransformBounds(new Rect(built.Combo.RenderSize));
            var list = OpenList(1);
            Canvas.SetLeft(list, Math.Min(at.Left, Width - 340));
            Canvas.SetTop(list, at.Bottom + 4);
            overlay.Children.Add(list);
            root.UpdateLayout();
        }
        Clipped(root, Width);
        var top = built.First.TransformToAncestor(root).TransformBounds(new Rect(built.First.RenderSize)).Top;
        var bottom = built.Last.TransformToAncestor(root).TransformBounds(new Rect(built.Last.RenderSize)).Bottom;
        if (open) bottom = Math.Max(bottom, overlay.Children.OfType<FrameworkElement>().Select(f => f.TransformToAncestor(root).TransformBounds(new Rect(f.RenderSize)).Bottom).Max() + 10);
        var bitmap = new RenderTargetBitmap(Width, height, 96, 96, PixelFormats.Pbgra32);
        bitmap.Render(root);
        // The page: from the top to the end of the Party section's host rows (Advanced folded). A close-up: those rows.
        var y0 = page ? 0 : Math.Max(0, (int)top - 10);
        var y1 = Math.Min(height, (int)Math.Ceiling(bottom) + (page ? 100 : 12));
        return new CroppedBitmap(bitmap, new Int32Rect(0, y0, Width, y1 - y0));
    }

    private static BitmapSource SideBySide(BitmapSource left, BitmapSource right, Color shade, string leftTitle, string rightTitle)
    {
        var grid = new Grid { Background = new SolidColorBrush(shade) };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(24) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        StackPanel Column(BitmapSource image, string title)
        {
            var column = new StackPanel();
            column.Children.Add(new TextBlock { Text = title, FontSize = 16, FontWeight = FontWeights.SemiBold, Margin = new Thickness(20, 14, 0, 6) });
            column.Children.Add(new Image { Source = image, Width = image.PixelWidth, Height = image.PixelHeight, VerticalAlignment = VerticalAlignment.Top });
            return column;
        }
        var l = Column(left, leftTitle); var r = Column(right, rightTitle);
        Grid.SetColumn(r, 2);
        grid.Children.Add(l); grid.Children.Add(r);
        var root = new Border { Child = grid, Background = new SolidColorBrush(shade), Padding = new Thickness(0, 0, 14, 14) };
        root.SetResourceReference(TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
        root.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
        var (w, h) = ((int)Math.Ceiling(root.DesiredSize.Width), (int)Math.Ceiling(root.DesiredSize.Height));
        root.Width = w; root.Height = h;  // whole pixels: a fractional edge row renders half transparent
        root.Measure(new Size(w, h)); root.Arrange(new Rect(0, 0, w, h)); root.UpdateLayout();
        var bitmap = new RenderTargetBitmap(w, h, 96, 96, PixelFormats.Pbgra32);
        bitmap.Render(root);
        return bitmap;
    }

    private static void Clipped(FrameworkElement root, int width)
    {
        foreach (var control in Descendants(root).OfType<FrameworkElement>().Where(c => c is Wpf.Ui.Controls.Button or ComboBox or ToggleSwitch or Segmented && c.IsVisible && c.ActualWidth > 0))
        {
            var bounds = control.TransformToAncestor(root).TransformBounds(new Rect(control.RenderSize));
            if (bounds.Left < 0 || bounds.Right > width + 0.5) throw new InvalidOperationException("who-joins control clipped: " + control);
        }
    }

    private static void Save(BitmapSource bitmap, string file)
    {
        var png = new PngBitmapEncoder();
        png.Frames.Add(BitmapFrame.Create(bitmap));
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

    private static IEnumerable<DependencyObject> Descendants(DependencyObject node)
    {
        yield return node;
        for (var i = 0; i < VisualTreeHelper.GetChildrenCount(node); i++)
            foreach (var child in Descendants(VisualTreeHelper.GetChild(node, i))) yield return child;
    }
}
