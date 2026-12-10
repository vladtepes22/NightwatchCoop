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

/// <summary>"--who-joins": the REAL Host tab as built (user, 10 Dec 2026; DECISIONS "replaces the same day's Who can join
/// selector"): Online without and with a password (no lobby switch, no friends switch, no party code), and VPN / LAN (its
/// lobby switch, the friends switch and New party code, its code line), in Classic and Eldritch, plus the password's
/// tooltip text drawn under its row (a tooltip does not render off-screen). Nothing is saved; no window, game or network.</summary>
internal static class WhoJoinsShots
{
    private const BindingFlags Private = BindingFlags.Instance | BindingFlags.NonPublic;
    private const int Width = 820;

    internal static void Run(string output)
    {
        Directory.CreateDirectory(output);
        Environment.SetEnvironmentVariable("BB_FRIENDS_DEMO", "1");  // the friends rows exist (VPN / LAN shows them)
        var config = System.IO.Path.Combine(System.IO.Path.GetTempPath(), "nw-who-joins-" + Guid.NewGuid().ToString("N"));
        Environment.SetEnvironmentVariable("BB_LAUNCHER_CONFIG_DIR", config);
        var settings = Workspace.Current.Settings;
        settings.Set("party_stun", "off");
        settings.Set("party_name", "Example");
        settings.Set("party_mode", "host");
        settings.Set(HostTypes.RouteKey, "0");
        settings.Set(HostTypes.WhyKey, HostTypes.WhyPlayer);
        var count = 0;
        foreach (var (theme, look) in new[] { ("default", "classic"), ("eldritch", "eldritch") })
        {
            settings.Set("ui_theme", theme);
            settings.Set("ui_theme_colour", "");
            LauncherTheme.Apply(settings, true);
            var shade = LauncherTheme.ShadeColour(settings);
            foreach (var (type, password, name) in new[]
                     {
                         (HostTypes.Online, "", "online"), (HostTypes.Online, "hunter", "online-password"), (HostTypes.Lan, "hunter", "vpn-lan"),
                     })
            {
                settings.Set(HostTypes.TypeKey, type);
                settings.PartyPassword = password;
                Save(Render(new PlayPage(false), shade, tooltip: name == "online-password"), System.IO.Path.Combine(output, $"host-{name}-{look}.png"));
                count++;
            }
        }
        settings.PartyPassword = "";
        if (Directory.Exists(config)) Directory.Delete(config, true);
        Console.WriteLine($"who-joins renders: {count}");
    }

