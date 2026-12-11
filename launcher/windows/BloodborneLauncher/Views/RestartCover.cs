using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Threading;
using BloodborneLauncher.Core;

namespace BloodborneLauncher.Views;

/// <summary>The black window that stands where the game's window was while a join restarts the game
/// (<see cref="RestartCoverRule"/>). It is the launcher's, so it outlives the game; it stays on top of the new game's window
/// until the character is in the world, then hands the keyboard to the game. A click, any key, a launcher window in front
/// or a time limit ends it, so a question behind it is never out of reach.</summary>
public sealed class RestartCover : Window
{
    private readonly DispatcherTimer _timer = new() { Interval = TimeSpan.FromMilliseconds(400) };
    private readonly Stopwatch _shown = Stopwatch.StartNew();
    private readonly Func<bool> _gameRunning;
    private readonly Func<SeamlessSession.Status?> _status;
    private readonly string _installDir;
    private readonly Rect _place;
    private Stopwatch? _started;
    private bool _stoppedSeen;

    /// <summary>A cover is up: the start it covers shows no boot splash (the cover is that start's only screen).</summary>
    public static bool Showing { get; private set; }

    /// <summary>Covers this install's game window; null when it has none to cover (no window, or it is minimized).</summary>
    public static RestartCover? Over(string installDir, string text, Func<bool> gameRunning, Func<SeamlessSession.Status?> status)
    {
        try
        {
            if (GameWindow(installDir) is not { } window || IsIconic(window) || !GetWindowRect(window, out var r)) return null;
            if (r.Right - r.Left < 200 || r.Bottom - r.Top < 150) return null;
            var cover = new RestartCover(installDir, text, new Rect(r.Left, r.Top, r.Right - r.Left, r.Bottom - r.Top), gameRunning, status);
            cover.Show();
            return cover;
        }
        catch (Exception e) when (e is InvalidOperationException or System.ComponentModel.Win32Exception or ExternalException
                                      or DllNotFoundException or EntryPointNotFoundException)
        {
            return null;  // the cover is a nicety: the join goes on without it
        }
    }

    private RestartCover(string installDir, string text, Rect place, Func<bool> gameRunning, Func<SeamlessSession.Status?> status)
    {
        (_installDir, _place, _gameRunning, _status) = (installDir, place, gameRunning, status);
        WindowStyle = WindowStyle.None;
        ResizeMode = ResizeMode.NoResize;
        ShowInTaskbar = false;
        Topmost = true;
        Background = Brushes.Black;
        WindowStartupLocation = WindowStartupLocation.Manual;
        Cursor = Cursors.None;
        Title = "Nightwatch Co-op";
        var lines = new StackPanel { HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
        lines.Children.Add(new TextBlock
        {
            Text = text, Foreground = new SolidColorBrush(Color.FromRgb(0xb8, 0xb0, 0xa0)), FontSize = 22, TextAlignment = TextAlignment.Center,
        });
        lines.Children.Add(new TextBlock
        {
            Text = L.T("Click or press a key to show the game"), Foreground = new SolidColorBrush(Color.FromRgb(0x5c, 0x58, 0x50)), FontSize = 13,
            TextAlignment = TextAlignment.Center, Margin = new Thickness(0, 14, 0, 0),
        });
        Content = lines;
        // the place in device pixels, as the game's window had it (WPF's own units depend on the monitor's scaling)
        SourceInitialized += (_, _) => Place();
        Loaded += (_, _) => { Place(); Activate(); _timer.Start(); };
        MouseDown += (_, _) => End(false);
        KeyDown += (_, _) => End(false);
        _timer.Tick += (_, _) => Tick();
        Closed += (_, _) => { _timer.Stop(); Showing = false; };
        Showing = true;
    }

    /// <summary>The old game has closed: a game that runs from now on is the new one.</summary>
    public void OldGameGone() => _stoppedSeen = true;

    private void Place() =>
        SetWindowPos(new WindowInteropHelper(this).Handle, new IntPtr(-1), (int)_place.X, (int)_place.Y, (int)_place.Width, (int)_place.Height, 0x0010 /* no activate */);

    private void Tick()
    {
        var running = _gameRunning();
        if (!running) _stoppedSeen = true;
        else if (_stoppedSeen && _started == null) _started = Stopwatch.StartNew();  // the old game went, a new one runs
        var status = _started != null ? _status() : null;
        var front = GetForegroundWindow();
        var mine = new WindowInteropHelper(this).Handle;
        var launcherInFront = false;
        // a question or an error of the launcher; its main window alone (it comes forward as the old game closes) is not one
        var main = Application.Current?.MainWindow is { } w ? new WindowInteropHelper(w).Handle : IntPtr.Zero;
        if (front != IntPtr.Zero && front != mine && front != main)
        {
            GetWindowThreadProcessId(front, out var pid);
            launcherInFront = pid == (uint)Environment.ProcessId;
        }
        var verdict = RestartCoverRule.Decide(_shown.Elapsed.TotalSeconds, _started?.Elapsed.TotalSeconds ?? -1, running, status?.state ?? "",
            status?.members?.Any(m => m.local && m.in_world) == true, launcherInFront);
        if (verdict != RestartCoverRule.Verdict.Keep) End(verdict == RestartCoverRule.Verdict.Done);
    }

    /// <summary>The cover goes; the game's window gets the keyboard (not when a launcher window asked for attention).</summary>
    private void End(bool toGame)
    {
        _timer.Stop();
        var game = toGame || _started != null ? GameWindow(_installDir) : null;
        try { Close(); }
        catch (InvalidOperationException) { }
        if (game is { } window && GetForegroundWindowProcess() == (uint)Environment.ProcessId) SetForegroundWindow(window);
    }

    private static uint GetForegroundWindowProcess()
    {
        var front = GetForegroundWindow();
        if (front == IntPtr.Zero) return (uint)Environment.ProcessId;  // nothing in front: the launcher may hand it on
        GetWindowThreadProcessId(front, out var pid);
        return pid;
    }

    /// <summary>The main window of the game that runs from this install (bb-probe.exe under it; another install's game on
    /// the same PC is not ours).</summary>
    private static IntPtr? GameWindow(string installDir)
    {
        var root = Path.GetFullPath(installDir).TrimEnd('\\') + "\\";
        foreach (var process in Process.GetProcessesByName("bb-probe"))
        {
            using (process)
            {
                try
                {
                    if (process.MainModule?.FileName is not { } exe || !Path.GetFullPath(exe).StartsWith(root, StringComparison.OrdinalIgnoreCase)) continue;
                    if (process.MainWindowHandle != IntPtr.Zero) return process.MainWindowHandle;
                }
                catch (Exception e) when (e is InvalidOperationException or System.ComponentModel.Win32Exception or NotSupportedException) { }
            }
        }
        return null;
    }

    [StructLayout(LayoutKind.Sequential)] private struct NativeRect { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] private static extern bool GetWindowRect(IntPtr window, out NativeRect rect);
    [DllImport("user32.dll")] private static extern bool IsIconic(IntPtr window);
    [DllImport("user32.dll")] private static extern bool SetWindowPos(IntPtr window, IntPtr after, int x, int y, int width, int height, uint flags);
    [DllImport("user32.dll")] private static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] private static extern bool SetForegroundWindow(IntPtr window);
    [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);
}
