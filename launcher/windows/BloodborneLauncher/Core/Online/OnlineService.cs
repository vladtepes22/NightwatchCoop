using System.IO;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json.Nodes;

namespace BloodborneLauncher.Core.Online;

/// <summary>Where the service talks to and where it keeps its files.</summary>
/// <param name="TestMode">The server is a local http test server (BB_ONLINE_SERVER=http://127.0.0.1:...).</param>
/// <param name="AllowLoopback">Test mode with BB_ONLINE_TEST_LOOPBACK=1: 127.0.0.1 guest and party codes pass (headless
/// co-op rows on one PC); never outside test mode.</param>
public sealed record OnlineOptions(Uri Server, bool TestMode, bool AllowLoopback, string ConfigDir, string IdentityPrimary, string IdentityBackup)
{
    /// <summary>Tests against a local Worker (wrangler dev with NW_DEV=1): the client address this launcher's calls count
    /// under, so several launchers in one test process do not share one per-address budget. Ignored for any other server.</summary>
    public string? TestClientAddress { get; init; }

    public const string DefaultServer = "https://api.nightwatchlauncher.com";

    /// <summary>An https base address with no path, query, fragment or user info; http only for a loopback host when
    /// <paramref name="allowLocalHttp"/> (tests). Null for anything else.</summary>
    public static Uri? ParseServer(string? text, bool allowLocalHttp)
    {
        if (string.IsNullOrWhiteSpace(text) || text.Length > 200 || !Uri.TryCreate(text.Trim(), UriKind.Absolute, out var uri)) return null;
        if (uri.UserInfo.Length > 0 || uri.Query.Length > 0 || uri.Fragment.Length > 0 || uri.AbsolutePath != "/" || uri.Host.Length == 0) return null;
        if (uri.Scheme == Uri.UriSchemeHttps) return uri;
        var loopback = uri.IsLoopback || (IPAddress.TryParse(uri.Host.Trim('[', ']'), out var ip) && IPAddress.IsLoopback(ip));
        return allowLocalHttp && uri.Scheme == Uri.UriSchemeHttp && loopback ? uri : null;
    }

    /// <summary>The project's domain: the only place an address from the update check, or one kept in settings, may point.</summary>
    public const string ProjectDomain = "nightwatchlauncher.com";

    /// <summary>An address the release notes may name and the settings may hold: https on the default port, the host
    /// <see cref="ProjectDomain"/> or a name under it. Null for anything else (another domain, a look-alike that merely
    /// contains the name, an IP address, a port, http).</summary>
    public static Uri? ParsePinnedServer(string? text)
    {
        if (ParseServer(text, allowLocalHttp: false) is not { } uri || uri.Scheme != Uri.UriSchemeHttps || !uri.IsDefaultPort) return null;
        var host = uri.IdnHost;  // ASCII: a look-alike in another script reads "xn--..."
        return host.Equals(ProjectDomain, StringComparison.OrdinalIgnoreCase) || host.EndsWith("." + ProjectDomain, StringComparison.OrdinalIgnoreCase) ? uri : null;
    }

    /// <summary>A saved address that <see cref="ResolveServer"/> will not use (the launcher says so once and forgets it).</summary>
    public static bool SavedServerRefused(string? fromUpdate) => !string.IsNullOrWhiteSpace(fromUpdate) && ParsePinnedServer(fromUpdate) == null;

    /// <summary>BB_ONLINE_SERVER, the developer's switch, wins (https, or http on loopback for tests); then the address
    /// the update check delivered, only inside the project's domain (<see cref="ParsePinnedServer"/>); then the built-in
    /// default.</summary>
    public static (Uri Server, bool Test) ResolveServer(string? environment, string? fromUpdate)
    {
        if (ParseServer(environment, allowLocalHttp: true) is { } env) return (env, env.Scheme == Uri.UriSchemeHttp);
        if (ParsePinnedServer(fromUpdate) is { } update) return (update, false);
        return (new Uri(DefaultServer), false);
    }

    /// <summary>The launcher's own options: Paths.ConfigDir (which follows BB_LAUNCHER_CONFIG_DIR), the identity's two
    /// copies, the server.</summary>
    public static OnlineOptions ForLauncher(string? fromUpdate)
    {
        var (server, test) = ResolveServer(Environment.GetEnvironmentVariable("BB_ONLINE_SERVER"), fromUpdate);
        var (primary, backup) = OnlineIdentity.DefaultLocations();
        return new OnlineOptions(server, test, test && Environment.GetEnvironmentVariable("BB_ONLINE_TEST_LOOPBACK") == "1",
            Paths.ConfigDir, primary, backup);
    }
}

