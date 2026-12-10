namespace BloodborneLauncher.Core.Online.Lobby;

/// <summary>What the lobby needs from the network client (OnlineService): the list route and the presence socket. Frames
/// travel as their JSON text, exactly as PROTOCOL.md 3.2 / 3.4 writes them; the lobby code builds and checks them, the
/// transport only carries them. An implementation never logs a frame (the blobs are sealed, the rows public, but a frame
/// still names identities).
///
/// Contract: <see cref="LobbyService.Transport"/> holds a transport only while the player's "Online features" switch is on;
/// with the switch off it is null and nothing here sends anything.</summary>
public interface ILobbyTransport
{
    /// <summary>The presence socket is authenticated (after <c>ready</c>).</summary>
    bool Connected { get; }

    /// <summary>After <c>ready</c> and after <c>resync</c> (the Worker lost its memory): a host posts its row again.</summary>
    event Action? Ready;

    /// <summary>One server frame of the lobby, as its JSON text: types <c>lobby_ok</c>, <c>ask</c>, <c>ask_msg</c>,
    /// <c>ask_reply</c>, <c>ask_end</c>, and <c>error</c> frames whose <c>ref</c> is one of the lobby's client frames.</summary>
    event Action<string>? FrameReceived;

    /// <summary>The body of <c>GET /v1/lobby</c> (PROTOCOL 2.3), or null when it could not be fetched.</summary>
    Task<string?> FetchListAsync(CancellationToken cancel);

    /// <summary>Sends one client frame on the presence socket (<c>lobby_set</c>, <c>lobby_clear</c>, <c>ask</c>,
    /// <c>ask_msg</c>, <c>ask_reply</c>, <c>ask_end</c>); false when it was not sent (no socket).</summary>
    Task<bool> SendAsync(string frame, CancellationToken cancel);
}

/// <summary>Where the lobby gets its transport and identity. The client session sets both while the master switch is on;
/// <c>BB_LOBBY_DEMO=1</c> sets the demo (<see cref="DemoLobbyTransport"/>).</summary>
public static class LobbyService
{
    private static bool _demoTried;
    private static ILobbyTransport? _transport;
    private static OnlineIdentity? _identity;

    public static bool Demo => Environment.GetEnvironmentVariable("BB_LOBBY_DEMO") == "1";

    /// <summary>Null while online features are off (or no client is running).</summary>
    public static ILobbyTransport? Transport
    {
        get { EnsureDemo(); return _transport; }
        set => _transport = value;
    }

    public static OnlineIdentity? Identity
    {
        get { EnsureDemo(); return _identity; }
        set => _identity = value;
    }

    private static void EnsureDemo()
    {
        if (_demoTried || !Demo) return;
        _demoTried = true;
        var demo = DemoLobbyTransport.Create();
        _transport ??= demo;
        _identity ??= demo.Guest;
    }

    /// <summary>The tests' and shots' reset.</summary>
    internal static void Reset()
    {
        _demoTried = false;
        _transport = null;
        _identity = null;
    }
}

/// <summary>The lobby's clock: real time in the launcher, a fake one in the tests (the gate's fixed delay and its windows).</summary>
public class LobbyClock
{
    public static readonly LobbyClock Real = new();
    public virtual long NowMs => OnlineEnvelope.NowMs();
    public virtual Task Delay(int ms, CancellationToken cancel) => ms <= 0 ? Task.CompletedTask : Task.Delay(ms, cancel);
}
