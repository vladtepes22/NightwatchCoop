using System.IO;
using System.Reflection;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using BloodborneLauncher.Core;
using BloodborneLauncher.Views;

/// <summary>The Host tab's party types "Online" and "Local" (user, 10 Dec 2026; work/renders/host-tab/README.md), drawn
/// off-screen from the real PlayPage: Online (the Online features switch beside Max invaders, the relay option under
/// Advanced), Online with online features off (the relay option off and greyed), Local, and the Join tab's advanced options
/// (its own Online features switch and the same relay option). Nothing connects or opens.</summary>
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
            Shot(output, $"{look}-online.png", shade, Page(settings, "host", HostTypes.Online, online: true));
            Shot(output, $"{look}-online-features-off.png", shade, Page(settings, "host", HostTypes.Online, online: false));
            Shot(output, $"{look}-local.png", shade, Page(settings, "host", HostTypes.Lan, online: true));
            Shot(output, $"{look}-join-advanced.png", shade, Page(settings, "join", HostTypes.Online, online: true));
            count += 4;
        }
        settings.Set("party_mode", "host");
        settings.Set(BloodborneLauncher.Core.Online.OnlineService.SettingKey, true);
        if (Directory.Exists(config)) Directory.Delete(config, true);
        Console.WriteLine($"host tab renders: {count}");
    }

    /// <summary>The page for a mode and a type, with online features on or off (the stored relay choice stays on).</summary>
    private static PlayPage Page(LauncherSettings settings, string mode, string type, bool online)
    {
        settings.Set("party_mode", mode);
        settings.Set(HostTypes.TypeKey, type);
        settings.Set(BloodborneLauncher.Core.Online.OnlineService.SettingKey, online);
        settings.Remove(BloodborneLauncher.Core.Online.RelayOption.Key);
        var page = new PlayPage(true);
        foreach (var name in new[] { "ShowMode", "UpdateInvite" })
            typeof(PlayPage).GetMethod(name, Private)!.Invoke(page, null);
        // A switch's checked look does not render off-screen: its state is checked here instead.
        Wpf.Ui.Controls.ToggleSwitch Toggle(string field) => (Wpf.Ui.Controls.ToggleSwitch)typeof(PlayPage).GetField(field, Private)!.GetValue(page)!;
        var relay = Toggle("_relay");
        if (relay.IsChecked != online || relay.IsEnabled != online || Toggle("_onlineHost").IsChecked != online || Toggle("_onlineJoin").IsChecked != online)
            throw new InvalidOperationException($"switches with online features {online}: relay {relay.IsChecked}/{relay.IsEnabled}");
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
        // Sectionize without Loaded: no timers, listeners, network calls or windows (as the co-op shots).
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
