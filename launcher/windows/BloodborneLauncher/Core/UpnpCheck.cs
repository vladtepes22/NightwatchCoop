using System.Runtime.InteropServices;

namespace BloodborneLauncher.Core;

public enum UpnpState
{
    /// <summary>Not run (the game holds the port and its own mapping, or no local address).</summary>
    Skipped,
    /// <summary>Windows' UPnP component is not there (Wine / Proton without it): no UPnP, not an error.</summary>
    NoUpnp,
    /// <summary>No UPnP router answered (or UPnP is off on it).</summary>
    NoRouter,
    /// <summary>The router refused the mapping.</summary>
    Refused,
    /// <summary>A temporary mapping was made and removed again.</summary>
    Mapped,
    /// <summary>The port already had a UDP mapping (the game's, another PC's): read, never replaced or removed.</summary>
    AlreadyMapped,
    /// <summary>The router did not answer in time; the background thread still removes what it made.</summary>
    TimedOut,
}

/// <summary>External IP shown on this PC only and never stored or sent.</summary>
public sealed record UpnpReport(UpnpState State, string ExternalIp)
{
    public bool Works => State is UpnpState.Mapped or UpnpState.AlreadyMapped;
}

/// <summary>UPnP from the launcher through Windows' own HNetCfg.NATUPnP COM component, the one the game's
/// party/upnp_win.cpp uses, by late binding: a temporary UDP mapping of the party port to this PC, the router's external IP,
/// and the mapping removed in <c>finally</c>. Only our port and UDP; a mapping that was there before is never touched. Runs on
/// its own background thread (router discovery can take seconds) and is waited for with a timeout.</summary>
public static class UpnpCheck
{
    /// <summary>The mapping's description on the router (no game names; the engine's own says its own).</summary>
    public const string Description = "Nightwatch party check";

    private static Task _inFlight = Task.CompletedTask;

    /// <summary>Waits (bounded) until no check thread may still hold or remove a mapping, so the game's own mapping of the
    /// port is never removed by a late check.</summary>
    public static Task WaitIdleAsync(TimeSpan max) => Task.WhenAny(_inFlight, Task.Delay(max));

    public static async Task<UpnpReport> RunAsync(int port, string localIp, TimeSpan timeout)
    {
        if (port is < 1 or > 65535 || localIp.Length == 0) return new UpnpReport(UpnpState.Skipped, "");
        // One at a time: a second Add of the same port would replace the first, and its Remove would end both.
        if (await Task.WhenAny(_inFlight, Task.Delay(timeout)).ConfigureAwait(false) != _inFlight) return new UpnpReport(UpnpState.TimedOut, "");
        var done = new TaskCompletionSource<UpnpReport>(TaskCreationOptions.RunContinuationsAsynchronously);
        var thread = new Thread(() =>
        {
            try { done.TrySetResult(MapOnce(port, localIp)); }
            catch (Exception) { done.TrySetResult(new UpnpReport(UpnpState.NoUpnp, "")); }
        }) { IsBackground = true, Name = "UPnP check" };
        thread.SetApartmentState(ApartmentState.MTA);
        _inFlight = done.Task;
        thread.Start();
        return await Task.WhenAny(done.Task, Task.Delay(timeout)).ConfigureAwait(false) == done.Task
            ? done.Task.Result : new UpnpReport(UpnpState.TimedOut, "");
    }

    private static UpnpReport MapOnce(int port, string localIp)
    {
        Type? type;
        try { type = Type.GetTypeFromProgID("HNetCfg.NATUPnP"); }
        catch (Exception e) when (e is COMException or System.Security.SecurityException) { type = null; }
        if (type == null) return new UpnpReport(UpnpState.NoUpnp, "");
        object? nat = null, collection = null;
        var added = false;
        try
        {
            nat = Activator.CreateInstance(type);
            if (nat == null) return new UpnpReport(UpnpState.NoUpnp, "");
            collection = ((dynamic)nat).StaticPortMappingCollection;  // router discovery: may take seconds
            if (collection == null) return new UpnpReport(UpnpState.NoRouter, "");
            dynamic mappings = collection;
            object? existing = null;
            try { existing = mappings.Item(port, "UDP"); }
            catch (Exception e) when (e is COMException or ArgumentException) { existing = null; }
            if (existing != null) return new UpnpReport(UpnpState.AlreadyMapped, External(existing));
            object? mapping;
            try { mapping = mappings.Add(port, "UDP", port, localIp, true, Description); }
            catch (Exception e) when (e is COMException or ArgumentException) { return new UpnpReport(UpnpState.Refused, ""); }
            if (mapping == null) return new UpnpReport(UpnpState.Refused, "");
            added = true;
            return new UpnpReport(UpnpState.Mapped, External(mapping));
        }
        catch (Exception e) when (e is COMException or InvalidCastException or Microsoft.CSharp.RuntimeBinder.RuntimeBinderException
                                      or UnauthorizedAccessException or NotSupportedException or System.Reflection.TargetInvocationException)
        {
            return new UpnpReport(UpnpState.NoUpnp, "");
        }
        finally
        {
            if (added && collection != null)
                try { ((dynamic)collection).Remove(port, "UDP"); }
                catch (Exception e) when (e is COMException or ArgumentException or Microsoft.CSharp.RuntimeBinder.RuntimeBinderException) { }
            Release(collection);
            Release(nat);
        }
    }

    private static string External(object mapping)
    {
        try { return (string?)((dynamic)mapping).ExternalIPAddress ?? ""; }
        catch (Exception e) when (e is COMException or InvalidCastException or Microsoft.CSharp.RuntimeBinder.RuntimeBinderException) { return ""; }
        finally { Release(mapping); }
    }

    private static void Release(object? com)
    {
        if (com != null && Marshal.IsComObject(com)) Marshal.FinalReleaseComObject(com);
    }
}
