using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Media;
using System.Windows.Threading;
using BloodborneLauncher.Core;
using BloodborneLauncher.Views;

/// <summary>--restart-cover: the launcher's real cover (Views/RestartCover.cs) over a restart as a friend's Join and an
/// invite answered YES make it (PlayPage.JoinFriendAsync: cover, stop the game, OldGameGone, start the next one). The two
/// games are this exe under the game's name with a window far off the screen, so the cover, which takes the game window's
/// place, stands there too. A sampler looks every few milliseconds at which windows have the place. About 10 s.
/// "--restart-cover late" stops the game before the cover comes, as a wrong order would: that run must fail.</summary>
internal static class CoverCheck
{
    private const int Left = -20000, Top = -20000, Width = 1280, Height = 720;
    private const double ReadyS = 3;   // the new game "loads" this long with its window hidden

    /// <summary>A stand-in game: its window shows at once, or under a cover once it is ready or the cover ends.</summary>
    public static int Game()
    {
        Sta(() =>
        {
            var window = new Window
            {
                WindowStyle = WindowStyle.None, ResizeMode = ResizeMode.NoResize, ShowInTaskbar = true, ShowActivated = false,
                WindowStartupLocation = WindowStartupLocation.Manual, Left = Left, Top = Top, Width = Width, Height = Height,
                Background = Brushes.Black, Title = "Cover check",
            };
            var app = new Application { ShutdownMode = ShutdownMode.OnExplicitShutdown };
            var since = Stopwatch.StartNew();
            var token = Environment.GetEnvironmentVariable(RestartCoverRule.EnvName);
            var timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(50) };
            timer.Tick += (_, _) =>
            {
                if (!window.IsVisible && (token == null || since.Elapsed.TotalSeconds >= ReadyS || Gone(token))) window.Show();
                if (since.Elapsed.TotalSeconds > 60) app.Shutdown();  // never left behind
            };
            timer.Start();
            app.Run();
        });
        return 0;
    }

    private static bool Gone(string token) =>
        !EventWaitHandle.TryOpenExisting(RestartCoverRule.GoneEvent(token), out var gone) || Use(gone, g => g.WaitOne(0));

    private static T Use<TH, T>(TH handle, Func<TH, T> read) where TH : IDisposable { using (handle) return read(handle); }

    public static int Run(bool late)
    {
        var failed = 0;
        void Check(bool ok, string what)
        {
            Console.WriteLine($"{(ok ? "PASS" : "FAIL")} {what}");
            if (!ok) ++failed;
        }
        var dir = AppContext.BaseDirectory;
        var exe = Path.Combine(dir, "bb-probe.exe");  // the name the cover looks for; it loads SeamlessTests.dll beside it
        File.Copy(Path.Combine(dir, "SeamlessTests.exe"), exe, true);
        Process? game = null;
        Process Start(string? token)
        {
            var info = new ProcessStartInfo(exe, "--cover-game") { UseShellExecute = false, CreateNoWindow = true };
            info.Environment.Remove(RestartCoverRule.EnvName);
            if (token != null) info.Environment[RestartCoverRule.EnvName] = token;
            return Process.Start(info)!;
        }
        bool Running() => game is { HasExited: false };
        var samples = new List<(double At, bool Old, int Covers, bool New)>();
        int oldPid = 0, newPid = 0;
        double newShownAt = -1, coverGoneAt = -1, oldGoneAt = -1, coverAt = -1;
        try
        {
            Sta(() =>
            {
                SynchronizationContext.SetSynchronizationContext(new DispatcherSynchronizationContext());
                game = Start(null);
                oldPid = game.Id;
                var clock = Stopwatch.StartNew();
                while (Windows(oldPid).Count == 0 && clock.Elapsed.TotalSeconds < 20) Pump(50);
                if (Windows(oldPid).Count == 0) throw new InvalidOperationException("the stand-in game showed no window");

                var stop = false;
                var sampler = new Thread(() =>
                {
                    while (!Volatile.Read(ref stop))
                    {
                        var at = clock.Elapsed.TotalSeconds;
                        var covers = Windows(Environment.ProcessId).Count;
                        var next = Volatile.Read(ref newPid);
                        samples.Add((at, Windows(oldPid).Count > 0, covers, next != 0 && Windows(next).Count > 0));
                        Thread.Sleep(5);
                    }
                });
                sampler.Start();
                Pump(300);

                void Stop() { game!.Kill(); game.WaitForExit(); }
                if (late) { Stop(); Pump(300); }
                var cover = RestartCover.Over(dir, "Joining…", Running);
                var second = RestartCover.Over(dir, "Restarting…", Running);  // another path of the same restart asks too
                Check(cover != null && ReferenceEquals(cover, second), "one cover: a second ask gets the one that stands");
                var token = RestartCoverRule.StartToken;
                Check(token != null && RestartCover.Showing, "the next start is told of the cover, and shows no splash");
                Pump(200);
                if (!late) Stop();
                cover?.OldGameGone();
                Pump(1000);  // the join's own preparation: no game at all
                game = Start(token);
                Volatile.Write(ref newPid, game.Id);
                var until = clock.Elapsed.TotalSeconds + 15;
                while (RestartCover.Current != null && clock.Elapsed.TotalSeconds < until) Pump(20);
                Check(RestartCover.Current == null, "the cover ends by itself");
                Check(RestartCoverRule.StartToken == null && !RestartCover.Showing, "nothing of it is left for the start after");
                Check(token != null && Gone(token), "its event ended: a hidden game would show now");
                Pump(300);
                Volatile.Write(ref stop, true);
                sampler.Join();
            });
        }
        finally
        {
            foreach (var p in Process.GetProcessesByName("bb-probe"))
                using (p)
                    if (p.Id == oldPid || p.Id == newPid) { p.Kill(); p.WaitForExit(); }
            File.Delete(exe);
        }
        foreach (var s in samples)
        {
            if (s.Covers > 0 && coverAt < 0) coverAt = s.At;
            if (!s.Old && oldGoneAt < 0) oldGoneAt = s.At;
            if (s.New && newShownAt < 0) newShownAt = s.At;
            if (coverAt >= 0 && s.Covers == 0 && coverGoneAt < 0) coverGoneAt = s.At;
        }
        var bare = samples.Where(s => !s.Old && s.Covers == 0 && !s.New).ToList();
        Console.WriteLine($"{samples.Count} looks: cover up {coverAt:0.00} s, old window gone {oldGoneAt:0.00} s, new window {newShownAt:0.00} s, cover gone {coverGoneAt:0.00} s");
        Check(samples.Max(s => s.Covers) == 1, "never two covers");
        Check(bare.Count == 0, $"the desktop never shows at the game's place ({bare.Count} looks with no window there)");
        Check(coverAt >= 0 && coverAt < oldGoneAt, "the cover stands before the old window goes");
        Check(newShownAt >= 0 && coverGoneAt >= newShownAt && coverGoneAt - newShownAt < 1.0, "it goes within a second after the new window shows, not before");
        Console.WriteLine(failed == 0 ? "Restart cover: all checks passed" : $"Restart cover: {failed} checks FAILED");
        return failed == 0 ? 0 : 1;
    }

    private static void Sta(Action body)
    {
        Exception? failure = null;
        var thread = new Thread(() => { try { body(); } catch (Exception e) { failure = e; } });
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
        thread.Join();
        if (failure != null) throw new InvalidOperationException(failure.Message, failure);
    }

    /// <summary>Runs this thread's window messages and timers for a while.</summary>
    private static void Pump(int ms)
    {
        var frame = new DispatcherFrame();
        var timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(ms) };
        timer.Tick += (_, _) => { timer.Stop(); frame.Continue = false; };
        timer.Start();
        Dispatcher.PushFrame(frame);
    }

    /// <summary>The process's visible windows that fill the games' place.</summary>
    private static List<IntPtr> Windows(int pid)
    {
        var found = new List<IntPtr>();
        EnumWindows((window, _) =>
        {
            GetWindowThreadProcessId(window, out var owner);
            if (owner == (uint)pid && IsWindowVisible(window) && GetWindowRect(window, out var r) &&
                r.Left < -10000 && r.Right - r.Left >= 1000 && r.Bottom - r.Top >= 600) found.Add(window);
            return true;
        }, IntPtr.Zero);
        return found;
    }

    private delegate bool EnumProc(IntPtr window, IntPtr param);
    [StructLayout(LayoutKind.Sequential)] private struct NativeRect { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] private static extern bool EnumWindows(EnumProc proc, IntPtr param);
    [DllImport("user32.dll")] private static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll")] private static extern bool GetWindowRect(IntPtr window, out NativeRect rect);
    [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);
}