    /// <summary>The page laid out off-screen, cut from the Party type row to the end of the host rows (the code line under
    /// VPN / LAN). <paramref name="tooltip"/>: the password's (i) text drawn under the cut, as it would pop up.</summary>
    private static BitmapSource Render(PlayPage page, Color shade, bool tooltip)
    {
        foreach (var name in new[] { "ShowMode", "UpdateInvite", "UpdateVpn" })
            typeof(PlayPage).GetMethod(name, Private)!.Invoke(page, null);
        typeof(LauncherPage).GetMethod("Sectionize", Private)!.Invoke(page, null);
        var content = (UIElement)page.Content;
        page.Content = null;
        var stack = new StackPanel { Children = { content } };
        var rows = Logical(content).OfType<SettingRow>().ToList();
        var first = rows.First(r => r.Title == L("Party type"));
        var password = rows.First(r => r.Title == L("Password (optional)"));
        if (tooltip)
        {
            var tip = new Border
            {
                Margin = new Thickness(20, 8, 20, 12), Padding = new Thickness(10, 7, 10, 7), CornerRadius = new CornerRadius(6), BorderThickness = new Thickness(1),
                Child = new TextBlock { Text = L("Password (optional)") + " ⓘ  " + password.Info, TextWrapping = TextWrapping.Wrap, FontSize = 12 },
            };
            tip.SetResourceReference(Border.BackgroundProperty, "DialogBackgroundBrush");
            tip.SetResourceReference(Border.BorderBrushProperty, "DialogStrokeBrush");
            stack.Children.Add(tip);
        }
        var root = new Border { Child = stack, Width = Width, Background = new SolidColorBrush(shade) };
        root.SetResourceReference(TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
        root.Measure(new Size(Width, double.PositiveInfinity));
        var height = (int)Math.Ceiling(Math.Min(root.DesiredSize.Height, 6000));
        root.Height = height;
        root.Measure(new Size(Width, height));
        root.Arrange(new Rect(0, 0, Width, height));
        root.UpdateLayout();
        // A switch that is on draws off until its template sees the change (no Loaded off-screen): set it again.
        foreach (var toggle in Descendants(root).OfType<ToggleSwitch>().Where(t => t.IsChecked == true).ToList())
        {
            toggle.IsChecked = false;
            toggle.UpdateLayout();
            toggle.IsChecked = true;
        }
        // Its storyboard moves the knob: let the animation clock run for a moment.
        for (var until = DateTime.UtcNow.AddMilliseconds(600); DateTime.UtcNow < until;)
        {
            System.Windows.Threading.Dispatcher.CurrentDispatcher.Invoke(() => { }, System.Windows.Threading.DispatcherPriority.Background);
            Thread.Sleep(15);
        }
        root.UpdateLayout();
        Clipped(root);
        double Bottom(FrameworkElement e) => e.TransformToAncestor(root).TransformBounds(new Rect(e.RenderSize)).Bottom;
        var top = first.TransformToAncestor(root).TransformBounds(new Rect(first.RenderSize)).Top;
        var hostRows = (FrameworkElement)password.Parent;
        var codes = (FrameworkElement)typeof(PlayPage).GetField("_privateCodes", Private)!.GetValue(page)!;
        var bottom = Bottom(hostRows);
        if (codes.Visibility == Visibility.Visible) bottom = Math.Max(bottom, Bottom(codes));
        var y0 = Math.Max(0, (int)top - 10);
        var y1 = Math.Min(height, (int)Math.Ceiling(bottom) + 1);
        var bitmap = new RenderTargetBitmap(Width, height, 96, 96, PixelFormats.Pbgra32);
        bitmap.Render(root);
        if (!tooltip) return new CroppedBitmap(bitmap, new Int32Rect(0, y0, Width, y1 - y0));
        // The cut, then the tooltip drawn below it.
        var tipTop = (int)stack.Children[1].TransformToAncestor(root).TransformBounds(new Rect(((FrameworkElement)stack.Children[1]).RenderSize)).Top - 8;
        var tipBottom = Math.Min(height, (int)Math.Ceiling(Bottom((FrameworkElement)stack.Children[1])) + 12);
        var part = new CroppedBitmap(bitmap, new Int32Rect(0, y0, Width, y1 - y0));
        var tipPart = new CroppedBitmap(bitmap, new Int32Rect(0, tipTop, Width, tipBottom - tipTop));
        var join = new DrawingVisual();
        using (var dc = join.RenderOpen())
        {
            dc.DrawRectangle(new SolidColorBrush(Color.FromRgb(shade.R, shade.G, shade.B)), null, new Rect(0, 0, Width, part.PixelHeight + tipPart.PixelHeight));
            dc.DrawImage(part, new Rect(0, 0, Width, part.PixelHeight));
            dc.DrawImage(tipPart, new Rect(0, part.PixelHeight, Width, tipPart.PixelHeight));
        }
        var both = new RenderTargetBitmap(Width, part.PixelHeight + tipPart.PixelHeight, 96, 96, PixelFormats.Pbgra32);
        both.Render(join);
        return both;
    }

    private static string L(string text) => BloodborneLauncher.Core.Localization.T(text);

    private static void Clipped(FrameworkElement root)
    {
        foreach (var control in Descendants(root).OfType<FrameworkElement>().Where(c => c is Wpf.Ui.Controls.Button or System.Windows.Controls.ComboBox or ToggleSwitch or Segmented or
                     System.Windows.Controls.TextBox or Wpf.Ui.Controls.PasswordBox && c.ActualWidth > 0 && Shown(c, root)))
        {
            var bounds = control.TransformToAncestor(root).TransformBounds(new Rect(control.RenderSize));
            if (bounds.Left < 0 || bounds.Right > Width + 0.5) throw new InvalidOperationException("who-joins control clipped: " + control);
        }
    }

    /// <summary>Visible up to the root (IsVisible is false off-screen, where nothing is in a window).</summary>
    private static bool Shown(DependencyObject e, DependencyObject root)
    {
        for (var at = e; at != null && at != root; at = VisualTreeHelper.GetParent(at))
            if (at is UIElement { Visibility: not Visibility.Visible }) return false;
        return true;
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
