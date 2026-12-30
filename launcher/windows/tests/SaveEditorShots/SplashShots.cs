using System.IO;
using System.Reflection;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using BloodborneLauncher.Core;
using BloodborneLauncher.Views;
using L = BloodborneLauncher.Core.Localization;

/// <summary>The boot splash (Views/SplashWindow) drawn off-screen from the real window: without a shader count, at the start
/// of one, mid-way, after it, and mid-way in every language (a text wider than the card fails). Nothing opens.</summary>
internal static class SplashShots
{
    internal static void Run(string output)
    {
        var none = Shot(output, "splash-none.png", new ShaderCount?[] { null });
        Shot(output, "splash-preparing.png", Preparing);
        Shot(output, "splash-preparing-list.png", Preparing, new ShaderCount(1400, 2110, true, DateTime.UtcNow, true));
        Shot(output, "splash-start.png", new ShaderCount(0, 941, true, DateTime.UtcNow));
        Shot(output, "splash-early.png", Preparing, new ShaderCount(37, 941, true, DateTime.UtcNow));
        Shot(output, "splash-done.png", new ShaderCount(941, 941, true, DateTime.UtcNow));
        var card = Shot(output, "splash-mid.png", new ShaderCount(412, 941, true, DateTime.UtcNow));
        Shot(output, "splash-thousands.png", new ShaderCount(3127, 3764, true, DateTime.UtcNow));
        var after = Shot(output, "splash-after.png", new ShaderCount(412, 941, true, DateTime.UtcNow), new ShaderCount(941, 941, false, DateTime.UtcNow));
        if (none.Height != after.Height || none.Y != after.Y) throw new InvalidOperationException($"the splash does not go back: {none} / {after}");
        if (Math.Abs((none.Y + none.Height / 2) - (card.Y + card.Height / 2)) > 0.5) throw new InvalidOperationException($"the card's centre moved: {none} / {card}");
        foreach (var language in L.Languages.Where(l => l.Code != "en"))
        {
            L.Initialize(language.Code);
            Shot(output, $"splash-{language.Code}-preparing.png", Preparing);
            Shot(output, $"splash-{language.Code}.png", new ShaderCount(3127, 3764, true, DateTime.UtcNow));
        }
        L.Initialize("en");
        // The sizes Windows' display scaling gives: 200 %, English and the longest text.
        Shot(output, "splash-preparing-200.png", 2, Preparing);
        Shot(output, "splash-early-200.png", 2, Preparing, new ShaderCount(37, 941, true, DateTime.UtcNow));
        Shot(output, "splash-mid-200.png", 2, new ShaderCount(412, 941, true, DateTime.UtcNow));
        Shot(output, "splash-done-200.png", 2, new ShaderCount(941, 941, true, DateTime.UtcNow));
        L.Initialize("fr");
        Shot(output, "splash-fr-preparing-200.png", 2, Preparing);
        Shot(output, "splash-fr-200.png", 2, new ShaderCount(3127, 3764, true, DateTime.UtcNow));
        L.Initialize("en");
        Console.WriteLine($"splash renders: {Directory.GetFiles(output, "splash-*.png").Length}; card without a bar {none}, with it {card}");
    }

    private static ShaderCount Preparing => new(0, 0, true, DateTime.UtcNow, true);

    private static Rect Shot(string output, string name, params ShaderCount?[] counts) => Shot(output, name, 1, counts);

    /// <summary>Draws the splash after these counts; the card's place in the window.</summary>
    private static Rect Shot(string output, string name, int scale, params ShaderCount?[] counts)
    {
        var window = (SplashWindow)Activator.CreateInstance(typeof(SplashWindow), BindingFlags.Instance | BindingFlags.NonPublic, null,
            new object[] { () => true }, null)!;
        var root = (FrameworkElement)window.Content; window.Content = null;
        foreach (var count in counts) window.ShowCount(count, animate: false);
        // The GIF's first frame, set by hand: animations do not run off-screen.
        var picture = Descendants(root).OfType<Image>().Single();
        var gif = BitmapDecoder.Create(new Uri("pack://application:,,,/Nightwatch Co-op;component/Assets/red_moon_splash.gif"), BitmapCreateOptions.None, BitmapCacheOption.OnLoad);
        picture.Source = gif.Frames[^1];
        root.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
        root.Arrange(new Rect(root.DesiredSize)); root.UpdateLayout();
        foreach (var text in Descendants(root).OfType<TextBlock>())
        {
            text.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
            if (text.DesiredSize.Width > 316) throw new InvalidOperationException($"{name}: \"{text.Text}\" is {text.DesiredSize.Width:0} wide, the card has 316");
        }
        root.InvalidateMeasure(); root.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
        root.Arrange(new Rect(root.DesiredSize)); root.UpdateLayout();
        var card = Descendants(root).OfType<Border>().First(b => b.Child is StackPanel);
        var place = card.TransformToAncestor(root).TransformBounds(new Rect(card.RenderSize));
        // On a grey desktop, so the window's transparent room shows.
        var size = root.RenderSize;
        var back = new DrawingVisual();
        using (var dc = back.RenderOpen()) dc.DrawRectangle(new SolidColorBrush(Color.FromRgb(0x50, 0x54, 0x5A)), null, new Rect(size));
        var bitmap = new RenderTargetBitmap((int)Math.Ceiling(size.Width) * scale, (int)Math.Ceiling(size.Height) * scale, 96 * scale, 96 * scale, PixelFormats.Pbgra32);
        bitmap.Render(back); bitmap.Render(root);
        var png = new PngBitmapEncoder(); png.Frames.Add(BitmapFrame.Create(bitmap));
        using (var file = File.Create(Path.Combine(output, name))) png.Save(file);
        window.Close();
        return place;
    }

    private static IEnumerable<DependencyObject> Descendants(DependencyObject node)
    {
        yield return node;
        for (var i = 0; i < VisualTreeHelper.GetChildrenCount(node); i++)
            foreach (var child in Descendants(VisualTreeHelper.GetChild(node, i))) yield return child;
    }
}
