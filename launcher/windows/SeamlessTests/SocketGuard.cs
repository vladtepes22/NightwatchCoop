using System.Diagnostics;
using System.Globalization;

/// <summary>Keeps the test run from ever listening on an address other than loopback: Windows Defender Firewall asks the
/// user to allow a program that does (a new test exe path asks again). Samples this process's TCP listeners and UDP
/// endpoints (netstat) about once a second and at the end; <see cref="Finish"/> fails on any that is not 127.x or ::1.</summary>
internal sealed class SocketGuard
{
    private readonly int _pid = Environment.ProcessId;
    private readonly HashSet<string> _bad = new();
    private volatile bool _stop;
    private readonly Thread _thread;

    public SocketGuard()
    {
        _thread = new Thread(() => { while (!_stop) { Sample(); Thread.Sleep(1000); } }) { IsBackground = true, Name = "socket guard" };
        _thread.Start();
    }

    /// <summary>The local addresses of a process's listening TCP and UDP sockets that are not loopback, from netstat -ano text.</summary>
    internal static List<string> NonLoopback(string netstat, int pid)
    {
        var found = new List<string>();
        foreach (var line in netstat.Split('\n'))
        {
            var p = line.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
            if (p.Length < 4 || p[0] is not ("TCP" or "UDP") || !int.TryParse(p[^1], NumberStyles.None, CultureInfo.InvariantCulture, out var owner) || owner != pid) continue;
            if (p[0] == "TCP" && !p[2].EndsWith(":0")) continue;  // connected, not a listener (the state word is localized)
            var local = p[1];
            var host = local[..Math.Max(0, local.LastIndexOf(':'))];
            if (host.StartsWith("127.") || host == "[::1]") continue;
            found.Add(p[0] + " " + local);
        }
        return found;
    }

    private void Sample()
    {
        try
        {
            var start = new ProcessStartInfo("netstat.exe", "-ano") { RedirectStandardOutput = true, UseShellExecute = false, CreateNoWindow = true };
            using var netstat = Process.Start(start);
            if (netstat == null) return;
            var text = netstat.StandardOutput.ReadToEnd();
            netstat.WaitForExit(3000);
            lock (_bad) foreach (var entry in NonLoopback(text, _pid)) _bad.Add(entry);
        }
        catch (Exception) { }  // no netstat: nothing to check
    }

    public void Finish()
    {
        _stop = true;
        Sample();
        string[] bad;
        lock (_bad) bad = _bad.ToArray();
        if (bad.Length > 0)
            throw new InvalidOperationException("The test run listened beyond loopback (Windows Firewall would ask the user): " + string.Join(", ", bad));
    }
}
