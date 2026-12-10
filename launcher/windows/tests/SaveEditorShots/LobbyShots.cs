using System.IO;
using System.Reflection;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Lobby;
using BloodborneLauncher.Views;
using TextBlock = System.Windows.Controls.TextBlock;

/// <summary>"--lobby": the public lobby on the Join page (friends.md G) from the demo's twelve invented parties
/// (BB_LOBBY_DEMO), drawn off-screen in Classic and Eldritch: the Join card with the list as it shows, every row, the join
/// states (asking, wrong password with tries left, gate closed, host left, full, connecting), the password prompt (first and
/// after a wrong password) and the host's line on the Host tab. A VPN lobby game that the public list also has (Grove_Watch)
/// shows once, in the VPN lobby's rows. Nothing here starts a game, a window or a network call.</summary>
internal static class LobbyShots
{
    private const BindingFlags Private = BindingFlags.Instance | BindingFlags.NonPublic;
    private const int Width = 820;

    internal static void Run(string output)
    {
        Directory.CreateDirectory(output);
        var config = Path.Combine(Path.GetTempPath(), "nw-lobby-shots-" + Guid.NewGuid().ToString("N"));
        Environment.SetEnvironmentVariable("BB_LAUNCHER_CONFIG_DIR", config);
        Environment.SetEnvironmentVariable("BB_LOBBY_DEMO", "1");
        Environment.SetEnvironmentVariable("BB_PARTY_VPNLOBBY_ADDR", "127.0.0.1:1");  // the VPN lobby's fixture rows count as on the tunnel
        var settings = Workspace.Current.Settings;
        settings.Set("party_stun", "off");
        settings.Set("party_name", "Example");
        var shots = 0;
        foreach (var (theme, look) in new[] { ("default", "classic"), ("eldritch", "eldritch") })
        {
            settings.Set("ui_theme", theme);
            settings.Set("ui_theme_colour", "");
            LauncherTheme.Apply(settings, true);
            var shade = LauncherTheme.ShadeColour(settings);
            settings.Set("party_mode", "join");

            var page = JoinPage();
            Crop(output, $"{look}-1-join-page.png", shade, page, "Lobbies available to me, through Nightwatch Online / VPN / LAN", 980);
            shots++;

            page = JoinPage(allRows: true);
            Crop(output, $"{look}-2-all-rows.png", shade, page, "Public lobby", 2400);
            shots++;

            page = JoinPage(allRows: true);
            var rows = page.PublicBrowser.Rows;
            LobbyRow Named(string name) => rows.Single(r => r.Name == name);
            page.SetPublicState(Named("Moonside").Key, LobbyText.Refusal(LobbyJoinResult.Refused(LobbyRefusal.WrongPassword, 4)), bad: true);
            page.SetPublicState(Named("Deep_NG7").Key, LobbyText.Refusal(LobbyJoinResult.Refused(LobbyRefusal.GateClosed, wait: 840)), bad: true);
            page.SetPublicState(Named("Ashen_Hunter").Key, L("Asking the host for the party code…"));
            page.SetPublicState(Named("Lamplighter").Key, L("Checking the password…"));
            page.SetPublicState(Named("NG_Plus_Two").Key, LobbyText.Refusal(LobbyJoinResult.Refused(LobbyRefusal.HostLeft)), bad: true);
            page.SetPublicState(Named("Nocturne_Night").Key, LobbyText.Refusal(LobbyJoinResult.Refused(LobbyRefusal.Full)), bad: true);
            page.SetPublicState(Named("Rando_Run").Key, LobbyText.Refusal(LobbyJoinResult.Refused(LobbyRefusal.TooManyTries, 0, 600)), bad: true);
            page.SetPublicState(Named("RandoLocked").Key, L("Connecting…"));
            Crop(output, $"{look}-3-join-states.png", shade, page, "Public lobby", 2400);
            shots++;

            PromptShot(output, $"{look}-4-password.png", shade, "Moonside", null);
            PromptShot(output, $"{look}-5-password-wrong.png", shade, "Moonside", LobbyText.Refusal(LobbyJoinResult.Refused(LobbyRefusal.WrongPassword, 4)));
            shots += 2;

            HostLine(output, $"{look}-6-host-line.png", shade, settings);
            shots++;
        }
        LobbyService.Reset();
        if (Directory.Exists(config)) Directory.Delete(config, true);
        Console.WriteLine("lobby renders: " + shots);
    }

    private static string L(string text) => BloodborneLauncher.Core.Localization.T(text);

