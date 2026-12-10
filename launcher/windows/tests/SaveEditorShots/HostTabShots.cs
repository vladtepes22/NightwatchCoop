using System.IO;
using System.Reflection;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using BloodborneLauncher.Core;
using BloodborneLauncher.Views;
using Wpf.Ui.Controls;
using TextBlock = System.Windows.Controls.TextBlock;

/// <summary>PROPOSAL ONLY (friends.md F2, "Open" 9): the Host tab with the party types "Online" and "VPN / LAN", drawn
/// off-screen next to today's tab, for the user's yes before anything ships. Nothing here is in the launcher: the proposed
/// tab is today's PlayPage with its labels, code lines, VPN bar and Advanced rows changed in the render. Drop this file
/// (and its "--host-tab" line in Program.cs) to drop the proposal.</summary>
internal static class HostTabShots
{
    private const BindingFlags Private = BindingFlags.Instance | BindingFlags.NonPublic;
    private const int Width = 820;

    private const string OnlineNote = "Direct: the router's port (UPnP), hole punching and IPv6. The Nightwatch VPN only when friends can't reach you, and only if you say yes.";
    private const string VpnLanNote = "Your own VPN (Radmin, Hamachi, Tailscale, ZeroTier) or a local network.";

    internal static void Run(string output)
    {
        Directory.CreateDirectory(output);
        var config = Path.Combine(Path.GetTempPath(), "nw-host-tab-" + Guid.NewGuid().ToString("N"));
        Environment.SetEnvironmentVariable("BB_LAUNCHER_CONFIG_DIR", config);
        var settings = Workspace.Current.Settings;
        settings.Set("party_stun", "off");
        settings.Set("party_name", "Example");
        settings.Set("party_mode", "host");
        foreach (var (theme, look) in new[] { ("default", "classic"), ("eldritch", "eldritch") })
        {
            settings.Set("ui_theme", theme);
            settings.Set("ui_theme_colour", "");
            LauncherTheme.Apply(settings, true);
            var shade = LauncherTheme.ShadeColour(settings);
            Shot(output, $"today-{look}-nightwatch-online.png", shade, Today(true));
            Shot(output, $"today-{look}-upnp-vpn-lan.png", shade, Today(false));
            Shot(output, $"proposed-{look}-online.png", shade, Online(onVpnRoute: false));
            Shot(output, $"proposed-{look}-online-after-vpn-yes.png", shade, Online(onVpnRoute: true));
            Shot(output, $"proposed-{look}-vpn-lan.png", shade, VpnLan());
        }
        if (Directory.Exists(config)) Directory.Delete(config, true);
        Console.WriteLine("host tab renders: 10");
    }

    private static PlayPage Today(bool nightwatchOnline)
    {
        Workspace.Current.Settings.Set("party_host_public", nightwatchOnline ? "1" : "0");
        return new PlayPage(nightwatchOnline);
    }

    /// <summary>"Online": direct first (UPnP, hole punching, IPv6). One code line and no VPN controls; after a Yes to a
    /// fallback question the party runs on the Nightwatch VPN route and the bar shows it, with Disconnect to go back.</summary>
    private static PlayPage Online(bool onVpnRoute)
    {
        Workspace.Current.Settings.Set("party_host_public", onVpnRoute ? "1" : "0");
        var page = new PlayPage(onVpnRoute);
        Types(page, 0, OnlineNote);
        if (onVpnRoute)
            VpnBar(page, "Friends could not reach you directly, so this party runs on the Nightwatch VPN. Disconnect hosts directly again.");
        else
            CodeLines(page, internet: true, "Friends paste this code in Join, or find the party in the lobby browser.",
                "Party code unavailable until your public address is known.");
        VpnCard(page, onVpnRoute);
        Common(page);
        return page;
    }

    /// <summary>"VPN / LAN": the player's own VPN (Radmin, Hamachi, Tailscale, ZeroTier) or a LAN: the LAN / VPN code only, and
    /// no UPnP row (the router's port is the Online type's).</summary>
    private static PlayPage VpnLan()
    {
        Workspace.Current.Settings.Set("party_host_public", "0");
        var page = new PlayPage(false);
        Types(page, 1, VpnLanNote);
        CodeLines(page, internet: false, "Friends on your VPN or your local network paste this code in Join.",
            "LAN code unavailable: no VPN or local network found.");
        Row(page, "UPnP").Visibility = Visibility.Collapsed;
        Common(page);
        return page;
    }

