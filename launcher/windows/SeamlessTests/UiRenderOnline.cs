using System.IO;
using System.Net;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online.Lobby;
using BloodborneLauncher.Views;

/// <summary>--render-online-ui &lt;folder&gt;: the Host tab's lobby line in three states and the connection check's result
/// with the router tip, drawn off-screen with the launcher's own theme.</summary>
internal static class UiRenderOnline
{
    public static void Run(string directory)
    {
        Exception? failure = null;
        var thread = new Thread(() =>
        {
            try
            {
                SynchronizationContext.SetSynchronizationContext(new System.Windows.Threading.DispatcherSynchronizationContext());
                Directory.CreateDirectory(directory);
                var app = new BloodborneLauncher.App();
                app.InitializeComponent();
                BloodborneLauncher.Core.Workspace.Current.Settings.Set("party_mode", "host");
                var states = new (string Name, string? Text)[]
                {
                    ("guest-named", LobbyHostRules.HostLine(true, "guest", "Ashwyn", false, false, null, 0, 0, false)),
                    ("guest-unnamed", LobbyHostRules.HostLine(true, "guest", "", false, false, null, 0, 0, false)),
                    ("host-not-listed", LobbyHostRules.HostLine(true, "host", "", false, false, null, 0, 0, false)),
                    ("appear-offline", LobbyHostRules.HostLine(true, "host", "", true, false, null, 0, 0, false)),
                };
                foreach (var (name, text) in states)
                {
                    var page = new PlayPage();
                    page.RaiseEvent(new RoutedEventArgs(FrameworkElement.LoadedEvent));
                    var line = (TextBlock)typeof(PlayPage).GetField("_lobbyHostLine", System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Instance)!.GetValue(page)!;
                    LauncherPage.SetHint(line, text);
                    Save(directory, "host-tab-lobby-line-" + name, (ScrollViewer)page.Content, page, line);
                }
                var sym = new NatReport(NatKind.Symmetric, 9307, true, new IPEndPoint(IPAddress.Parse("203.0.113.5"), 40001), 2, 2);
                var lines = HostCheck.Lines(sym, new UpnpReport(UpnpState.NoRouter, ""), RouterOutside.Unknown, true);
                var box = new TextBlock { Text = string.Join("\n", lines), TextWrapping = TextWrapping.Wrap, Margin = new Thickness(20), FontSize = 14 };
                var surface = new Border { Background = new SolidColorBrush(Color.FromRgb(32, 32, 36)), Child = box };
                surface.SetResourceReference(System.Windows.Documents.TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
                Render(surface, 640, 360, Path.Combine(directory, "connection-check-router-tip.png"));
                BroadcastTests.Render(directory);  // the owner's broadcast banner, both themes
            }
            catch (Exception e) { failure = e; }
        });
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
        thread.Join();
        if (failure != null) throw new InvalidOperationException("online UI render failed", failure);
        Console.WriteLine("PASS: online UI render");
    }

    private static void Save(string directory, string name, ScrollViewer scroll, PlayPage page, FrameworkElement focus)
    {
        page.Content = null;
        var surface = new Border { Background = new SolidColorBrush(Color.FromRgb(24, 24, 28)), Child = scroll };
        surface.SetResourceReference(System.Windows.Documents.TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
        surface.Measure(new Size(920, 760));
        surface.Arrange(new Rect(0, 0, 920, 760));
        surface.UpdateLayout();
        // scroll the line into view
        if (focus.Visibility == Visibility.Visible)
        {
            var y = focus.TransformToAncestor((Visual)scroll.Content).Transform(new Point(0, 0)).Y;
            scroll.ScrollToVerticalOffset(Math.Max(0, y - 260));
            surface.UpdateLayout();
        }
        Render(surface, 920, 760, Path.Combine(directory, name + ".png"));
    }

    private static void Render(FrameworkElement surface, int w, int h, string file)
    {
        surface.Measure(new Size(w, h));
        surface.Arrange(new Rect(0, 0, w, h));
        surface.UpdateLayout();
        var image = new RenderTargetBitmap(w, h, 96, 96, PixelFormats.Pbgra32);
        image.Render(surface);
        var encoder = new PngBitmapEncoder();
        encoder.Frames.Add(BitmapFrame.Create(image));
        using var output = File.Create(file);
        encoder.Save(output);
    }
}
