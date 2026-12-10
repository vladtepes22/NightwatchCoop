using System.IO;
using System.Reflection;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Views;
using Wpf.Ui.Controls;
using TextBlock = System.Windows.Controls.TextBlock;

/// <summary>The friends UI (friends.md D) off-screen, from the demo friends (BB_FRIENDS_DEMO): the column with every group,
/// Join on hover (a plain party, a VPN-route party), Invite while hosting, Add friend, Requests, the invite pop-up (Join,
/// Join anyway), the Windows notification card, the Host tab's new rows, and the column over the Play page; each in Classic
/// and Eldritch. Names and places are invented.</summary>
internal static class FriendsShots
{
    private const BindingFlags Private = BindingFlags.Instance | BindingFlags.NonPublic;

    private sealed class RenderHost(bool hosting) : IFriendsColumnHost
    {
        public string OwnName => "Nightjar";
        public string OwnBuildPrefix => PartyDiscovery.BuildPrefix(Updater.ReleaseVersion());
        public bool SelfHosting => hosting;
        public string? ModsDoubt(FriendStatus status) => null;
        public void Join(Friend friend, JoinVerdict verdict) { }
        public void Invite(Friend friend) { }
        public bool Copy(string text) => true;
        public void Close() { }
    }

    internal static void Run(string output)
    {
        Directory.CreateDirectory(output);
        var config = Path.Combine(Path.GetTempPath(), "nw-friends-shots-" + Guid.NewGuid().ToString("N"));
        Environment.SetEnvironmentVariable("BB_LAUNCHER_CONFIG_DIR", config);
        Environment.SetEnvironmentVariable(DemoFriendsTransport.Variable, "1");
        var settings = Workspace.Current.Settings;
        settings.Set("party_stun", "off");
        settings.Set("party_name", "Nightjar");
        settings.Set("party_mode", "host");
        settings.Set("party_host_public", "0");
        var shots = 0;
        foreach (var (theme, look) in new[] { ("default", "classic"), ("eldritch", "eldritch") })
        {
            settings.Set("ui_theme", theme);
            settings.Set("ui_theme_colour", "");
            LauncherTheme.Apply(settings, true);
            var shade = LauncherTheme.ShadeColour(settings);

            var (column, service, demo) = Column(hosting: false);
            column.ShowActions(DemoFriendsTransport.Fake("Ashwyn").KeyId);
            Save(Frame(column, shade), FriendsColumn.ColumnWidth, 900, Path.Combine(output, $"column-{look}.png")); shots++;

            (column, _, _) = Column(hosting: false);
            column.ShowActions(DemoFriendsTransport.Fake("Corvane").KeyId);
            Save(Frame(column, shade), FriendsColumn.ColumnWidth, 900, Path.Combine(output, $"column-vpn-hover-{look}.png")); shots++;

            DemoFriendsTransport.LongNames = true;
            (column, _, _) = Column(hosting: false);
            Save(Frame(column, shade), FriendsColumn.ColumnWidth, 900, Path.Combine(output, $"column-long-names-{look}.png")); shots++;
            (column, _, _) = Column(hosting: false);
            column.ShowActions(DemoFriendsTransport.Fake("Maximilian the Unbroken VI").KeyId);
            Save(Frame(column, shade), FriendsColumn.ColumnWidth, 900, Path.Combine(output, $"column-long-names-hover-{look}.png")); shots++;
            DemoFriendsTransport.LongNames = false;

            (column, _, _) = Column(hosting: true);
            column.ShowActions(DemoFriendsTransport.Fake("Sefa").KeyId);
            Save(Frame(column, shade), FriendsColumn.ColumnWidth, 900, Path.Combine(output, $"column-hosting-invite-{look}.png")); shots++;

            (column, _, _) = Column(hosting: false);
            column.OpenPanel(requests: false);
            column.ShowAddResult("NWF-7K2M-Q9XA-4TRB-H3WD", "Request sent to #H3WD. It shows up when they accept.");
            Save(Frame(column, shade), FriendsColumn.ColumnWidth, 640, Path.Combine(output, $"add-friend-{look}.png")); shots++;

            (column, service, demo) = Column(hosting: false);
            demo.BlockAsync(DemoFriendsTransport.Fake("Stranger").KeyId).Wait();
            service.RefreshAsync().Wait();
            column.OpenPanel(requests: true);
            column.Refresh();
            Save(Frame(column, shade), FriendsColumn.ColumnWidth, 640, Path.Combine(output, $"requests-{look}.png")); shots++;

            // The invite pop-up, as the window shows it in its lower right corner.
            (_, service, demo) = Column(hosting: false);
            var prefix = PartyDiscovery.BuildPrefix(Updater.ReleaseVersion());
            demo.InviteNow("Ashwyn");
            var popup = new InvitePopup { Margin = new Thickness(16) };
            popup.Show(service.Invites.Current!, JoinGate.Decide(service.Invites.Current!.Invite.Party, prefix), focus: false);
            popup.TimeLeft(DateTimeOffset.UtcNow.AddSeconds(90));
            Save(Frame(popup, shade), 352, 210, Path.Combine(output, $"invite-popup-{look}.png")); shots++;

            ((Border)popup.Parent).Child = null;
            demo.InviteNow("Corvane", p => p with { Build = "" });
            popup.Show(service.Invites.Current!, JoinGate.Decide(service.Invites.Current!.Invite.Party, prefix), focus: false);
            Save(Frame(popup, shade), 352, 250, Path.Combine(output, $"invite-popup-anyway-vpn-{look}.png")); shots++;

            // The Windows notification's card (its window is not shown here: the card is its content).
            var notice = (Window)Activator.CreateInstance(typeof(InviteNotice), Private, null, new object[] { service.Invites.Current! }, null)!;
            var card = (FrameworkElement)notice.Content;
            notice.Content = null;
            Save(Frame(card, Colors.Transparent, pad: 16), 332, 150, Path.Combine(output, $"invite-notice-{look}.png")); shots++;
            notice.Close();

            // The Host tab with "Friends can see and join my party" and "New party code": VPN / LAN's (an Online party is always
            // open to friends and shows no code: user, 10 Dec 2026).
            Workspace.Current.Settings.Set(HostTypes.TypeKey, HostTypes.Lan);
            var page = new PlayPage(false);
            HostTab(output, $"host-tab-{look}.png", shade, page); shots++;
            Workspace.Current.Settings.Set(HostTypes.TypeKey, HostTypes.Online);

            // The column over the Play page, as it slides out from the right edge.
            var scenePage = new PlayPage(false);
            typeof(LauncherPage).GetMethod("Sectionize", Private)!.Invoke(scenePage, null);
            var content = (UIElement)scenePage.Content; scenePage.Content = null;
            (column, _, _) = Column(hosting: false);
            column.ShowActions(DemoFriendsTransport.Fake("Mireth").KeyId);
            var scene = new Grid { Width = 1040, Height = 760, ClipToBounds = true };
            scene.Children.Add(new Border { Child = content });
            column.HorizontalAlignment = HorizontalAlignment.Right;
            scene.Children.Add(column);
            Save(Frame(scene, shade), 1040, 760, Path.Combine(output, $"scene-play-page-{look}.png")); shots++;
        }
        if (Directory.Exists(config)) Directory.Delete(config, true);
        Console.WriteLine("friends renders: " + shots);
    }

