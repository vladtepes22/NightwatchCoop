using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;
using BloodborneLauncher.Core;

namespace BloodborneLauncher.Views
{
    /// <summary>Brings launcher windows in front of other programs' windows (<see cref="PopupFront"/>). Windows lets only the
    /// program the player is using take the focus, so a window that just asks for it stays behind and flashes in the taskbar;
    /// the order of windows is ours to change, though.</summary>
    internal static class WindowFront
    {
        [DllImport("user32.dll")]
        private static extern bool SetWindowPos(IntPtr window, IntPtr after, int x, int y, int width, int height, uint flags);

        [DllImport("user32.dll")]
        private static extern bool ShowWindow(IntPtr window, int command);

        [DllImport("user32.dll")]
        private static extern bool IsIconic(IntPtr window);

        private static readonly IntPtr TopMost = new(-1), NoTopMost = new(-2);
        private const uint NoSize = 0x1, NoMove = 0x2, NoActivate = 0x10;
        private const int Restore = 9;

        /// <summary>The plan for a pop-up that opens now. Before the launcher's window exists (start-up) a dialog opens as any
        /// program's first window does.</summary>
        public static PopupPlan Plan(Window? launcher)
        {
            if (launcher is not { IsLoaded: true }) return PopupPlan.InPlace;
            var active = Application.Current.Windows.OfType<Window>().Any(w => w.IsActive);
            return PopupFront.Plan(active, Workspace.Current.Game.Running, !launcher.IsVisible);
        }

        /// <summary>Puts the window above every window that is not always-on-top, without giving it the focus.</summary>
        public static void Raise(Window window)
        {
            var handle = new WindowInteropHelper(window).Handle;
            if (handle == IntPtr.Zero) return;
            SetWindowPos(handle, TopMost, 0, 0, 0, 0, NoSize | NoMove | NoActivate);
            if (!window.Topmost) SetWindowPos(handle, NoTopMost, 0, 0, 0, 0, NoSize | NoMove | NoActivate);
        }

        /// <summary>The launcher's window back on screen (from minimized: as it was, maximized or not), above the other
        /// windows, and focused when Windows allows it.</summary>
        public static void ToFront(Window window)
        {
            if (!window.IsVisible) window.Show();
            var handle = new WindowInteropHelper(window).Handle;
            if (handle != IntPtr.Zero && IsIconic(handle)) ShowWindow(handle, Restore);
            else if (window.WindowState == WindowState.Minimized) window.WindowState = WindowState.Normal;
            Raise(window);
            window.Activate();
        }
    }
}
