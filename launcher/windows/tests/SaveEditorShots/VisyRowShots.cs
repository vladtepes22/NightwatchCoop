using System.IO;
using System.Reflection;
using System.Windows;
using System.Windows.Documents;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using BloodborneLauncher.Core;
using BloodborneLauncher.Views;

/// <summary>The rows added for visy's 0.8.3 switches, off-screen from the real pages: the Party page's Preferences tab (cheat
/// watch, "More"), the Mods &amp; patches page (Absolution) and the Engine page (Loading log), each cropped around its row.</summary>
internal static class VisyRowShots
{
    private const BindingFlags Private = BindingFlags.Instance | BindingFlags.NonPublic;
    private const int Width = 820;

    internal static void Run(string output)
    {
        Directory.CreateDirectory(output);
        var config = Path.Combine(Path.GetTempPath(), "nw-visy083-" + Guid.NewGuid().ToString("N"));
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
            var party = new PlayPage(false);
            typeof(PlayPage).GetMethod("ShowTab", Private)!.Invoke(party, new object[] { 3, false });
            Shot(output, $"{look}-party-cheat-watch.png", shade, party, "Log suspicious party vitals (host)");
            Shot(output, $"{look}-mods-absolution.png", shade, new ModsPage(), "Absolution (calm NPCs you hit)");
            settings.Set("load_trace", true);
            Shot(output, $"{look}-engine-loading-log.png", shade, new EnginePage(), "Loading log (stuck loading screen)");
            settings.Set("load_trace", false);
            count += 3;
        }
        if (Directory.Exists(config)) Directory.Delete(config, true);
        Console.WriteLine($"visy 0.8.3 row renders: {count}");
    }

    private static void Shot(string output, string name, Color shade, LauncherPage page, string title)
    {
        typeof(LauncherPage).GetMethod("Sectionize", Private)!.Invoke(page, null);
        var content = (UIElement)page.Content; page.Content = null;
        var root = new System.Windows.Controls.Border { Child = content, Width = Width, Background = new SolidColorBrush(shade) };
        root.SetResourceReference(TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
        root.Measure(new Size(Width, double.PositiveInfinity));
        var height = (int)Math.Ceiling(Math.Min(root.DesiredSize.Height, 12000));
        root.Height = height;
        root.Measure(new Size(Width, height)); root.Arrange(new Rect(0, 0, Width, height)); root.UpdateLayout();
        var row = Descendants(root).OfType<SettingRow>().FirstOrDefault(r => r.Title == title && r.ActualHeight > 0)
                  ?? throw new InvalidOperationException("Row not shown: " + title + " (rows " + Descendants(root).OfType<SettingRow>().Count() + ", visible " + Descendants(root).OfType<SettingRow>().Count(r => r.IsVisible) + ", titled " + Descendants(root).OfType<SettingRow>().Count(r => r.Title == title) + ")");
        var bounds = row.TransformToAncestor(root).TransformBounds(new Rect(row.RenderSize));
        if (bounds.Left < 0 || bounds.Right > Width + 0.5) throw new InvalidOperationException("Row sticks out: " + title);
        var bitmap = new RenderTargetBitmap(Width, height, 96, 96, PixelFormats.Pbgra32);
        bitmap.Render(root);
        var top = (int)Math.Max(0, bounds.Top - 240);
        var bottom = (int)Math.Min(height, bounds.Bottom + 160);
        var crop = new CroppedBitmap(bitmap, new Int32Rect(0, top, Width, bottom - top));
        var png = new PngBitmapEncoder();
        png.Frames.Add(BitmapFrame.Create(crop));
        using var stream = File.Create(Path.Combine(output, name));
        png.Save(stream);
    }

    private static IEnumerable<DependencyObject> Descendants(DependencyObject node)
    {
        yield return node;
        for (var i = 0; i < VisualTreeHelper.GetChildrenCount(node); i++)
            foreach (var child in Descendants(VisualTreeHelper.GetChild(node, i))) yield return child;
    }
}