    /// <summary>Texts that name the old type.</summary>
    private static void Common(PlayPage page)
    {
        Retext(page, "Nightwatch Online lists your party under this name.", "The lobby browser lists your party under this name.");
        Retext(page, "from the Nightwatch Online list", "from the lobby browser");
    }

    /// <summary>The Party type switch with the new names, and the selected type's line under it.</summary>
    private static void Types(PlayPage page, int selected, string note)
    {
        var segmented = (Segmented)typeof(PlayPage).GetField("_hostMode", Private)!.GetValue(page)!;
        var items = ((Grid)segmented.Child).Children.OfType<Border>().ToList();
        var labels = new[] { ("Online", OnlineNote), ("VPN / LAN", VpnLanNote) };
        for (var i = 0; i < items.Count && i < labels.Length; i++)
        {
            ((TextBlock)items[i].Child).Text = labels[i].Item1;
            ((TextBlock)items[i].Child).Opacity = 1;
            items[i].ToolTip = labels[i].Item2;
            items[i].IsEnabled = true;
        }
        segmented.Select(selected, notify: false);
        LauncherPage.SetHint((TextBlock)Row(page, "Party type").Tag, note);
    }

    /// <summary>The Party codes card with one line: the party code ("Online") or the LAN / VPN code ("VPN / LAN").</summary>
    private static void CodeLines(PlayPage page, bool internet, string info, string missing)
    {
        var keep = (FrameworkElement)typeof(PlayPage).GetField(internet ? "_internetBox" : "_lanBox", Private)!.GetValue(page)!;
        var drop = (FrameworkElement)typeof(PlayPage).GetField(internet ? "_lanBox" : "_internetBox", Private)!.GetValue(page)!;
        Line(drop, keep).Visibility = Visibility.Collapsed;
        Line(keep, drop).Margin = new Thickness(0);
        var button = (Wpf.Ui.Controls.Button)typeof(PlayPage).GetField(internet ? "_internetButton" : "_lanButton", Private)!.GetValue(page)!;
        button.Content = internet ? "Copy party code" : "Copy LAN / VPN code";
        var card = Row(page, "Party codes");
        Retext(card, "UPnP uses the Internet code; a VPN or the local network uses the LAN / VPN code.", info);
        Retext(card, "Party codes", "Party code");
        LauncherPage.SetHint((TextBlock)typeof(PlayPage).GetField("_inviteHint", Private)!.GetValue(page)!, missing);
    }

    /// <summary>The code line's own panel (CodeLine): the ancestor of <paramref name="box"/> right under the panel that
    /// holds both code lines.</summary>
    private static FrameworkElement Line(FrameworkElement box, FrameworkElement other)
    {
        var shared = new HashSet<DependencyObject>();
        for (DependencyObject? up = other; up != null; up = LogicalTreeHelper.GetParent(up)) shared.Add(up);
        DependencyObject node = box;
        while (LogicalTreeHelper.GetParent(node) is { } parent && !shared.Contains(parent)) node = parent;
        return (FrameworkElement)node;
    }

    /// <summary>The Host tab's VPN bar, only while the party is on the VPN route: connected, Disconnect; no Uninstall here.</summary>
    private static void VpnBar(PlayPage page, string note)
    {
        var bar = (Border)typeof(PlayPage).GetField("_hostVpnBar", Private)!.GetValue(page)!;
        bar.Visibility = Visibility.Visible;
        foreach (var ui in (System.Collections.IEnumerable)typeof(PlayPage).GetField("_vpnUis", Private)!.GetValue(page)!)
        {
            T Part<T>(string name) => (T)ui.GetType().GetProperty(name)!.GetValue(ui)!;
            Part<TextBlock>("Status").Text = "Nightwatch VPN connected";
            var hint = Part<TextBlock>("Note");
            LauncherPage.SetHint(hint, note);
            hint.TextWrapping = TextWrapping.Wrap;
            var dot = Part<System.Windows.Shapes.Ellipse>("Dot");
            dot.Fill = new SolidColorBrush(Color.FromRgb(0x4C, 0xAF, 0x50));
            dot.Visibility = Visibility.Visible;
            Part<Wpf.Ui.Controls.Button>("Button").Content = "Disconnect";
            Part<Wpf.Ui.Controls.Button>("Uninstall").Visibility = Visibility.Collapsed;
            Part<FrameworkElement>("Ring").Visibility = Visibility.Collapsed;
        }
    }

