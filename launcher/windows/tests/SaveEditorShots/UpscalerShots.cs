using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using BloodborneLauncher.Core;
using BloodborneLauncher.Views;

/// <summary>The Graphics page's Upscaler group off-screen (the real page), plus the Method list opened beside it: a popup does
/// not render off-screen, so the list is drawn from the same Choices.Upscalers items the combo box holds (label and note).</summary>
internal static class UpscalerShots
{
    internal static void Run(string output)
    {
        Directory.CreateDirectory(output);
        var config = Path.Combine(Path.GetTempPath(), "nw-upscaler-" + Guid.NewGuid().ToString("N"));
        Environment.SetEnvironmentVariable("BB_LAUNCHER_CONFIG_DIR", config);
        var settings = Workspace.Current.Settings;
        settings.Set("ui_theme", "default");
        LauncherTheme.Apply(settings, true);
        var shade = LauncherTheme.ShadeColour(settings);
        // The saved FSR 3.1 survives the page opening (the page used to turn it into FSR).
        var ini = Workspace.Current.Ini; ini.Set("upscaler", "fsr3");
        var page = new GraphicsPage();
        if (ini.Get("upscaler") != "fsr3") throw new InvalidOperationException("Graphics page rewrote fsr3 to " + ini.Get("upscaler"));
        var combo = Descendants(page).OfType<ComboBox>().First(c => c.Items.OfType<ComboBoxItem>().Any(i => (string?)i.Tag == "fsr3"));
        var shown = combo.Items.OfType<ComboBoxItem>().Select(c => (string)c.Content).ToArray();
        Console.WriteLine("Method list: " + string.Join(" | ", shown));

        var list = new StackPanel { Width = 360, Margin = new Thickness(12) };
        list.Children.Add(new TextBlock { Text = "Method", FontSize = 14, Margin = new Thickness(0, 0, 0, 6) });
        foreach (var c in combo.Items.OfType<ComboBoxItem>())
        {
            var selected = (string?)c.Tag == "fsr3";
            list.Children.Add(new Border
            {
                Padding = new Thickness(12, 7, 12, 7), CornerRadius = new CornerRadius(4), Margin = new Thickness(0, 1, 0, 1),
                Background = new SolidColorBrush(selected ? Color.FromArgb(60, 255, 255, 255) : Color.FromArgb(20, 255, 255, 255)),
                Child = new TextBlock { Text = (string)c.Content, FontSize = 14 },
            });
        }
        var root = new Border { Child = list, Width = 384, Background = new SolidColorBrush(shade) };
        root.SetResourceReference(TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
        root.Measure(new Size(384, double.PositiveInfinity));
        var h = (int)Math.Ceiling(root.DesiredSize.Height);
        root.Measure(new Size(384, h)); root.Arrange(new Rect(0, 0, 384, h)); root.UpdateLayout();
        var bitmap = new RenderTargetBitmap(384, h, 96, 96, PixelFormats.Pbgra32);
        bitmap.Render(root);
        var png = new PngBitmapEncoder(); png.Frames.Add(BitmapFrame.Create(bitmap));
        using (var s = File.Create(Path.Combine(output, "upscaler-list.png"))) png.Save(s);
        if (Directory.Exists(config)) Directory.Delete(config, true);
    }

    private static IEnumerable<DependencyObject> Descendants(DependencyObject node)
    {
        yield return node;
        foreach (var child in LogicalTreeHelper.GetChildren(node).OfType<DependencyObject>())
            foreach (var deeper in Descendants(child)) yield return deeper;
    }
}
