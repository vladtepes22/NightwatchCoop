using System.IO;
using System.Reflection;
using System.Text.RegularExpressions;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Documents;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Views;
using Wpf.Ui.Controls;
using Button = System.Windows.Controls.Button;
using Path = System.IO.Path;
using TextBlock = System.Windows.Controls.TextBlock;

/// <summary>The friends column's small fixes of the second online test package, off-screen on the real controls (demo
/// friends, invented names), in Classic and Eldritch with the launcher's glass palette: a friend request's Accept / Decline /
/// Block as outlined icons, the own card with the pencil as it is and under the pointer, Copy my friend code saying "Copied",
/// rows with 8-symbol tags, and the longest names cut beside a whole tag. What a picture can't show is checked on the controls: hand cursors, hover texts, the "Copied" state and its end, and
/// that a row's Manage menu hangs on the column, which a rebuild of the rows leaves alone.</summary>
internal static class Package2Shots
{
    private const BindingFlags Private = BindingFlags.Instance | BindingFlags.NonPublic;
    private const double Scale = 2;

    private sealed class RenderHost : IFriendsColumnHost
    {
        public bool CopyWorks = true;
        public int Copies;
        public string OwnName => "Nightjar";
        public string OwnBuildPrefix => PartyDiscovery.BuildPrefix(Updater.ReleaseVersion());
        public bool SelfHosting => false;
        public string? ModsDoubt(FriendStatus status) => null;
        public void Join(Friend friend, JoinVerdict verdict) { }
        public void Invite(Friend friend) { }
        public bool Copy(string text) { Copies++; return CopyWorks; }
        public void Close() { }
    }

    internal static void Run(string output)
    {
        Directory.CreateDirectory(output);
        var config = Path.Combine(Path.GetTempPath(), "nw-package2-shots-" + Guid.NewGuid().ToString("N"));
        Environment.SetEnvironmentVariable("BB_LAUNCHER_CONFIG_DIR", config);
        Environment.SetEnvironmentVariable(DemoFriendsTransport.Variable, "1");
        // The launcher's own palette over the base one, as MainWindow.ApplyGlass adds it.
        Application.Current.Resources.MergedDictionaries.Add(new ResourceDictionary
        {
            Source = new Uri("pack://application:,,,/Nightwatch Co-op;component/Themes/Glass.xaml", UriKind.Absolute),
        });
        var settings = Workspace.Current.Settings;
        settings.Set("party_stun", "off");
        settings.Set("party_name", "Nightjar");
        settings.Set("party_mode", "host");
        var shots = 0;
        foreach (var (theme, look) in new[] { ("default", "classic"), ("eldritch", "eldritch") })
        {
            settings.Set("ui_theme", theme);
            settings.Set("ui_theme_colour", "");
            LauncherTheme.Apply(settings, true);
            var shade = LauncherTheme.ShadeColour(settings);

            // ---- friend requests: Accept / Decline / Block as outlined icons
            {
                var (column, _, _) = Column(requests: true);
                var list = (StackPanel)typeof(FriendsColumn).GetField("_requestsList", Private)!.GetValue(column)!;
                RequestChecks(list);
                WidenTags(list, only: 1);  // the long name gets the long tag
                var root = Frame(column, shade);
                Layout(root, FriendsColumn.ColumnWidth, 560);
                var longName = Logical(list).OfType<TextBlock>().Single(t => t.Text == "Wintermere_Hollow_Warden");
                Require(FriendsColumn.IsCut(longName) && (string?)longName.ToolTip == longName.Text, "requests: the cut long name has no hover text with the full name");
                var panel = (FrameworkElement)VisualTreeHelper.GetParent(list);
                var top = panel.TransformToAncestor(root).Transform(new Point(0, 0)).Y;
                Save(root, FriendsColumn.ColumnWidth, 560, new Rect(0, Math.Max(0, top - 52), FriendsColumn.ColumnWidth, panel.ActualHeight + 64),
                    Path.Combine(output, $"requests-{look}.png")); shots++;
            }

            // ---- the own card: as it is, the pencil under the pointer, "Copied"
            foreach (var state in new[] { "card", "card-pencil-hover", "card-copied" })
            {
                var (column, _, host) = Column(requests: false);
                if (state == "card-pencil-hover") column.Card.PencilLit(force: true);
                if (state == "card-copied") CopyChecks(column.Card, host);
                var root = Frame(column, shade);
                Layout(root, FriendsColumn.ColumnWidth, 560);
                Save(root, FriendsColumn.ColumnWidth, 560, new Rect(0, 0, FriendsColumn.ColumnWidth, 172), Path.Combine(output, $"{state}-{look}.png")); shots++;
            }

            // ---- rows and the card with 8-symbol tags (the tags grow in this package): a long name is cut, the tag is whole
            {
                settings.Set("party_name", "Nightjar_of_Dusk1");
                var (column, _, _) = Column(requests: false);
                column.ShowActions(DemoFriendsTransport.Fake("Ashwyn").KeyId);
                WidenTags(column, only: null);
                var root = Frame(column, shade);
                Layout(root, FriendsColumn.ColumnWidth, 560);
                Save(root, FriendsColumn.ColumnWidth, 560, null, Path.Combine(output, $"tags-8-symbols-{look}.png")); shots++;
                settings.Set("party_name", "Nightjar");
            }

            // ---- the longest names: 24-element friends (one hovered, Join shown), a 16-letter own name of wide letters. The
            // name is cut with an ellipsis; the tag, the markers and the buttons stay whole; the cut name has its full hover text.
            {
                settings.Set("party_name", "WWWWWWWWWWWWWWWW");
                DemoFriendsTransport.LongNames = true;
                var (column, _, _) = Column(requests: false);
                var hovered = DemoFriendsTransport.Fake("Maximilian the Unbroken VI").KeyId;
                column.ShowActions(hovered);
                var root = Frame(column, shade);
                Layout(root, FriendsColumn.ColumnWidth, 760);
                Save(root, FriendsColumn.ColumnWidth, 760, null, Path.Combine(output, $"long-names-{look}.png")); shots++;
                LongNameChecks(column, root);
                DemoFriendsTransport.LongNames = false;
                settings.Set("party_name", "Nightjar");
            }
        }
        CardChecks();
        MenuChecks();
        if (Directory.Exists(config)) Directory.Delete(config, true);
        Console.WriteLine("package 2 friends renders: " + shots);
    }

