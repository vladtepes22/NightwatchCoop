using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Threading;
using BloodborneLauncher.Core;

namespace BloodborneLauncher.Views;

/// <summary>The black window that stands where the game's window was while the launcher restarts the game (a join, an
/// accepted invite, come along: <see cref="RestartCoverRule"/>). It is the launcher's, so it outlives the game; the new game
/// starts with its window hidden (BB_RESTART_COVER names this cover) and shows it when the character is playable, and the
/// cover then hands the keyboard to the game. A click, any key, a launcher window in front or a time limit ends it, so a
/// question behind it is never out of reach; its end also shows a game still hidden under it (the gone event).</summary>
public sealed class RestartCover : Window
{
    private readonly DispatcherTimer _timer = new() { Interval = TimeSpan.FromMilliseconds(400) };
    private readonly Stopwatch _shown = Stopwatch.StartNew();
    private readonly Func<bool> _gameRunning;
    private readonly string _installDir;
    private readonly Rect _place;
    private readonly int _oldGame;   // the process whose window is covered
    private readonly string _token;
    private readonly EventWaitHandle? _gone;  // RestartCoverRule.GoneEvent(_token): set when the cover ends
    private Stopwatch? _started;
    private bool _stoppedSeen, _windowShown;
    private static int s_serial;

    /// <summary>The one cover that is up, or null.</summary>
    public static RestartCover? Current { get; private set; }

    /// <summary>A cover is up: the start it covers shows no boot splash (the cover is that start's only screen).</summary>
    public static bool Showing { get; private set; }

    /// <summary>Covers this install's game window; null when it has none to cover (no window, or it is minimized). The next
    /// start while it stands is covered: its window stays hidden until the game shows it.</summary>
    public static RestartCover? Over(string installDir, string text, Func<bool> gameRunning)
    {
        if (Current is { } up) return up;
        try
        {
            if (GameWindow(installDir, 0) is not var (pid, window) || IsIconic(window) || !GetWindowRect(window, out var r)) return null;
            if (r.Right - r.Left < 200 || r.Bottom - r.Top < 150) return null;
            var cover = new RestartCover(installDir, text, new Rect(r.Left, r.Top, r.Right - r.Left, r.Bottom - r.Top), gameRunning, pid);
            cover.Show();
            return cover;
        }
        catch (Exception e) when (e is InvalidOperationException or System.ComponentModel.Win32Exception or ExternalException
                                      or DllNotFoundException or EntryPointNotFoundException)
        {
            return null;  // the cover is a nicety: the join goes on without it
        }
    }

    private RestartCover(string installDir, string text, Rect place, Func<bool> gameRunning, int oldGame)
    {
        (_installDir, _place, _gameRunning, _oldGame) = (installDir, place, gameRunning, oldGame);
        _token = RestartCoverRule.Token(Environment.ProcessId, Interlocked.Increment(ref s_serial));
        try { _gone = new EventWaitHandle(false, EventResetMode.ManualReset, RestartCoverRule.GoneEvent(_token)); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or WaitHandleCannotBeOpenedException) { _gone = null; }
        // without its event the new game would not wait for it: it starts shown, as without a cover
        if (_gone != null) RestartCoverRule.StartToken = _token;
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
        Closed += (_, _) =>
        {
            _timer.Stop();
            Showing = false;
            if (Current == this) Current = null;
            if (RestartCoverRule.StartToken == _token) RestartCoverRule.StartToken = null;
            _gone?.Set();  // a game still hidden under the cover shows now
            _gone?.Dispose();
        };
        Showing = true;
        Current = this;
    }

    /// <summary>The old game has closed: a game that runs from now on is the new one.</summary>
    public void OldGameGone() => _stoppedSeen = true;

    /// <summary>The restart under the cover failed or was called off.</summary>
    public static void EndAny() => Current?.End(false);

    private void Place() =>
        SetWindowPos(new WindowInteropHelper(this).Handle, new IntPtr(-1), (int)_place.X, (int)_place.Y, (int)_place.Width, (int)_place.Height, 0x0010 /* no activate */);

    private void Tick()
    {
        var running = _gameRunning();
        if (!running) _stoppedSeen = true;
        else if (_stoppedSeen && _started == null) _started = Stopwatch.StartNew();  // the old game went, a new one runs
        // the new game's visible window: another process than the covered one (hidden while the game loads under the cover)
        if (!_windowShown && GameWindow(_installDir, _oldGame) != null)
        {
            _windowShown = true;
            _started ??= Stopwatch.StartNew();
        }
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
        var verdict = RestartCoverRule.Decide(_shown.Elapsed.TotalSeconds, _started?.Elapsed.TotalSeconds ?? -1, running, launcherInFront, _windowShown);
        if (verdict != RestartCoverRule.Verdict.Keep) End(verdict == RestartCoverRule.Verdict.Done);
    }

    /// <summary>The cover goes; the game's window gets the keyboard (not when a launcher window asked for attention).</summary>
    private void End(bool toGame)
    {
        _timer.Stop();
        var game = toGame || _started != null ? GameWindow(_installDir, _oldGame)?.Window : null;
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
    /// <param name="not">a process id that is not it (the old game while it closes); 0: any.</param>
    private static (int Pid, IntPtr Window)? GameWindow(string installDir, int not)
    {
        var root = Path.GetFullPath(installDir).TrimEnd('\\') + "\\";
        foreach (var process in Process.GetProcessesByName("bb-probe"))
        {
            using (process)
            {
                try
                {
                    if (process.MainModule?.FileName is not { } exe || !Path.GetFullPath(exe).StartsWith(root, StringComparison.OrdinalIgnoreCase)) continue;
                    if (process.Id != not && process.MainWindowHandle != IntPtr.Zero) return (process.Id, process.MainWindowHandle);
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