/// <summary>The game run the launcher started, from its environment (GameRunner): party mode, the code joined, the
/// password and the party size. Never saved; the password stays in memory.</summary>
public sealed record PartyRun(string Mode, string Code, string Password, int MaxPlayers, long StartedMs)
{
    /// <summary>BB_ONLINE_HOST_NAME: the host's name the title's messages use ("" unknown).</summary>
    public string HostName { get; init; } = "";
    /// <summary>The relay of last resort's switch as this run got it (<see cref="RelayOption"/>): off, no token is fetched.</summary>
    public bool Relay { get; init; } = true;

    public static PartyRun? From(IDictionary<string, string?> env)
    {
        string Get(string name) => env.TryGetValue(name, out var v) && v != null ? v : "";
        var mode = Get("BB_PARTY");
        if (mode is not ("host" or "join")) return null;
        return new PartyRun(mode, Get("BB_PARTY_CODE").Trim(), Get("BB_PARTY_PASSWORD"),
            int.TryParse(Get("BB_PARTY_MAX"), out var max) ? Math.Clamp(max, 2, 8) : 4, OnlineEnvelope.NowMs())
        {
            HostName = Get("BB_ONLINE_HOST_NAME"),
            Relay = Get(RelayOption.Env) != "0",
        };
    }
}

/// <summary>What the launcher's window knows about the game, handed to the service about once a second.</summary>
public sealed record GameView(bool Running, string UserDir);

/// <summary>The launcher's online features (friends.md, step 3): one per launcher process, created only while the master
/// switch "Online features" is on (off = this class does not exist and nothing contacts the Worker). Owns this PC's
/// identity, the <see cref="OnlineClient"/> and the mailbox sessions:
/// <list type="bullet">
/// <item>host: while the game hosts on an Internet route, a <see cref="MailboxHost"/> for the mailbox of its party code
/// (party_code.txt + the password), renewed when the code changes;</item>
/// <item>guest: while the game joins with an Internet party code, a <see cref="MailboxGuest"/>;</item>
/// <item>join statistics: one anonymous outcome per join attempt (<see cref="JoinWatch"/>).</item>
/// </list>
/// For the later steps (friends, lobby, come along): <see cref="Client"/> for signed / plain calls, the presence socket
/// (<see cref="StartPresence"/>, <see cref="SendPresenceAsync"/>, <see cref="PresenceFrame"/>), and the state events.
/// Events are raised on thread-pool threads: marshal to the UI yourself. Nothing here logs keys, codes or addresses.</summary>
public sealed class OnlineService : IAsyncDisposable
{
    public const string SettingKey = "online_features", ServerSettingKey = "online_server";

    /// <summary>The running service, or null while the switch is off (or before start-up).</summary>
    public static OnlineService? Current { get; private set; }

    private static volatile PartyRun? _lastRun;

    /// <summary>GameRunner: the environment of a game start (the run this launcher watches).</summary>
    public static void NoteStart(IDictionary<string, string?> env) => _lastRun = PartyRun.From(env);

    /// <summary>The party mode of the last game start ("host" or "join"); null when it was no party run, or no start was seen.</summary>
    public static string? StartMode => _lastRun?.Mode;

    private sealed record ExpectedHost(string Code, byte[] KeyId);
    private static volatile ExpectedHost? _expectedHost;

    /// <summary>A join from the friends list or an invite (friends-security.md 4 D): the launcher answering for this party
    /// code must be the friend's identity (its key id), so the guest session sends its connection code to no other hello
    /// (<see cref="GuestJoinState.WrongHost"/>). Kept until the next call; a null key clears it. Pasted codes use the pins.</summary>
    public static void ExpectHost(string? partyCode, byte[]? hostKeyId) =>
        _expectedHost = partyCode is { Length: > 0 } && hostKeyId is { Length: OnlineCrypto.KeyIdLength } ? new(partyCode.Trim(), hostKeyId.ToArray()) : null;

    /// <summary>The host key id a join of <paramref name="partyCode"/> expects, or null.</summary>
    internal static byte[]? ExpectedHostFor(string partyCode) => _expectedHost is { } e && e.Code == partyCode.Trim() ? e.KeyId : null;

