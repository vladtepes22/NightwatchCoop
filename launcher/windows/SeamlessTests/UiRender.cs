using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using BloodborneLauncher.Views;

internal static class UiRender
{
    public static void Check(string directory)
    {
        Exception? failure = null;
        var thread = new Thread(() =>
        {
            try
            {
                // Async work a page starts resumes on this thread (as in the launcher), not on a pool thread.
                SynchronizationContext.SetSynchronizationContext(new System.Windows.Threading.DispatcherSynchronizationContext());
                Directory.CreateDirectory(directory);
                var app = new BloodborneLauncher.App();
                app.InitializeComponent();
                // Each mode shows its own rows: Host and Join their party rows, single player only the saves.
                foreach (var (mode, name) in new[] { ("host", "host"), ("join", "join"), ("", "single") })
                {
                    BloodborneLauncher.Core.Workspace.Current.Settings.Set("party_mode", mode);
                    var page = new PlayPage();
                    page.RaiseEvent(new RoutedEventArgs(FrameworkElement.LoadedEvent));
                    var scroll = (ScrollViewer)page.Content;
                    page.Content = null;
                    var surface = new Border { Background = new SolidColorBrush(Color.FromRgb(24, 24, 28)), Child = scroll };
                    surface.SetResourceReference(System.Windows.Documents.TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
                    surface.Measure(new Size(920, 760));
                    surface.Arrange(new Rect(0, 0, 920, 760));
                    surface.UpdateLayout();
                    // Join's Party tab is the lobby and fits one screen; the header, game card and tab bar alone are about 440 high,
                    // so a party section that did not lay out stays under 550 (host 798, join 679 when last measured).
                    if (mode.Length > 0 && scroll.ExtentHeight < 550) throw new InvalidOperationException($"Party settings did not lay out ({mode}: extent {scroll.ExtentHeight:0}).");
                    foreach (var (label, fraction) in new[] { ("party", 0.0), ("rules", 0.5), ("saves", 1.0) })
                    {
                        scroll.ScrollToVerticalOffset(scroll.ScrollableHeight * fraction);
                        surface.UpdateLayout();
                        var image = new RenderTargetBitmap(920, 760, 96, 96, PixelFormats.Pbgra32);
                        image.Render(surface);
                        var encoder = new PngBitmapEncoder();
                        encoder.Frames.Add(BitmapFrame.Create(image));
                        using var output = File.Create(Path.Combine(directory, $"seamless-{name}-{label}.png"));
                        encoder.Save(output);
                    }
                }
                Console.WriteLine("PASS: seamless settings render for host, join and single player without showing a window");

                // A page built in another's place (bbport.ini changed by the game) is where the player left it.
                {
                    static (LauncherPage, ScrollViewer, Border) Lay(LauncherPage page)
                    {
                        page.RaiseEvent(new RoutedEventArgs(FrameworkElement.LoadedEvent));
                        var scroll = FindScroll(page.Content) ?? throw new InvalidOperationException("No scroller.");
                        var content = (UIElement)page.Content;
                        page.Content = null;
                        var surface = new Border { Child = content };
                        surface.Measure(new Size(920, 500));
                        surface.Arrange(new Rect(0, 0, 920, 500));
                        surface.UpdateLayout();
                        return (page, scroll, surface);
                    }
                    var (before, oldScroll, oldSurface) = Lay(new GraphicsPage());
                    var closed = before.View();
                    if (closed.Open.Length == 0) throw new InvalidOperationException("The page has no Advanced section to keep open.");
                    before.ApplyView(closed with { Open = closed.Open.Select(_ => true).ToArray() });
                    oldSurface.UpdateLayout();
                    oldScroll.ScrollToVerticalOffset(oldScroll.ScrollableHeight * 0.7);
                    oldSurface.UpdateLayout();
                    var view = before.View();
                    var (after, newScroll, newSurface) = Lay(new GraphicsPage());
                    after.ApplyView(view);
                    newSurface.UpdateLayout();
                    var kept = after.View();
                    if (view.Scroll < 100 || Math.Abs(kept.Scroll - view.Scroll) > 1 || !kept.Open.SequenceEqual(view.Open))
                        throw new InvalidOperationException($"A rebuilt page lost its place: {view.Scroll:0} -> {kept.Scroll:0}.");
                    Console.WriteLine($"PASS: a rebuilt page keeps its scroll ({kept.Scroll:0}) and {kept.Open.Length} open sections");
                }

                // The other settings pages build and lay out too (their first and last screen).
                foreach (var type in new[] { typeof(DisplayPage), typeof(GraphicsPage), typeof(ControlsPage), typeof(TrophiesPage),
                             typeof(SettingsPage), typeof(ModsPage), typeof(CheatsPage), typeof(EnginePage) })
                {
                    var page = (LauncherPage)Activator.CreateInstance(type)!;
                    page.RaiseEvent(new RoutedEventArgs(FrameworkElement.LoadedEvent));
                    var content = (UIElement)page.Content;
                    var scroll = FindScroll(content) ?? throw new InvalidOperationException($"{type.Name} has no scroller.");
                    page.Content = null;
                    var surface = new Border { Background = new SolidColorBrush(Color.FromRgb(24, 24, 28)), Child = content };
                    surface.SetResourceReference(System.Windows.Documents.TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
                    surface.Measure(new Size(920, 760));
                    surface.Arrange(new Rect(0, 0, 920, 760));
                    surface.UpdateLayout();
                    foreach (var (label, fraction) in new[] { ("top", 0.0), ("end", 1.0) })
                    {
                        scroll.ScrollToVerticalOffset(scroll.ScrollableHeight * fraction);
                        surface.UpdateLayout();
                        var image = new RenderTargetBitmap(920, 760, 96, 96, PixelFormats.Pbgra32);
                        image.Render(surface);
                        var encoder = new PngBitmapEncoder();
                        encoder.Frames.Add(BitmapFrame.Create(image));
                        using var output = File.Create(Path.Combine(directory, $"{type.Name}-{label}.png"));
                        encoder.Save(output);
                    }
                }
                Console.WriteLine("PASS: every settings page renders");

                // The Settings page with the Discord status on: its preview card and what it shows (the example game).
                {
                    var s = BloodborneLauncher.Core.Workspace.Current.Settings;
                    foreach (var key in new[] { "discord_status_on", "discord_show_place" })
                        s.Set(key, true);
                    var page = new SettingsPage();
                    page.RaiseEvent(new RoutedEventArgs(FrameworkElement.LoadedEvent));
                    var content = (UIElement)page.Content;
                    page.Content = null;
                    var surface = new Border { Background = new SolidColorBrush(Color.FromRgb(24, 24, 28)), Child = content };
                    surface.SetResourceReference(System.Windows.Documents.TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
                    surface.Measure(new Size(920, 760));
                    surface.Arrange(new Rect(0, 0, 920, 760));
                    surface.UpdateLayout();
                    var image = new RenderTargetBitmap(920, 760, 96, 96, PixelFormats.Pbgra32);
                    image.Render(surface);
                    var encoder = new PngBitmapEncoder();
                    encoder.Frames.Add(BitmapFrame.Create(image));
                    using var output = File.Create(Path.Combine(directory, "SettingsPage-discord.png"));
                    encoder.Save(output);
                    foreach (var key in new[] { "discord_status_on", "discord_show_place" })
                        s.Set(key, false);
                }
                Console.WriteLine("PASS: the Discord status settings render with their preview");

                // The Eldritch theme over the Modern layout's glass, with its art behind the Co-op page.
                Application.Current.Resources.MergedDictionaries.Add(new ResourceDictionary
                {
                    Source = new Uri("pack://application:,,,/Nightwatch Co-op;component/Themes/Glass.xaml", UriKind.Absolute),
                });
                var settings = BloodborneLauncher.Core.Workspace.Current.Settings;
                settings.Set("party_mode", "host");
                foreach (var (theme, pageType) in new[] { ("default", typeof(PlayPage)), ("eldritch", typeof(PlayPage)),
                             ("eldritch", typeof(PlayPage)), ("eldritch", typeof(TrophiesPage)) })
                {
                    settings.Set("ui_theme", theme);
                    LauncherTheme.Apply(settings, glass: true);
                    var art = new EldritchArt();
                    art.Show(LauncherTheme.Eldritch(settings));
                    var page = (LauncherPage)Activator.CreateInstance(pageType)!;
                    page.RaiseEvent(new RoutedEventArgs(FrameworkElement.LoadedEvent));
                    var content = (UIElement)page.Content;
                    page.Content = null;
                    var surface = new Grid();
                    surface.SetResourceReference(Panel.BackgroundProperty, "WindowBaseBrush");
                    surface.SetResourceReference(System.Windows.Documents.TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
                    surface.SetResourceReference(System.Windows.Documents.TextElement.FontFamilyProperty, "UiFont");
                    surface.Children.Add(art);
                    surface.Children.Add(new Border { Margin = new Thickness(0, 60, 0, 0), Child = content });
                    surface.Measure(new Size(1280, 800));
                    surface.Arrange(new Rect(0, 0, 1280, 800));
                    surface.UpdateLayout();
                    var image = new RenderTargetBitmap(1280, 800, 96, 96, PixelFormats.Pbgra32);
                    image.Render(surface);
                    var encoder = new PngBitmapEncoder();
                    encoder.Frames.Add(BitmapFrame.Create(image));
                    using var output = File.Create(Path.Combine(directory, $"theme-{theme}-{pageType.Name}.png"));
                    encoder.Save(output);
                    art.Show(false);
                }
                settings.Set("ui_theme", "default");
                Console.WriteLine("PASS: the Eldritch theme renders with its art");
            }
            catch (Exception error) { failure = error; }
        });
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
        thread.Join();
        if (failure != null) throw new InvalidOperationException("Launcher rendering failed", failure);
    }

    private static ScrollViewer? FindScroll(object at) => at as ScrollViewer ??
        (at is DependencyObject parent ? LogicalTreeHelper.GetChildren(parent).Cast<object>().Select(FindScroll).FirstOrDefault(s => s != null) : null);
}