    /// <summary>The Join page with the demo's list fetched, and two VPN lobby fixture games (one also in the public list).</summary>
    private static PlayPage JoinPage(bool allRows = false)
    {
        var page = new PlayPage(false);
        var build = PartyDiscovery.BuildPrefix(Updater.ReleaseVersion()) + "fixture";
        var poller = (VpnLobby.Poller)System.Runtime.CompilerServices.RuntimeHelpers.GetUninitializedObject(typeof(VpnLobby.Poller));
        poller.Games = new List<LobbyGame>
        {
            new() { Name = "Grove_Watch", Players = 1, Max = 3, Password = false, Build = build, Own = false, Ip = 0x0a080105, Port = 9307 },
            new() { Name = "TunnelOnly", Players = 2, Max = 4, Password = true, Build = build, Own = false, Ip = 0x0a080106, Port = 9307 },
        };
        poller.Answered = true;
        typeof(PlayPage).GetField("_lobby", Private)!.SetValue(page, poller);
        typeof(PlayPage).GetField("_lobbyOn", Private)!.SetValue(page, true);
        typeof(PlayPage).GetMethod("RefreshLobby", Private)!.Invoke(page, null);
        typeof(PlayPage).GetMethod("RefreshPublicLobby", Private)!.Invoke(page, null);  // shows the box (not visible: no fetch)
        page.PublicBrowser.Tick(true);
        page.PublicBrowser.Pending!.GetAwaiter().GetResult();
        page.RedrawPublicLobby(force: true);
        var shown = ((StackPanel)typeof(PlayPage).GetField("_publicList", Private)!.GetValue(page)!).Children.Count;
        if (shown != 11) throw new InvalidOperationException("public rows shown: " + shown + " (12 demo rows, one shown in the VPN lobby's list)");
        if (allRows)
            foreach (var name in new[] { "_publicScroll", "_lobbyScroll" })
                ((ScrollViewer)typeof(PlayPage).GetField(name, Private)!.GetValue(page)!).MaxHeight = double.PositiveInfinity;
        return page;
    }