    /// <summary>The Nightwatch VPN's own controls once "Online" no longer needs the tunnel: Advanced networking, under the
    /// troubleshooting row (state, and Uninstall when installed).</summary>
    private static void VpnCard(PlayPage page, bool connected)
    {
        var after = Row(page, "Last session and firewall");
        var rows = (Panel)LogicalTreeHelper.GetParent(after);
        var uninstall = new Wpf.Ui.Controls.Button { Content = "Uninstall", Icon = new SymbolIcon { Symbol = SymbolRegular.Delete24 } };
        var card = LauncherPage.Card(SymbolRegular.Globe24, "Nightwatch VPN",
            "Used only when friends can't reach you directly and you say yes to it. Installed at that first yes; removed here.", uninstall, out var hint);
        LauncherPage.SetHint(hint, connected ? "Connected: this party runs on it (Disconnect is on the Party type above)." : "Installed, not connected. Online parties connect directly first.");
        rows.Children.Insert(rows.Children.IndexOf(after) + 1, card);
    }

    private static SettingRow Row(PlayPage page, string title) =>
        Logical((DependencyObject)page.Content).OfType<SettingRow>().First(r => r.Title == title);

    private static void Retext(PlayPage page, string from, string to) => Retext((DependencyObject)page.Content, from, to);

    private static void Retext(DependencyObject root, string from, string to)
    {
        foreach (var block in Logical(root).OfType<TextBlock>())
            if (block.Text.Contains(from)) block.Text = block.Text.Replace(from, to);
        foreach (var element in Logical(root).OfType<FrameworkElement>().Prepend(root as FrameworkElement).OfType<FrameworkElement>())
            if (element.ToolTip is string tip && tip.Contains(from)) element.ToolTip = tip.Replace(from, to);
    }

    private static IEnumerable<DependencyObject> Logical(DependencyObject root)
    {
        foreach (var child in LogicalTreeHelper.GetChildren(root).OfType<DependencyObject>())
        {
            yield return child;
            foreach (var deeper in Logical(child)) yield return deeper;
        }
    }

    /// <summary>The Party tab with Advanced networking open, as tall as it lays out.</summary>
    private static void Shot(string output, string name, Color shade, PlayPage page)
    {
        // Sectionize without Loaded: no timers, listeners, VPN calls or windows (as the co-op shots).
        typeof(LauncherPage).GetMethod("Sectionize", Private)!.Invoke(page, null);
        var content = (UIElement)page.Content; page.Content = null;
        foreach (var section in Logical(content).OfType<AdvancedSection>().Where(s => s.IsVisible || s.Visibility == Visibility.Visible))
            section.Rows.Visibility = Visibility.Visible;
        var root = new Border { Child = content, Width = Width, Background = new SolidColorBrush(shade) };
        root.SetResourceReference(TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
        root.Measure(new Size(Width, double.PositiveInfinity));
        var height = (int)Math.Ceiling(Math.Min(root.DesiredSize.Height, 4000));
        root.Height = height;
        root.Measure(new Size(Width, height)); root.Arrange(new Rect(0, 0, Width, height)); root.UpdateLayout();
        foreach (var control in Descendants(root).OfType<FrameworkElement>().Where(c => c is Wpf.Ui.Controls.Button && c.IsVisible && c.ActualWidth > 0))
        {
            var bounds = control.TransformToAncestor(root).TransformBounds(new Rect(control.RenderSize));
            if (bounds.Left < 0 || bounds.Right > Width + 0.5) throw new InvalidOperationException("Host tab control clipped: " + name);
        }
        var bitmap = new RenderTargetBitmap(Width, height, 96, 96, PixelFormats.Pbgra32);
        bitmap.Render(root);
        var png = new PngBitmapEncoder();
        png.Frames.Add(BitmapFrame.Create(bitmap));
        using var file = File.Create(Path.Combine(output, name));
        png.Save(file);
    }

    private static IEnumerable<DependencyObject> Descendants(DependencyObject node)
    {
        yield return node;
        for (var i = 0; i < VisualTreeHelper.GetChildrenCount(node); i++)
            foreach (var child in Descendants(VisualTreeHelper.GetChild(node, i))) yield return child;
    }
}