    public OnlineOptions Options { get; }
    public OnlineIdentity? Identity { get; private set; }
    public OnlineClient? Client { get; private set; }
    public HostHelloState? HostState => _host?.State;
    internal MailboxHost? Host => _host;
    internal MailboxGuest? Guest => _guest;
    public GuestJoinState? GuestState => _guest?.State;

    /// <summary>The party this launcher's game joined, for a guest's invites (Friends.GuestInvites): null when the watched run
    /// is not a join. Mailbox: the code is an Internet party code (its guest session exists); HostKey: the key id that join
    /// pinned from a trusted source, "" when it trusted the first hello (a pasted code).</summary>
    public Friends.GuestParty? GuestParty
    {
        get
        {
            var run = _run;
            var guest = _guest;
            if (run is not { Mode: "join" }) return null;
            var key = guest?.ExpectedHostKeyId;
            return new Friends.GuestParty(run.Code, run.Password, run.MaxPlayers, guest != null,
                key is { Length: OnlineCrypto.KeyIdLength } ? Friends.FriendCrypto.Hex(key) : "", run.HostName);
        }
    }
    /// <summary>The last join outcome sent to the statistics (tests).</summary>
    public JoinOutcome? LastOutcome { get; private set; }
    /// <summary>The window's side of come along and a failed join's messages; set before <see cref="Start"/>. Null: none.</summary>
    public Move.IMoveActions? MoveActions { get; init; }
    /// <summary>Come along and a failed join's messages (null until the client is up, or without <see cref="MoveActions"/>).</summary>
    public Move.PartyMoves? Moves { get; private set; }

    /// <summary>The identity is loaded (how: a recreated identity needs a notice).</summary>
    public event Action<IdentityLoad>? IdentityLoaded;
    /// <summary>The Worker does not answer protocol version 1: online features need a launcher update.</summary>
    public event Action? Unsupported;
    /// <summary>This PC's clock is more than two days from the server's: signed calls fail until it is set right.</summary>
    public event Action? ClockRefused;
    /// <summary>The presence socket is ready / ended.</summary>
    public event Action? Connected, Disconnected;
    public event Action<ServerFrame>? PresenceFrame;
    public event Action<HostHelloState>? HostStateChanged;
    public event Action<GuestJoinState>? GuestStateChanged;
    /// <summary>Guest codes went to the game (count).</summary>
    public event Action<int>? GuestCodesHanded;
    /// <summary>What the relay of last resort does for this run changed (<see cref="RelayLine"/>): for the launcher's log.</summary>
    public event Action<RelayLine>? RelayChanged;

    private readonly CancellationTokenSource _stop = new();
    private readonly SemaphoreSlim _sessionLock = new(1, 1);
    private readonly Dictionary<string, MailboxKeys> _keys = new(StringComparer.Ordinal);
    private Task? _loop;
    private Task? _registering;  // the start-up registration, which may outlast start-up
    private volatile GameView? _view;
    private PartyRun? _run;
    private MailboxHost? _host;
    private string? _hostTag;
    private DateTime _hostSeen;
    private MailboxGuest? _guest;
    private JoinWatch? _watch;
    private OnlineSocket? _presence;
    private HostPins? _pins;
    private RelayTokens? _relay;
    private RelayLine? _relayLine;  // the relay of last resort's tokens for this run (RelayTokens.cs)

    public OnlineService(OnlineOptions options) => Options = options;

    /// <summary>Makes <paramref name="service"/> the launcher's service and starts it (the switch is on); the old one, if
    /// any, is stopped first. Subscribe to the events before calling this.</summary>
    public static async Task StartAsync(OnlineService service)
    {
        var old = Current;
        Current = service;
        if (old != null && old != service) await old.DisposeAsync().ConfigureAwait(false);
        service.Start();
    }

    /// <summary>The master switch: on, the running service or a new one from <paramref name="make"/> (started); off, the
    /// running one is stopped and nothing is made, so no client exists and nothing contacts the Worker.</summary>
    public static OnlineService? Sync(bool on, Func<OnlineService> make)
    {
        if (!on)
        {
            _ = StopCurrentAsync();
            return null;
        }
        if (Current != null) return Current;
        var service = make();
        _ = StartAsync(service);
        return service;
    }

    /// <summary>Stops the launcher's service (the switch went off): sockets closed, no further contact.</summary>
    public static async Task StopCurrentAsync()
    {
        if (Current is { } old)
        {
            Current = null;
            await old.DisposeAsync().ConfigureAwait(false);
        }
    }

    public void Start() => _loop ??= Task.Run(RunAsync);

