using System.IO;
using System.Reflection;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using BloodborneLauncher.Core;
using BloodborneLauncher.Views;

/// <summary>The Host tab's party types "Online" and "VPN / LAN" (user, 10 Dec 2026; work/renders/host-tab/README.md), drawn
/// off-screen from the real PlayPage: Online, Online after Connect anyway (the Nightwatch VPN route), VPN / LAN, and the
/// question Connect asks first. The VPN's state is set on the page (PreviewVpn): nothing connects, installs or opens.</summary>
internal static class HostTabShots
{
    private const BindingFlags Private = BindingFlags.Instance | BindingFlags.NonPublic;
    private const int Width = 820;

    internal static void Run(string output)
    {
        Directory.CreateDirectory(output);
        var config = Path.Combine(Path.GetTempPath(), "nw-host-tab-" + Guid.NewGuid().ToString("N"));
        Environment.SetEnvironmentVariable("BB_LAUNCHER_CONFIG_DIR", config);
        var settings = Workspace.Current.Settings;
        settings.Set("party_stun", "off");
        settings.Set("party_name", "Example");
        settings.Set("party_mode", "host");
        var count = 0;
        foreach (var (theme, look) in new[] { ("default", "classic"), ("eldritch", "eldritch") })
        {
            settings.Set("ui_theme", theme);
            settings.Set("ui_theme_colour", "");
            LauncherTheme.Apply(settings, true);
            var shade = LauncherTheme.ShadeColour(settings);
            Shot(output, $"{look}-online.png", shade, Page(settings, HostTypes.Online, vpnRoute: false));
            Shot(output, $"{look}-online-connect-anyway.png", shade, Page(settings, HostTypes.Online, vpnRoute: true));
            Shot(output, $"{look}-vpn-lan.png", shade, Page(settings, HostTypes.Lan, vpnRoute: false));
            PromptShot(output, $"{look}-connect-question.png", shade);
            count += 4;
        }
        if (Directory.Exists(config)) Directory.Delete(config, true);
        Console.WriteLine($"host tab renders: {count}");
    }

    /// <summary>The page for a type; on the VPN route after Connect anyway, the tunnel up. The Nightwatch VPN is installed
    /// in every shot (the row shows Uninstall).</summary>
    private static PlayPage Page(LauncherSettings settings, string type, bool vpnRoute)
    {
        settings.Set(HostTypes.TypeKey, type);
        settings.Set(HostTypes.RouteKey, vpnRoute ? "1" : "0");
        settings.Set(HostTypes.WhyKey, HostTypes.WhyPlayer);
        var page = new PlayPage(vpnRoute) { PreviewVpn = (true, vpnRoute) };
        foreach (var name in new[] { "ShowMode", "UpdateInvite", "UpdateVpn" })
            typeof(PlayPage).GetMethod(name, Private)!.Invoke(page, null);
        return page;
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
        Clipped(root, Width, name);
        var bitmap = new RenderTargetBitmap(Width, height, 96, 96, PixelFormats.Pbgra32);
        bitmap.Render(root);
        Save(bitmap, Path.Combine(output, name));
    }

    /// <summary>The question Connect asks (Prompt.Choose, PlayPage.ConnectQuestion), its card alone on the theme's shade.</summary>
    private static void PromptShot(string output, string name, Color shade)
    {
        var (title, text, choices) = PlayPage.ConnectQuestion;
        var ctor = typeof(Prompt).GetConstructors(Private).Single();
        var prompt = (Prompt)ctor.Invoke(new object?[] { title, text, Array.Empty<Prompt.Field>(), "", false, choices, null, null });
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
        Clipped(root, width, name);
        var bitmap = new RenderTargetBitmap(width, height, 96, 96, PixelFormats.Pbgra32);
        bitmap.Render(root);
        Save(bitmap, Path.Combine(output, name));
        prompt.Close();
    }

    /// <summary>A button that sticks out of the picture is a layout bug, not a render.</summary>
    private static void Clipped(FrameworkElement root, int width, string name)
    {
        foreach (var control in Descendants(root).OfType<FrameworkElement>().Where(c => c is Wpf.Ui.Controls.Button && c.IsVisible && c.ActualWidth > 0))
        {
            var bounds = control.TransformToAncestor(root).TransformBounds(new Rect(control.RenderSize));
            if (bounds.Left < 0 || bounds.Right > width + 0.5) throw new InvalidOperationException("Host tab control clipped: " + name);
        }
    }

    private static void Save(BitmapSource bitmap, string file)
    {
        var png = new PngBitmapEncoder();
        png.Frames.Add(BitmapFrame.Create(bitmap));
        using var stream = File.Create(file);
        png.Save(stream);
    }

    private static IEnumerable<DependencyObject> Descendants(DependencyObject node)
    {
        yield return node;
        for (var i = 0; i < VisualTreeHelper.GetChildrenCount(node); i++)
            foreach (var child in Descendants(VisualTreeHelper.GetChild(node, i))) yield return child;
    }
}