    private static (FriendsColumn, FriendsService, RenderHost) Column(bool requests)
    {
        var demo = new DemoFriendsTransport(PartyDiscovery.BuildPrefix(Updater.ReleaseVersion()));
        if (requests)
        {
            var incoming = (List<FriendIdentity>)typeof(DemoFriendsTransport).GetField("_incoming", Private)!.GetValue(demo)!;
            foreach (var name in new[] { "Wintermere_Hollow_Warden", "Tam" })
            {
                var (id, code) = DemoFriendsTransport.Fake(name);
                incoming.Add(new FriendIdentity(id, code, name));
            }
        }
        var service = new FriendsService(demo);
        demo.Replay();
        var host = new RenderHost();
        var column = new FriendsColumn(service, host) { Height = double.NaN };
        if (requests)
        {
            service.RefreshAsync().Wait();
            column.OpenPanel(requests: true);
        }
        column.Refresh();
        return (column, service, host);
    }

    // ---------------------------------------------------------------- checks

    private static void Require(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException("package 2 renders: " + message);
    }

    /// <summary>Accept and Decline of every request: icon buttons without words, the word as hover text and screen-reader
    /// name, a hand cursor; the same height in a row.</summary>
    private static void RequestChecks(StackPanel list)
    {
        var buttons = Logical(list).OfType<Wpf.Ui.Controls.Button>().ToList();
        var accepts = buttons.Where(b => (string?)b.ToolTip == "Accept").ToList();
        var declines = buttons.Where(b => (string?)b.ToolTip == "Decline").ToList();
        var blocks = buttons.Where(b => (string?)b.ToolTip == "Block").ToList();
        Require(accepts.Count == 3 && declines.Count == 3 && blocks.Count == 3, "requests: three requests with Accept, Decline and Block, found {accepts.Count} / {declines.Count} / {blocks.Count}");
        foreach (var b in accepts.Concat(declines).Concat(blocks))
        {
            Require(b.Content == null && b.Icon is SymbolIcon, "requests: an answer button carries words");
            Require(b.Cursor == Cursors.Hand, "requests: no hand cursor");
            Require(System.Windows.Automation.AutomationProperties.GetName(b) == (string)b.ToolTip, "requests: no screen-reader name");
            Require(b.Width <= 32 && b.Height <= 28, "requests: an answer button is larger than an icon");
        }
        Require(accepts.All(a => ((SymbolIcon)a.Icon!).Symbol == SymbolRegular.Checkmark24) && declines.All(d => ((SymbolIcon)d.Icon!).Symbol == SymbolRegular.Dismiss24),
            "requests: a check mark and a cross");
    }