    /// <summary>The window's view of the game (about once a second).</summary>
    public void Update(GameView view) => _view = view;

    /// <summary>Tests: watch this run instead of the last game start.</summary>
    internal void SetRun(PartyRun? run) => _lastRunOverride = run;
    private PartyRun? _lastRunOverride;

    private async Task RunAsync()
    {
        try
        {
            Identity = await Task.Run(() => OnlineIdentity.LoadOrCreate(Options.IdentityPrimary, Options.IdentityBackup)).ConfigureAwait(false);
            IdentityLoaded?.Invoke(Identity.How);
            Client = new OnlineClient(Options.Server, Identity) { DevAddress = Options.TestClientAddress };
            Client.ClockRefused += () => ClockRefused?.Invoke();
            _pins = new HostPins(Path.Combine(Options.ConfigDir, "online-pins.json"));
            if (await Client.SupportsAsync(_stop.Token).ConfigureAwait(false) == false)
            {
                Unsupported?.Invoke();
                return;
            }
            // A new identity's registration is quick, but the server asks for more work on a busy day (PROTOCOL.md 1.13):
            // past a few seconds it goes on in the background and the game watch starts without it.
            _registering = EnsureRegisteredAsync();
            await Task.WhenAny(_registering, Task.Delay(RegisterWait, _stop.Token)).ConfigureAwait(false);
            _stop.Token.ThrowIfCancellationRequested();
            if (MoveActions != null) Moves = new Move.PartyMoves(this, MoveActions);
            var faults = 0;
            while (!_stop.IsCancellationRequested)
            {
                try
                {
                    await TickAsync().ConfigureAwait(false);
                    faults = 0;
                }
                catch (OperationCanceledException) when (_stop.IsCancellationRequested) { break; }
                catch (Exception e)
                {
                    // a tick that throws is logged and the next one runs (review T4: the service never ends on its own)
                    OnlineFaults.Note("online service", e);
                    await Task.Delay(OnlineFaults.Backoff(++faults), _stop.Token).ConfigureAwait(false);
                }
                await Task.Delay(500, _stop.Token).ConfigureAwait(false);
            }
        }
        catch (OperationCanceledException) { }
        catch (Exception e) { OnlineFaults.Note("online service start", e); }  // start-up failed: online features stay off
    }

    // ---------------------------------------------------------------- registration

    /// <summary>How long start-up waits for the registration before going on without it.</summary>
    public static TimeSpan RegisterWait { get; set; } = TimeSpan.FromSeconds(10);

    private string RegisteredFile => Path.Combine(Options.ConfigDir, "online-registered.txt");

    /// <summary>A marker of (key id, server) without either in clear.</summary>
    private string RegisteredMarker() =>
        Convert.ToHexString(SHA256.HashData(OnlineCrypto.Concat(Identity!.KeyId, Encoding.UTF8.GetBytes(Options.Server.AbsoluteUri))))[..32];