    /// <summary>The page laid out whole, cut from the row titled <paramref name="from"/> down to the end of the public list.</summary>
    private static void Crop(string output, string name, Color shade, PlayPage page, string from, int maxHeight)
    {
        typeof(LauncherPage).GetMethod("Sectionize", Private)!.Invoke(page, null);
        var content = (UIElement)page.Content;
        page.Content = null;
        var root = new Border { Child = content, Width = Width, Background = new SolidColorBrush(shade) };
        root.SetResourceReference(TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
        root.Measure(new Size(Width, double.PositiveInfinity));
        var height = (int)Math.Ceiling(Math.Min(root.DesiredSize.Height, 8000));
        root.Height = height;
        root.Measure(new Size(Width, height));
        root.Arrange(new Rect(0, 0, Width, height));
        root.UpdateLayout();
        var start = Logical(content).OfType<FrameworkElement>().First(e => e is SettingRow row && row.Title == L(from) ||
                                                                         e is TextBlock t && t.Text == L(from));
        var box = (FrameworkElement)typeof(PlayPage).GetField("_publicBox", Private)!.GetValue(page)!;
        var top = (int)Math.Max(0, start.TransformToAncestor(root).Transform(new Point(0, 0)).Y - 8);
        var bottom = (int)Math.Min(height, box.TransformToAncestor(root).Transform(new Point(0, box.ActualHeight)).Y + 12);
        bottom = Math.Min(bottom, top + maxHeight);
        foreach (var control in Descendants(root).OfType<Wpf.Ui.Controls.Button>().Where(c => c.IsVisible && c.ActualWidth > 0))
        {
            var bounds = control.TransformToAncestor(root).TransformBounds(new Rect(control.RenderSize));
            if (bounds.Left < 0 || bounds.Right > Width + 0.5) throw new InvalidOperationException("lobby control clipped: " + name);
        }
        var bitmap = new RenderTargetBitmap(Width, height, 96, 96, PixelFormats.Pbgra32);
        bitmap.Render(root);
        Save(new CroppedBitmap(bitmap, new Int32Rect(0, top, Width, bottom - top)), Path.Combine(output, name));
    }

    /// <summary>The password prompt as Join shows it (Prompt.Secret), its card alone on the theme's shade.</summary>
    private static void PromptShot(string output, string name, Color shade, string host, string? reason)
    {
        var message = (reason != null ? reason + "\n" : "") + L("Type the host's party password.");
        var ctor = typeof(Prompt).GetConstructors(Private).Single();
        var fields = new[] { new Prompt.Field(L("Password"), "", L("Party password"), Secret: true) };
        var prompt = (Prompt)ctor.Invoke(new object?[] { L("Join ") + host, message, fields, L("Join"), true, null, null, null });
        var card = (Border)prompt.Content;
        prompt.Content = null;
        card.RenderTransform = Transform.Identity;
        var root = new Border { Child = card, Background = new SolidColorBrush(shade) };
        root.SetResourceReference(TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
        root.Measure(new Size(640, double.PositiveInfinity));
        var size = root.DesiredSize;
        var width = (int)Math.Ceiling(Math.Max(size.Width, 360));
        var height = (int)Math.Ceiling(size.Height);
        root.Measure(new Size(width, height));
        root.Arrange(new Rect(0, 0, width, height));
        root.UpdateLayout();
        var bitmap = new RenderTargetBitmap(width, height, 96, 96, PixelFormats.Pbgra32);
        bitmap.Render(root);
        Save(bitmap, Path.Combine(output, name));
        prompt.Close();
    }

    /// <summary>The Host tab's line under "Show my party in the lobby browser": a real LobbyHost on the demo's in-memory lobby,
    /// listed, three asks (two codes given, one wrong password).</summary>
    private static void HostLine(string output, string name, Color shade, LauncherSettings settings)
    {
        var demo = (DemoLobbyTransport)LobbyService.Transport!;
        var hostId = OnlineIdentity.New();
        var host = new LobbyHost(demo.Hub.Connect(hostId, "shot-host"), hostId);
        var offer = new LobbyOffer(LobbyRoute.Internet,
            PartyCodes.Encode(false, true, DemoLobbyTransport.RandomPublic(), GuestCodes.DefaultPort, System.Security.Cryptography.RandomNumberGenerator.GetBytes(6)),
            DemoLobbyTransport.Password, null, 2, 4, PartyDiscovery.BuildPrefix(Updater.ReleaseVersion()) + "shot", "", "Example", new[] { 1, 2, 3, 5 }, 0, 0, 0);
        Task.Run(async () =>
        {
            await host.UpdateAsync(offer);
            var row = LobbyRows.ParseList(await demo.FetchListAsync(default))!.Value.Rows.Single(r => OnlineCrypto.Same(r.Host, hostId.KeyId));
            foreach (var password in new[] { DemoLobbyTransport.Password, "nope", DemoLobbyTransport.Password })
            {
                var guestId = OnlineIdentity.New();
                using var guest = new LobbyGuest(demo.Hub.Connect(guestId, "shot-guest-" + password), guestId);
                await guest.RequestAsync(row, password);
            }
        }).GetAwaiter().GetResult();
        typeof(LobbyHostFeed).GetField("_host", BindingFlags.Static | BindingFlags.NonPublic)!.SetValue(null, host);
        settings.Set("party_mode", "host");
        settings.Set("party_host_public", "0");
        var page = new PlayPage(false);
        typeof(PlayPage).GetMethod("UpdateLobbyHostLine", Private)!.Invoke(page, null);
        var line = (TextBlock)typeof(PlayPage).GetField("_lobbyHostLine", Private)!.GetValue(page)!;
        if (line.Visibility != Visibility.Visible || !line.Text.Contains('3')) throw new InvalidOperationException("host line: " + line.Text);
        typeof(LauncherPage).GetMethod("Sectionize", Private)!.Invoke(page, null);
        Crop(output, name, shade, page, "Player limit", 260, line);
        typeof(LobbyHostFeed).GetField("_host", BindingFlags.Static | BindingFlags.NonPublic)!.SetValue(null, null);
        Task.Run(() => host.UpdateAsync(null)).GetAwaiter().GetResult();  // the next look's list is the demo's twelve again
        host.Dispose();
        settings.Set("party_mode", "join");
    }

    private static void Crop(string output, string name, Color shade, PlayPage page, string from, int maxHeight, FrameworkElement until)
    {
        var content = (UIElement)page.Content;
        page.Content = null;
        var root = new Border { Child = content, Width = Width, Background = new SolidColorBrush(shade) };
        root.SetResourceReference(TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
        root.Measure(new Size(Width, double.PositiveInfinity));
        var height = (int)Math.Ceiling(Math.Min(root.DesiredSize.Height, 8000));
        root.Height = height;
        root.Measure(new Size(Width, height));
        root.Arrange(new Rect(0, 0, Width, height));
        root.UpdateLayout();
        var start = Logical(content).OfType<SettingRow>().First(r => r.Title == L(from));
        var top = (int)Math.Max(0, start.TransformToAncestor(root).Transform(new Point(0, 0)).Y - 8);
        var bottom = (int)Math.Min(height, until.TransformToAncestor(root).Transform(new Point(0, until.ActualHeight)).Y + 12);
        bottom = Math.Min(bottom, top + maxHeight);
        var bitmap = new RenderTargetBitmap(Width, height, 96, 96, PixelFormats.Pbgra32);
        bitmap.Render(root);
        Save(new CroppedBitmap(bitmap, new Int32Rect(0, top, Width, bottom - top)), Path.Combine(output, name));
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