    /// <summary>The longest names: every friend's, request's and the own name is whole or cut with its full name as hover text;
    /// no tag (#...) is cut; the markers, the hovered row's buttons and the card's pencil lie inside the column.</summary>
    private static void LongNameChecks(FriendsColumn column, FrameworkElement root)
    {
        var texts = Visual(column).OfType<TextBlock>().Where(t => t.ActualWidth > 0).ToList();
        foreach (var start in new[] { "Maximilian", "Ottoline", "WWWWWWWWWWWWWWWW" })  // the names as the rows clean them
        {
            var block = texts.FirstOrDefault(t => t.Text.StartsWith(start, StringComparison.Ordinal));
            Require(block != null, $"long names: {start}... is not shown");
            Require(FriendsColumn.IsCut(block!), $"long names: {block!.Text} fits, so the render shows no cut");
            Require(block.ToolTip is string tip && tip.StartsWith(block.Text, StringComparison.Ordinal), $"long names: the cut {block.Text} has no hover text with the full name");
        }
        var plain = texts.FirstOrDefault(t => t.Text == "Corvane");
        Require(plain != null && !FriendsColumn.IsCut(plain) && plain.ToolTip == null, "long names: a short name has a hover text of its own");
        foreach (var tag in texts.Where(t => Regex.IsMatch(t.Text, "^#[0-9A-Z]{4}-[0-9A-Z]{4}$")))
            Require(!FriendsColumn.IsCut(tag), $"long names: the tag {tag.Text} is cut");
        var width = column.ActualWidth;
        foreach (var e in Visual(column).OfType<FrameworkElement>().Where(e => e.ActualWidth > 0 && e is Border { Child: TextBlock } or Wpf.Ui.Controls.Button))
        {
            var box = e.TransformToAncestor(root).TransformBounds(new Rect(0, 0, e.ActualWidth, e.ActualHeight));
            Require(box.Left >= -0.5 && box.Right <= width + 0.5, $"long names: {e.GetType().Name} sticks out of the column ({box.Left:0}-{box.Right:0} of {width:0})");
        }
    }

    /// <summary>Copy my friend code: a click copies and the line reads "Copied" with a check mark; it reads its own text again
    /// when the moment is over; a copy that failed says nothing. Leaves the card showing "Copied" (the picture).</summary>
    private static void CopyChecks(ProfileCard card, RenderHost host)
    {
        var item = (Button)typeof(ProfileCard).GetField("_copyItem", Private)!.GetValue(card)!;
        var label = (TextBlock)typeof(ProfileCard).GetField("_copyLabel", Private)!.GetValue(card)!;
        var icon = (SymbolIcon)typeof(ProfileCard).GetField("_copyIcon", Private)!.GetValue(card)!;
        Require(label.Text == "Copy my friend code" && icon.Symbol == SymbolRegular.Copy16 && !card.CopiedShown, "the copy line's own text");
        Require(item.Cursor == Cursors.Hand, "the copy line has no hand cursor");
        host.CopyWorks = false;
        item.RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
        Require(host.Copies == 1 && label.Text == "Copy my friend code" && !card.CopiedShown, "a copy that failed must not say Copied");
        host.CopyWorks = true;
        item.RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
        Require(host.Copies == 2 && label.Text == "Copied" && icon.Symbol == SymbolRegular.Checkmark16 && card.CopiedShown, "a click did not say Copied");
        Require(ProfileCard.CopiedFor is { TotalSeconds: >= 1 and <= 3 }, "Copied stays for a moment");
        card.CopiedOver();
        Require(label.Text == "Copy my friend code" && icon.Symbol == SymbolRegular.Copy16 && !card.CopiedShown, "the line did not go back to its text");
        item.RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
        Require(label.Text == "Copied", "Copied a second time");
    }

    /// <summary>The name line: one button with a hand cursor whose pencil lights up; the card's lines show their tint for the
    /// pointer and for keyboard focus only (a clicked line does not stay grey).</summary>
    private static void CardChecks()
    {
        var (column, _, _) = Column(requests: false);
        var card = column.Card;
        var name = (Button)typeof(ProfileCard).GetField("_nameButton", Private)!.GetValue(card)!;
        var box = (Border)typeof(ProfileCard).GetField("_pencilBox", Private)!.GetValue(card)!;
        Require(name.Cursor == Cursors.Hand, "the name line has no hand cursor");
        Require(box.Background is SolidColorBrush { Color.A: 0 }, "the pencil is lit without the pointer");
        card.PencilLit(force: true);
        Require(box.Background is not SolidColorBrush { Color.A: 0 }, "the pencil has no hover background");
        card.PencilLit();
        Require(box.Background is SolidColorBrush { Color.A: 0 }, "the pencil stays lit");
        name.RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
        Require(card.Editing, "a click on the name line does not edit the name");
        card.Cancel();
        foreach (var template in new[] { ProfileCard.Flat(stretch: true), ProfileCard.Flat(stretch: false) })
        {
            var properties = template.Triggers.OfType<Trigger>().Select(t => t.Property).ToList();
            Require(properties.Contains(UIElement.IsMouseOverProperty) && properties.Contains(ProfileCard.KeyboardFocusProperty) &&
                    !properties.Contains(UIElement.IsKeyboardFocusedProperty), "a clicked line would keep its tint: the focus tint must be the keyboard's only");
        }
        Require(ProfileCard.Flat(stretch: false, tint: false).Triggers.Count == 0, "the name line tints as a whole");
    }

