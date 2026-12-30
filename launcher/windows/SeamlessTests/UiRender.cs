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
                // A new Application queues its start-up (OnStartup, then the main window) on the dispatcher, which a check
                // below runs: taken off the queue here, so that no window can open.
                var queued = new List<System.Windows.Threading.DispatcherOperation>();
                void Queued(object sender, System.Windows.Threading.DispatcherHookEventArgs e) => queued.Add(e.Operation);
                var hooks = System.Windows.Threading.Dispatcher.CurrentDispatcher.Hooks;
                hooks.OperationPosted += Queued;
                var app = new BloodborneLauncher.App();
                hooks.OperationPosted -= Queued;
                if (queued.Count == 0 || !queued.All(o => o.Abort()))
                    throw new InvalidOperationException("The application's start-up could not be taken off the queue.");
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

                // A dropped page leaves nothing behind: 20 of each, none still on an event or alive after a collection.
                {
                    var ws = BloodborneLauncher.Core.Workspace.Current;
                    // Nothing of this goes out on the network or asks anything: solo, online features off, no Nocturne news.
                    ws.Settings.Set("party_mode", "");
                    ws.Settings.Set(BloodborneLauncher.Core.Online.OnlineService.SettingKey, false);
                    typeof(ModsPage).GetField("_newsChecked", System.Reflection.BindingFlags.Static | System.Reflection.BindingFlags.NonPublic)!
                        .SetValue(null, true);
                    static int Handlers(Type type, object? of, string name) =>
                        (type.GetField(name, System.Reflection.BindingFlags.Instance | System.Reflection.BindingFlags.Static |
                            System.Reflection.BindingFlags.NonPublic)!.GetValue(of) as Delegate)?.GetInvocationList().Length ?? 0;
                    int[] Count() => new[] { "PortChanged", "GameStateChanged", "TrophiesChanged", "GameOutput", "OutputCleared", "UpdateStateChanged" }
                        .Select(name => Handlers(typeof(BloodborneLauncher.Core.Workspace), ws, name))
                        .Append(Handlers(typeof(BloodborneLauncher.Core.MapPrep), null, "Changed"))
                        .Append(Handlers(typeof(ModsPage), null, "SwitchChanged")).ToArray();
                    var subscribed = Count();
                    var dropped = new List<(string Name, WeakReference Page)>();
                    [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.NoInlining)]
                    void Drop(Type type)
                    {
                        var page = (LauncherPage)Activator.CreateInstance(type)!;
                        page.RaiseEvent(new RoutedEventArgs(FrameworkElement.LoadedEvent));
                        page.Retire();
                        dropped.Add((type.Name, new WeakReference(page)));
                    }
                    foreach (var type in new[] { typeof(PlayPage), typeof(ControlsPage), typeof(GraphicsPage), typeof(EnginePage),
                                 typeof(DisplayPage), typeof(CheatsPage), typeof(TrophiesPage), typeof(SettingsPage), typeof(ModsPage),
                                 typeof(OutputPage), typeof(MorePage), typeof(WorkshopPage) })
                        for (var i = 0; i < 20; i++) Drop(type);
                    if (!Count().SequenceEqual(subscribed))
                        throw new InvalidOperationException($"Dropped pages stay subscribed: {string.Join(",", subscribed)} -> {string.Join(",", Count())}");
                    // Work a page had started (checks, save lookups) holds it until it ends; the newest of a kind may be held by WPF.
                    string Alive() => string.Join(", ", dropped.Where(d => d.Page.IsAlive).GroupBy(d => d.Name).Where(g => g.Count() > 1).Select(g => $"{g.Key} {g.Count()}"));
                    var until = DateTime.UtcNow.AddSeconds(60);
                    while (true)
                    {
                        var frame = new System.Windows.Threading.DispatcherFrame();
                        var wait = new System.Windows.Threading.DispatcherTimer { Interval = TimeSpan.FromMilliseconds(500) };
                        wait.Tick += (_, _) => { wait.Stop(); frame.Continue = false; };
                        wait.Start();
                        System.Windows.Threading.Dispatcher.PushFrame(frame);
                        GC.Collect(); GC.WaitForPendingFinalizers(); GC.Collect();
                        if (Alive().Length == 0) break;
                        if (DateTime.UtcNow > until) throw new InvalidOperationException("Dropped pages are still alive: " + Alive());
                    }
                    Console.WriteLine($"PASS: {dropped.Count} dropped pages left no handler behind, {dropped.Count(d => d.Page.IsAlive)} still alive");

                    // Play stays and takes bbport.ini's new values into its rows, writing none back.
                    ws.Settings.Set("party_mode", "host");
                    var play = new PlayPage();
                    ws.Ini.Set("party_invaders", "1");
                    ws.Ini.Set("party_rot", "1");
                    if (!play.RefreshIni()) throw new InvalidOperationException("Play was to be built again.");
                    var on = LauncherPage.Under(play).OfType<Wpf.Ui.Controls.ToggleSwitch>().Count(t => t.IsChecked == true);
                    ws.Ini.Set("party_invaders", "0");
                    ws.Ini.Set("party_rot", "0");
                    play.RefreshIni();
                    var off = LauncherPage.Under(play).OfType<Wpf.Ui.Controls.ToggleSwitch>().Count(t => t.IsChecked == true);
                    if (on - off != 2 || ws.Ini.Get("party_invaders") != "0" || ws.Ini.Get("party_rot") != "0")
                        throw new InvalidOperationException($"Play did not take the ini's values ({on} -> {off} on).");
                    play.Retire();
                    Console.WriteLine("PASS: Play shows the ini's new values without being built again");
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