    /// <summary>Registers once per identity and server (PROTOCOL.md 2.3: before the first socket), remembered in the config dir.</summary>
    public async Task<bool> EnsureRegisteredAsync()
    {
        if (Client == null || Identity == null) return false;
        var marker = RegisteredMarker();
        try
        {
            if (File.Exists(RegisteredFile) && File.ReadAllText(RegisteredFile).Trim() == marker)
            {
                Client.Registered = true;
                return true;
            }
        }
        catch (IOException) { }
        if (await Client.RegisterAsync(_stop.Token).ConfigureAwait(false) != RegisterResult.Registered) return false;
        try
        {
            Directory.CreateDirectory(Options.ConfigDir);
            File.WriteAllText(RegisteredFile, marker + "\n");
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        return true;
    }

    // ---------------------------------------------------------------- the game watch

    private async Task TickAsync()
    {
        await TickGameAsync().ConfigureAwait(false);
        if (Moves != null) await Moves.TickAsync(_view, _lastRunOverride ?? _lastRun).ConfigureAwait(false);
    }

    private async Task TickGameAsync()
    {
        var view = _view;
        var run = _lastRunOverride ?? _lastRun;
        if (view == null || !view.Running)
        {
            await EndRunAsync().ConfigureAwait(false);
            return;
        }
        if (!ReferenceEquals(run, _run))
        {
            await EndRunAsync().ConfigureAwait(false);
            _run = run;
            if (run?.Mode == "join") _watch = WatchFor(run);
        }
        if (run == null) return;
        var status = SeamlessSession.Read(view.UserDir);
        if (status != null && RelayLine.From(status) is var line && line != _relayLine)
        {
            _relayLine = line;
            if (line != null) RelayChanged?.Invoke(line);
        }
        if (run.Mode == "host") await HostTickAsync(run, view, status).ConfigureAwait(false);
        else await GuestTickAsync(run, view, status).ConfigureAwait(false);
    }

    private JoinWatch? WatchFor(PartyRun run)
    {
        var code = run.Code;
        if (GuestCodes.DecodeParty(code) is { } party)
            return party.Lan ? null : new JoinWatch();
        // "host:port" or an address: a LAN address is not reported
        var host = code.Contains(']') ? code.Split(']')[0].TrimStart('[') : code.Split(':')[0];
        if (!IPAddress.TryParse(host, out var ip)) return new JoinWatch();
        return EndpointRules.IsPublicUnicast(ip) ? new JoinWatch() : null;
    }

    private async Task HostTickAsync(PartyRun run, GameView view, SeamlessSession.Status? status)
    {
        if (!PartyStates.Hosting(status?.role, status?.state))
        {
            if (_host != null && DateTime.UtcNow - _hostSeen > TimeSpan.FromSeconds(5)) await StopHostAsync().ConfigureAwait(false);
            return;
        }
        _hostSeen = DateTime.UtcNow;
        var code = GuestCodes.DecodeParty(PartyCodes.ReadFile(view.UserDir).Internet);
        if (code == null || !CodePolicy.InternetParty(code, Options.AllowLoopback))
        {
            await StopHostAsync().ConfigureAwait(false);
            return;
        }
        var tag = MailboxKeys.InputsTag(code, run.Password);
        if (_host != null && _hostTag == tag)
        {
            _host.UpdateGame(status);  // who the game has in its party decides the members (review S1)
            return;
        }
        await StopHostAsync().ConfigureAwait(false);
        var keys = await KeysAsync(tag, code, run.Password).ConfigureAwait(false);
        var host = new MailboxHost(Client!, keys, run.MaxPlayers, view.UserDir, CodePolicy.Internet(Options.AllowLoopback));
        host.StateChanged += s => HostStateChanged?.Invoke(s);
        host.CodesHanded += n => GuestCodesHanded?.Invoke(n);
        _host = host;
        _hostTag = tag;
        host.UpdateGame(status);
        host.Start();
        await StartRelayAsync(run, keys, true, view.UserDir).ConfigureAwait(false);
    }

    private async Task GuestTickAsync(PartyRun run, GameView view, SeamlessSession.Status? status)
    {
        if (_watch?.Observe(status?.role, status?.state, status?.network, OnlineEnvelope.NowMs()) is { } outcome)
            await ReportAsync(outcome).ConfigureAwait(false);
        if (_guest == null)
        {
            if (GuestCodes.DecodeParty(run.Code) is not { } code || !CodePolicy.InternetParty(code, Options.AllowLoopback)) return;
            var tag = MailboxKeys.InputsTag(code, run.Password);
            var keys = await KeysAsync(tag, code, run.Password).ConfigureAwait(false);
            if (!ReferenceEquals(_run, run)) return;
            var guest = new MailboxGuest(Client!, keys, view.UserDir, CodePolicy.Internet(Options.AllowLoopback), _pins, ExpectedHostFor(run.Code));
            guest.StateChanged += s => GuestStateChanged?.Invoke(s);
            _guest = guest;
            guest.Start();
            await StartRelayAsync(run, keys, false, view.UserDir).ConfigureAwait(false);
        }
        _guest.Update(status);
    }

    /// <summary>The relay of last resort's tokens for this run (the player's option on; none for a moved guest).</summary>
    private async Task StartRelayAsync(PartyRun run, MailboxKeys keys, bool host, string userDir)
    {
        await StopRelayAsync().ConfigureAwait(false);
        if (!run.Relay || Client == null) return;
        _relay = new RelayTokens(Client, keys.Id, host, userDir);
        _relay.Start();
    }

    /// <summary>Host: a relay pass for one invader (<see cref="RelayTokens.InvaderPassAsync"/>); null without a relay.</summary>
    public async Task<Lobby.LobbyRelayPass?> InvaderRelayPassAsync()
    {
        if (_relay is not { } relay) return null;
        using var timeout = new CancellationTokenSource(8000);
        try { return await relay.InvaderPassAsync(timeout.Token).ConfigureAwait(false); }
        catch (Exception e) when (e is OperationCanceledException or System.Net.Http.HttpRequestException or IOException) { return null; }
    }

    private async Task StopRelayAsync()
    {
        if (_relay == null) return;
        var relay = _relay;
        _relay = null;
        await relay.DisposeAsync().ConfigureAwait(false);
    }

    private async Task<MailboxKeys> KeysAsync(string tag, PartyCodeInfo code, string password)
    {
        if (_keys.TryGetValue(tag, out var keys)) return keys;
        keys = await Task.Run(() => MailboxKeys.From(code, password), _stop.Token).ConfigureAwait(false);
        if (_keys.Count > 8) _keys.Clear();
        _keys[tag] = keys;
        return keys;
    }

    private async Task ReportAsync(JoinOutcome outcome)
    {
        LastOutcome = outcome;
        if (Client == null) return;
        // its own 15 s deadline, not the service's token: an attempt that ends as the launcher closes is still counted
        await Client.PostAsync("/v1/stats/join", new JsonObject { ["outcome"] = JoinWatch.Name(outcome) }, CancellationToken.None).ConfigureAwait(false);
    }

    private async Task EndRunAsync()
    {
        if (_watch?.End(OnlineEnvelope.NowMs()) is { } outcome) await ReportAsync(outcome).ConfigureAwait(false);
        _watch = null;
        _run = null;
        await StopRelayAsync().ConfigureAwait(false);
        await StopHostAsync().ConfigureAwait(false);
        if (_guest != null)
        {
            var guest = _guest;
            _guest = null;
            await guest.DisposeAsync().ConfigureAwait(false);
        }
    }

    private async Task StopHostAsync()
    {
        if (_host == null) return;
        var host = _host;
        _host = null;
        _hostTag = null;
        await host.DisposeAsync().ConfigureAwait(false);
    }

    // ---------------------------------------------------------------- actions for the UI

    /// <summary>"New party code" (the hello was refused: someone else holds this code's mailbox): while hosting, the game's
    /// own new_code command; otherwise a new secret in party_secret.txt for the next Host start.</summary>
    public void NewPartyCode(string userDir, bool gameRunning, bool password)
    {
        if (gameRunning && _host != null) PartyCommandWriter.Write(userDir, PartyAction.NewCode);
        else PartyCodes.RenewSecret(userDir, password);
    }

    /// <summary>The player trusts the host identity that answered instead of the pinned one.</summary>
    public void TrustHost() => _guest?.TrustHost();

    // ---------------------------------------------------------------- presence (for the friends / lobby steps)

    /// <summary>Opens the presence socket (idempotent; after registration). Frames arrive on <see cref="PresenceFrame"/>.</summary>
    public OnlineSocket? StartPresence()
    {
        if (Client == null || _stop.IsCancellationRequested) return null;
        if (_presence != null) return _presence;
        _presence = new OnlineSocket(Client, "presence", "/v1/ws/presence");
        _presence.Ready += _ => Connected?.Invoke();
        _presence.Disconnected += _ => Disconnected?.Invoke();
        _presence.Frame += f => PresenceFrame?.Invoke(f);
        _presence.Start();
        return _presence;
    }

    public Task<bool> SendPresenceAsync(JsonObject frame) => _presence?.SendAsync(frame) ?? Task.FromResult(false);

    /// <summary>Stops everything. Each step runs whatever the ones before it threw (review T4: Online features off must
    /// close every socket), and nothing is passed on.</summary>
    public async ValueTask DisposeAsync()
    {
        _stop.Cancel();
        async Task Step(string what, Func<Task> step)
        {
            try { await step().ConfigureAwait(false); }
            catch (OperationCanceledException) { }
            catch (Exception e) { OnlineFaults.Note("online service end: " + what, e); }
        }
        await Step("loop", async () => { if (_loop != null) await _loop.ConfigureAwait(false); }).ConfigureAwait(false);
        await Step("registration", async () => { if (_registering != null) await _registering.ConfigureAwait(false); }).ConfigureAwait(false);
        await Step("run", EndRunAsync).ConfigureAwait(false);
        await Step("moves", async () => { if (Moves != null) await Moves.DisposeAsync().ConfigureAwait(false); }).ConfigureAwait(false);
        await Step("presence", async () => { if (_presence != null) await _presence.DisposeAsync().ConfigureAwait(false); }).ConfigureAwait(false);
        await Step("client", () => { Client?.Dispose(); return Task.CompletedTask; }).ConfigureAwait(false);
        if (Current == this) Current = null;
    }
}
