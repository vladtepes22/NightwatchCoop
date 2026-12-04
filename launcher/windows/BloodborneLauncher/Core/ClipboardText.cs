using System.Runtime.InteropServices;
using System.Threading;
#if !AVALONIA
using System.Diagnostics;
using System.Text;
using System.Windows;
using System.Windows.Interop;
#endif

namespace BloodborneLauncher.Core
{
    /// <summary>
    /// Puts text (or files) on the clipboard through Windows itself (OpenClipboard, SetClipboardData), not WPF's
    /// Clipboard: that one goes through OLE and retries 10 times 100 ms inside each call, so on a PC where another
    /// program (Discord, a clipboard manager, a remote desktop) keeps the clipboard open a copy froze the launcher for
    /// seconds and then failed (a guest's "Copy guest code", 4 Dec). Here a busy clipboard is tried for at most
    /// ~0.4 s, and the program holding it is named in the failure.
    /// </summary>
    public static class ClipboardText
    {
        public static bool Set(string text) => Set(text, out _);

        /// <summary>False when the clipboard stayed busy; then <paramref name="holder"/> names the program that has
        /// it open ("Discord.exe"), or null when Windows does not say.</summary>
        public static bool Set(string text, out string? holder)
        {
            holder = null;
#if AVALONIA
            // Avalonia's clipboard belongs to a window and is asynchronous: the copy is started.
            var lifetime = Avalonia.Application.Current?.ApplicationLifetime
                as Avalonia.Controls.ApplicationLifetimes.IClassicDesktopStyleApplicationLifetime;
            if (lifetime?.MainWindow?.Clipboard is not { } clipboard) return false;
            _ = clipboard.SetTextAsync(text);
            return true;
#else
            var bytes = Encoding.Unicode.GetBytes(text + "\0");
            return Put(CfUnicodeText, bytes, out holder);
#endif
        }
#if !AVALONIA

        /// <summary>Files for Explorer's Paste (CF_HDROP), the same short wait as <see cref="Set(string)"/>.</summary>
        public static bool SetFiles(IReadOnlyCollection<string> files, out string? holder)
        {
            // DROPFILES: pFiles (offset of the list), pt.x, pt.y, fNC, fWide; then the paths, each ending in a
            // null, and one more null after the last.
            const int header = 20;
            var list = Encoding.Unicode.GetBytes(string.Concat(files.Select(f => f + "\0")) + "\0");
            var bytes = new byte[header + list.Length];
            BitConverter.GetBytes(header).CopyTo(bytes, 0);
            BitConverter.GetBytes(1).CopyTo(bytes, 16);  // fWide: the paths are UTF-16
            list.CopyTo(bytes, header);
            return Put(CfHdrop, bytes, out holder);
        }

        /// <summary>The clipboard's text ("" when it holds no text), or null when it stayed busy (then
        /// <paramref name="holder"/> names the program, when Windows says). The same short wait as Set.</summary>
        public static string? Get(out string? holder)
        {
            holder = null;
            for (var attempt = 0; attempt < Attempts; attempt++)
            {
                if (OpenClipboard(IntPtr.Zero))
                {
                    try
                    {
                        var memory = GetClipboardData(CfUnicodeText);
                        if (memory == IntPtr.Zero) return "";
                        var source = GlobalLock(memory);
                        if (source == IntPtr.Zero) return "";
                        try { return Marshal.PtrToStringUni(source) ?? ""; }
                        finally { GlobalUnlock(memory); }
                    }
                    finally
                    {
                        CloseClipboard();
                    }
                }
                Thread.Sleep(20);
            }
            holder = Holder();
            return null;
        }

        /// <summary>The message for a copy (or with reading, a paste) that failed: which program has the clipboard, when Windows says.</summary>
        public static string Busy(string? holder, bool reading = false) => (reading, holder is { Length: > 0 }) switch
        {
            (false, true) => L.F($"Could not copy: {holder} is using the clipboard. Try again, or select the text and press Ctrl+C."),
            (false, false) => L.T("Could not copy: another program is using the clipboard. Try again, or select the text and press Ctrl+C."),
            (true, true) => L.F($"Could not read the clipboard: {holder} is using it. Try again."),
            _ => L.T("Could not read the clipboard: another program is using it. Try again."),
        };

        private const uint CfUnicodeText = 13, CfHdrop = 15, GmemMoveable = 0x0002;
        private const int Attempts = 20;  // x 20 ms: at most ~0.4 s on the UI thread

        private static bool Put(uint format, byte[] bytes, out string? holder)
        {
            holder = null;
            // The clipboard needs an owner window: with none, SetClipboardData fails after EmptyClipboard.
            var owner = Application.Current?.MainWindow is { } window ? new WindowInteropHelper(window).Handle : IntPtr.Zero;
            for (var attempt = 0; attempt < Attempts; attempt++)
            {
                if (OpenClipboard(owner))
                {
                    try
                    {
                        if (!EmptyClipboard()) return false;
                        var memory = GlobalAlloc(GmemMoveable, (UIntPtr)bytes.Length);
                        if (memory == IntPtr.Zero) return false;
                        var target = GlobalLock(memory);
                        if (target == IntPtr.Zero) { GlobalFree(memory); return false; }
                        Marshal.Copy(bytes, 0, target, bytes.Length);
                        GlobalUnlock(memory);
                        if (SetClipboardData(format, memory) == IntPtr.Zero) { GlobalFree(memory); return false; }
                        return true;  // the clipboard owns the memory now
                    }
                    finally
                    {
                        CloseClipboard();
                    }
                }
                Thread.Sleep(20);
            }
            holder = Holder();
            return false;
        }

        /// <summary>The program that has the clipboard open ("Discord.exe"), or null.</summary>
        private static string? Holder()
        {
            var window = GetOpenClipboardWindow();
            if (window == IntPtr.Zero || GetWindowThreadProcessId(window, out var pid) == 0) return null;
            try
            {
                using var process = Process.GetProcessById((int)pid);
                return process.ProcessName + ".exe";
            }
            catch (Exception e) when (e is ArgumentException or InvalidOperationException or System.ComponentModel.Win32Exception)
            {
                return null;
            }
        }

        [DllImport("user32.dll", SetLastError = true)] private static extern bool OpenClipboard(IntPtr owner);
        [DllImport("user32.dll", SetLastError = true)] private static extern bool CloseClipboard();
        [DllImport("user32.dll", SetLastError = true)] private static extern bool EmptyClipboard();
        [DllImport("user32.dll", SetLastError = true)] private static extern IntPtr SetClipboardData(uint format, IntPtr memory);
        [DllImport("user32.dll", SetLastError = true)] private static extern IntPtr GetClipboardData(uint format);
        [DllImport("user32.dll")] private static extern IntPtr GetOpenClipboardWindow();
        [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);
        [DllImport("kernel32.dll", SetLastError = true)] private static extern IntPtr GlobalAlloc(uint flags, UIntPtr bytes);
        [DllImport("kernel32.dll", SetLastError = true)] private static extern IntPtr GlobalLock(IntPtr memory);
        [DllImport("kernel32.dll", SetLastError = true)] private static extern bool GlobalUnlock(IntPtr memory);
        [DllImport("kernel32.dll", SetLastError = true)] private static extern IntPtr GlobalFree(IntPtr memory);
#endif
    }
}