    private static (FriendsColumn, FriendsService, DemoFriendsTransport) Column(bool hosting)
    {
        var demo = new DemoFriendsTransport(PartyDiscovery.BuildPrefix(Updater.ReleaseVersion()));
        var service = new FriendsService(demo);
        demo.Replay();
        var column = new FriendsColumn(service, new RenderHost(hosting)) { Height = double.NaN };
        column.Refresh();
        return (column, service, demo);
    }

    internal static Border Frame(FrameworkElement content, Color shade, int pad = 0)
    {
        var root = new Border { Child = content, Background = new SolidColorBrush(shade), Padding = new Thickness(pad) };
        root.SetResourceReference(TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
        return root;
    }

    internal static void Save(FrameworkElement root, double width, double height, string file)
    {
        root.Width = width;
        root.Height = height;
        root.Measure(new Size(width, height));
        root.Arrange(new Rect(0, 0, width, height));
        root.UpdateLayout();
        var bitmap = new RenderTargetBitmap((int)width, (int)height, 96, 96, PixelFormats.Pbgra32);
        bitmap.Render(root);
        var png = new PngBitmapEncoder();
        png.Frames.Add(BitmapFrame.Create(bitmap));
        using var stream = File.Create(file);
        png.Save(stream);
    }

    /// <summary>The Play page's Host tab, as tall as it lays out, cut to the part with the new rows.</summary>
    private static void HostTab(string output, string name, Color shade, PlayPage page)
    {
        typeof(LauncherPage).GetMethod("Sectionize", Private)!.Invoke(page, null);
        var content = (UIElement)page.Content; page.Content = null;
        var root = new Border { Child = content, Width = 820, Background = new SolidColorBrush(shade) };
        root.SetResourceReference(TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
        root.Measure(new Size(820, double.PositiveInfinity));
        var height = (int)Math.Ceiling(Math.Min(root.DesiredSize.Height, 1100));
        var row = Logical(content).OfType<SettingRow>().FirstOrDefault(r => r.Title == "Friends can see and join my party")
                  ?? throw new InvalidOperationException("Host tab: the friends row is missing");
        if (Logical(row).OfType<ToggleSwitch>().FirstOrDefault() is not { IsChecked: true })
            throw new InvalidOperationException("Host tab: Friends can see and join my party must default to on");
        Save(root, 820, height, Path.Combine(output, name));
        var bounds = row.TransformToAncestor(root).TransformBounds(new Rect(row.RenderSize));
        if (bounds.Right > 820.5 || bounds.Bottom > height) throw new InvalidOperationException("Host tab: the friends row is outside the render");
    }

    private static IEnumerable<DependencyObject> Logical(DependencyObject root)
    {
        foreach (var child in LogicalTreeHelper.GetChildren(root).OfType<DependencyObject>())
        {
            yield return child;
            foreach (var deeper in Logical(child)) yield return deeper;
        }
    }
}