    /// <summary>A row's Manage menu hangs on the column at the three-dot button's place, so rebuilding the rows under it (the
    /// friend renamed) neither moves nor orphans it.</summary>
    private static void MenuChecks()
    {
        var (column, service, _) = Column(requests: false);
        var root = Frame(column, Colors.Black);
        Layout(root, FriendsColumn.ColumnWidth, 900);
        var friend = service.Find(DemoFriendsTransport.Fake("Ashwyn").KeyId)!;
        column.ShowActions(friend.KeyId);
        Layout(root, FriendsColumn.ColumnWidth, 900);
        var more = Visual(column).OfType<Wpf.Ui.Controls.Button>().First(b => (string?)b.ToolTip == "Manage" && b.Parent is StackPanel { Visibility: Visibility.Visible });
        var menu = column.BuildManageMenu(friend, more);
        var at = more.TranslatePoint(new Point(0, more.ActualHeight), column);
        Require(ReferenceEquals(menu.PlacementTarget, column) && menu.Placement == PlacementMode.Relative, "the menu hangs on a row's button");
        Require(Math.Abs(menu.HorizontalOffset - at.X) < 0.5 && Math.Abs(menu.VerticalOffset - at.Y) < 0.5 && at.X > 150 && at.Y > 100, "the menu is not under its button");
        Require(menu.Items.OfType<System.Windows.Controls.MenuItem>().Count() == 3, "Copy friend code, Remove friend, Block");
        // The friend renames: its row is rebuilt, the old button leaves the window, the menu's anchor does not.
        ((DemoFriendsTransport)service.Transport).Replay();
        column.Refresh();
        Layout(root, FriendsColumn.ColumnWidth, 900);
        Require(!more.IsDescendantOf(column), "the rows were not rebuilt");
        Require(ReferenceEquals(menu.PlacementTarget, column) && column.IsDescendantOf(root), "the menu lost its anchor");
    }

    // ---------------------------------------------------------------- drawing

    /// <summary>Tags as this package makes them (8 symbols, "#MG7SQ2KD"): every 4-symbol tag in the column gets 4 more.</summary>
    private static void WidenTags(DependencyObject root, int? only)
    {
        var at = 0;
        foreach (var text in Logical(root).OfType<TextBlock>().Where(t => Regex.IsMatch(t.Text, "^#[0-9A-Z]{4}$")).ToList())
        {
            if (only is { } index && at++ != index) continue;
            var more = text.Text[1..];
            text.Text = "#" + more + new string(more.Reverse().ToArray());
        }
    }

    private static Border Frame(FrameworkElement content, Color shade)
    {
        var root = new Border { Child = content, Background = new SolidColorBrush(shade) };
        root.SetResourceReference(TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
        root.SetResourceReference(TextElement.FontFamilyProperty, "UiFont");
        return root;
    }

    private static void Layout(FrameworkElement root, double width, double height)
    {
        root.Width = width;
        root.Height = height;
        root.Measure(new Size(width, height));
        root.Arrange(new Rect(0, 0, width, height));
        root.UpdateLayout();
    }

    private static void Save(FrameworkElement root, double width, double height, Rect? crop, string file)
    {
        Layout(root, width, height);
        var bitmap = new RenderTargetBitmap((int)(width * Scale), (int)(height * Scale), 96 * Scale, 96 * Scale, PixelFormats.Pbgra32);
        bitmap.Render(root);
        BitmapSource picture = bitmap;
        if (crop is { IsEmpty: false } c)
            picture = new CroppedBitmap(bitmap, new Int32Rect((int)(c.X * Scale), (int)(c.Y * Scale),
                (int)Math.Min(c.Width * Scale, bitmap.PixelWidth - c.X * Scale), (int)Math.Min(c.Height * Scale, bitmap.PixelHeight - c.Y * Scale)));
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

    private static IEnumerable<DependencyObject> Visual(DependencyObject root)
    {
        for (var i = 0; i < VisualTreeHelper.GetChildrenCount(root); i++)
        {
            var child = VisualTreeHelper.GetChild(root, i);
            yield return child;
            foreach (var deeper in Visual(child)) yield return deeper;
        }
    }
}
