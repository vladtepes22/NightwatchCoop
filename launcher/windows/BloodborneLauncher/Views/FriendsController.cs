using System.IO;
using System.Windows;
using System.Windows.Threading;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;

namespace BloodborneLauncher.Views;

/// <summary>
/// The friends features in the launcher window (friends.md D): makes the service over the client session's transport (or
/// the demo), feeds it this player's state every couple of seconds (sent only on change), keeps the game's Friends page file
/// and reads its requests while the game runs, routes invites (in game / pop-up / Windows notification, one route per
/// invite), joins and invites, and renews the party code on remove / block with the privacy notice.
/// </summary>
public sealed class FriendsController : IFriendsColumnHost
{
    /// <summary>The launcher setting of the Host tab's "Friends can see and join my party" (default on, "Open" 1).</summary>
    public const string OpenKey = "friends_open";

    /// <summary>The online client session sets this when it starts (its <see cref="IFriendsTransport"/> over OnlineService).
    /// Without it the friends features are absent unless BB_FRIENDS_DEMO=1.</summary>
    public static Func<IFriendsTransport?>? TransportFactory { get; set; }

    public static bool Available => DemoFriendsTransport.Enabled || TransportFactory != null;

    public static FriendsController? Current { get; private set; }

    private readonly MainWindow _window;
    private readonly DispatcherTimer _timer = new() { Interval = TimeSpan.FromSeconds(1) };
    private GameBridge? _bridge;
    private string? _bridgeDir;
    private bool _gameWasRunning;
    private PendingInvite? _inGame;
    private int _ticks;
    private OwnState? _state;
    private SeamlessSession.Status? _status;
    private InviteOffer _offer = InviteOffer.NotHosting;
    private HostInvite? _hostInvite;  // a "host first" invite waiting for this player's party to open
    private string _modsLabel = "";
    private bool _modsBusy;
    private string? _tunnelIp;
    private long _tunnelAt = long.MinValue;
    private LocalMods? _local;
    private long _localAt = long.MinValue;

    public FriendsService Service { get; }
    public FriendsColumn Column { get; }
    public InvitePopup Popup { get; }
    public bool Demo { get; }

    private static Workspace Ws => Workspace.Current;
    private static LauncherSettings S => Ws.Settings;

    /// <summary>The controller for this window, or null when there are no friends features.</summary>
    public static FriendsController? Create(MainWindow window)
    {
        var demo = DemoFriendsTransport.Enabled;
        var transport = demo ? new DemoFriendsTransport(OwnPrefix) : TransportFactory?.Invoke();
        if (transport == null) return null;
        return Current = new FriendsController(window, transport, demo);
    }

    private FriendsController(MainWindow window, IFriendsTransport transport, bool demo)
    {
        _window = window;
        Demo = demo;
        // "Appear offline" is kept across restarts (the demo keeps nothing).
        Service = new FriendsService(transport, hidden: !demo && CoopHostMode.AppearOffline(S))
        {
            RouteNow = RouteNow,
            Names = new FriendNames(demo ? null : Path.Combine(Paths.ConfigDir, "online-friend-names.json")),
        };
        Service.HiddenChanged += hidden =>
        {
            if (demo) return;
            S.Set(CoopHostMode.AppearOfflineKey, hidden ? "1" : "0");
            Ws.SaveSoon();
            Core.Online.Lobby.LobbyHostFeed.Tick(Ws);  // the lobby row goes, or comes back, now
        };
        Column = new FriendsColumn(Service, this);
        Popup = new InvitePopup();
        Service.Changed += () => { Column.Refresh(); window.FriendsChanged(); };
        Service.InviteArrived += Arrived;
        Service.InviteDropped += (name, why) => Ws.Log($"Invite{(name.Length > 0 ? " from " + name : "")} not shown: {why}", LogLevel.Warn);
        Service.InviteGone += Gone;
        Service.SecretRenewalNeeded += () => RenewPartyCode(privacy: true);
        // a guest's invite joins its host's party: that host's key and name (PendingInvite.HostKeyId / HostName)
        Popup.JoinClicked += (invite, verdict) => { Service.Take(invite); _ = JoinAsync(invite.HostKeyId, invite.HostName, invite.Invite.Party, verdict, confirmed: false); };
        Popup.IgnoreClicked += invite => Service.Ignore(invite);
        InviteNotice.Opened += invite =>
        {
            window.BringToFront();
            if (Service.Invites.Current == invite) Popup.Show(invite, Verdict(invite.Invite.Party));
        };
        // The launcher came to the front by itself (its taskbar button): the pop-up in it is the prompt now, the notice goes.
        window.Activated += (_, _) => { if (Service.Invites.Current is { } open) InviteNotice.Withdraw(open); };
        _timer.Tick += (_, _) => Tick();
        _timer.Start();
        Service.Start();
    }

    /// <summary>The friends features went away (the "Online features" switch went off, or the window closed): the timer stops,
    /// the transport closes, prompts go, and the game's Friends page file is removed.</summary>
    public void Shutdown()
    {
        _timer.Stop();
        if (Service.Invites.Current is { } open) Gone(open);
        if (_gameWasRunning) _bridge?.GameStopped();
        Service.Dispose();
        if (Current == this) Current = null;
    }

    private static string OwnPrefix => PartyDiscovery.BuildPrefix(Updater.ReleaseVersion());

    // ---------------------------------------------------------------- IFriendsColumnHost

    public string OwnName => SeamlessSettings.Name(S);
    public string OwnBuildPrefix => OwnPrefix;
    public bool SelfHosting => _state is { GameRunning: true, Role: "host" };
    /// <summary>This player's Invite now (GuestInvites.Offer): as a host, as a guest of someone's party, or hosting first.</summary>
    public InviteOffer Invites => _offer;

    public string? ModsDoubt(FriendStatus status)
    {
        if (status.Mods.Length == 0 || _local is not { } local) return null;
        var advice = CuratedMods.JoinAdvice(status.Mods, local);
        if (advice.PatchesDiffer) return L.T("The host's game patches differ from yours.");
        return advice.Kind switch
        {
            JoinKind.Join or JoinKind.GetNocturne or JoinKind.BuildWorld => null,
            JoinKind.NocturneNotAvailable => string.Format(L.T("The host plays Nocturne {0}, which this launcher can't fetch."), advice.Version),
            JoinKind.Modded or JoinKind.ModdedUnchecked or JoinKind.MismatchJoinAnyway => L.T("The host's mods may differ from yours."),
            _ => CuratedMods.WorldProblemText(advice) ?? L.T("The host's mods may differ from yours."),
        };
    }

    public void Join(Friend friend, JoinVerdict verdict)
    {
        if (friend.Status is { } party) _ = JoinAsync(friend.KeyId, friend.Name, party, verdict, confirmed: false);
    }

    public void Invite(Friend friend) => _ = InviteAsync(friend, fromGame: false);

    /// <summary>An invite to a friend, the way this player's offer says (GuestInvites): as the host, as a guest of someone's
    /// party (the host's party and key), or hosting first and inviting once the party is open. From the game's Friends page
    /// the outcome goes to the activity log only (no launcher dialog over the game); a restart asks first only from here.</summary>
    private async Task InviteAsync(Friend friend, bool fromGame)
    {
        var offer = _offer = Offer();
        string? error;
        switch (offer.Way)
        {
            case InviteWay.Host:
                await SendAsHostAsync(friend, fromGame);
                return;
            case InviteWay.Guest:
                var party = OnlineService.Current?.GuestParty is { } guest
                    ? GuestInvites.Build(guest with { HostName = offer.PartyHost }, _status, OwnPrefix, await GuestModsLabelAsync())
                    : null;
                // the offer can be out of date by a tick: the key and code are checked again here
                error = party == null || party.HostKey != offer.HostKey ? GuestInvites.Text(NoInvite.HostOnly) : await Service.InviteAsync(friend.KeyId, party);
                if (error == null) Ws.Log(string.Format(L.T("Invite to {0}'s party sent to {1}."), offer.PartyHost, friend.Name), LogLevel.Good);
                break;
            case InviteWay.HostFirst:
                await HostThenInviteAsync(friend, offer.Step, fromGame);
                return;
            default:
                error = GuestInvites.Text(offer.Why);
                break;
        }
        if (error == null) return;
        if (fromGame) Ws.Log(error, LogLevel.Warn);
        else Prompt.Tell(L.T("Invite"), error);
    }

    private async Task SendAsHostAsync(Friend friend, bool fromGame)
    {
        var error = !SelfHosting || _state == null
            ? L.T("Host a party first: invites carry your party code.")
            : await Service.InviteAsync(friend.KeyId, OwnStatus.BuildInvite(_state));
        if (error == null) Ws.Log(string.Format(L.T("Invite sent to {0}."), friend.Name), LogLevel.Good);
        else if (fromGame) Ws.Log(error, LogLevel.Warn);
        else Prompt.Tell(L.T("Invite"), error);
    }

    /// <summary>The mods label a guest's invite carries: this PC's (the join made it the host's), computed now if the cache
    /// has none yet.</summary>
    private async Task<string> GuestModsLabelAsync()
    {
        if (_modsLabel.Length > 0) return _modsLabel;
        var dir = GameEnvironment.ModsDir(S);
        var settings = S;
        return _modsLabel = await Task.Run(() => CuratedMods.HostLabel(settings, dir) ?? "-");
    }

    /// <summary>In nobody's party (GuestInvites, HostStep): the game hosts first (a closed game starts as a host; an unlinked
    /// Join game restarts as a host and its character continues, under the black cover; a host game waits for its party to
    /// open), then <see cref="Tick"/> sends the invite once the party is open (<see cref="HostInvite"/>). One at a time: a
    /// newer one replaces it.</summary>
    private async Task HostThenInviteAsync(Friend friend, HostStep step, bool fromGame)
    {
        if (step != HostStep.Wait && !fromGame)
        {
            var text = step == HostStep.Restart
                ? string.Format(L.T("Host a party and invite {0}? Your game restarts as a host and your character continues."), friend.Name)
                : string.Format(L.T("Start the game as a host and invite {0}?"), friend.Name);
            if (!Prompt.Confirm(L.T("Invite"), text, L.T("Host and invite"))) return;
        }
        var pending = new HostInvite(friend.KeyId, friend.Name, DateTimeOffset.UtcNow + GuestInvites.HostWait) { Started = step == HostStep.Wait };
        _hostInvite = pending;
        Ws.Log(string.Format(L.T("The invite to {0} goes out once your party is open."), friend.Name), LogLevel.Step);
        if (step == HostStep.Wait) return;
        _window.ShowFriends(false);
        var ok = await _window.FriendsPlayPage().HostForInviteAsync(step == HostStep.Restart, friend.Name);
        if (!ReferenceEquals(_hostInvite, pending)) return;
        if (ok) _hostInvite = pending with { Started = true };
        else
        {
            _hostInvite = null;
            Ws.Log(string.Format(L.T("The invite to {0} was not sent: the game did not start as a host."), friend.Name), LogLevel.Warn);
        }
    }

    /// <summary>The "host first" invite, every tick: sent once the party is open, dropped at its deadline or when the game
    /// that should host ended.</summary>
    private void TickHostInvite()
    {
        if (_hostInvite is not { } wait) return;
        var hosting = _state is { GameRunning: true, Role: "host" } s && OwnStatus.BuildInvite(s) != null;
        switch (wait.Step(DateTimeOffset.UtcNow, Ws.Game.Running, hosting))
        {
            case HostInvite.Next.Send:
                _hostInvite = null;
                if (Service.Find(wait.FriendKey) is { } friend) _ = SendAsHostAsync(friend, fromGame: true);
                break;
            case HostInvite.Next.Drop:
                _hostInvite = null;
                Ws.Log(string.Format(L.T("The invite to {0} was not sent: your party did not open in time."), wait.FriendName), LogLevel.Warn);
                break;
        }
    }

    /// <summary>This player's Invite offer from what the launcher sees now (GuestInvites.Offer).</summary>
    private InviteOffer Offer()
    {
        var running = Ws.Game.Running;
        var status = running ? _status : null;
        var guest = Core.Online.OnlineService.Current?.GuestParty;
        // the host's name as the game shows it (party_status), else the one the join started with
        if (guest != null && _state is { HostName.Length: > 0 } own) guest = guest with { HostName = own.HostName };
        return GuestInvites.Offer(new InviteInputs(running, Core.Online.OnlineService.StartMode ?? "", status?.role ?? "", status?.state ?? "",
            _state is { GameRunning: true, Role: "host" } s && OwnStatus.BuildInvite(s) != null, S.Str("party_mode"), guest));
    }

    public bool Copy(string text)
    {
        if (text.Length == 0) return false;  // the friend code is known once the identity is loaded
        if (ClipboardText.Set(text, out var holder))
        {
            Ws.Log(L.T("Friend code copied."), LogLevel.Good);
            return true;
        }
        Prompt.Tell(L.T("Friends"), ClipboardText.Busy(holder));
        return false;
    }

    public void Close() => _window.ShowFriends(false);

    // ---------------------------------------------------------------- the tick

    private void Tick()
    {
        var now = DateTimeOffset.UtcNow;
        Service.Tick();
        Popup.TimeLeft(now);
        var running = Ws.Game.Running;
        if (running != _gameWasRunning) GameChanged(running);
        if (_ticks++ % 2 == 0)
        {
            _ = Service.UpdateOwnAsync(_state = ReadOwnState(running));
            var offer = Offer();
            if (offer != _offer) { _offer = offer; Column.Refresh(); }
        }
        TickHostInvite();
        if (running && _bridge != null)
        {
            _bridge.WriteFriends(GameBridge.Rows(Service.Friends, _offer));
            foreach (var request in _bridge.ReadNewRequests()) GameRequest(request);
            _bridge.Pump();
        }
        RefreshCaches();
    }

    private void GameChanged(bool running)
    {
        _gameWasRunning = running;
        var dir = GameEnvironment.UserDir(S);
        if (running)
        {
            if (_bridge == null || _bridgeDir != dir) { _bridge = new GameBridge(dir); _bridgeDir = dir; }
            _bridge.SkipExisting();
            _modsLabel = "";
            return;
        }
        _bridge?.GameStopped();
        // The question in game went with the game: the invite, if still valid, is answered in the launcher instead.
        if (_inGame is { } asked && Service.Invites.Current == asked)
        {
            _inGame = null;
            ShowInvite(asked);
        }
    }

    /// <summary>The slower facts, refreshed in the background: the mods label while hosting, the VPN tunnel address, the
    /// local mods for the Join gate's doubts.</summary>
    private void RefreshCaches()
    {
        var now = Environment.TickCount64;
        // a guest's too: its invites carry the label of the mods its join set up (the host's)
        if (_state is { GameRunning: true, Role: "host" or "guest" } && _modsLabel.Length == 0 && !_modsBusy)
        {
            _modsBusy = true;
            _ = Task.Run(() => CuratedMods.HostLabel(S, GameEnvironment.ModsDir(S)) ?? "-").ContinueWith(t =>
            {
                _modsLabel = t.IsCompletedSuccessfully ? t.Result : "-";
                _modsBusy = false;
            }, TaskScheduler.FromCurrentSynchronizationContext());
        }
        if (now - _tunnelAt > 10_000)
        {
            _tunnelAt = now;
            _ = Task.Run(() => VpnLobby.TunnelIp(NetworkRoute.Enumerate())).ContinueWith(t => _tunnelIp = t.IsCompletedSuccessfully ? t.Result : null,
                TaskScheduler.FromCurrentSynchronizationContext());
        }
        if (now - _localAt > 15_000)
        {
            _localAt = now;
            _ = Task.Run(() => CuratedMods.Local(S, GameEnvironment.ModsDir(S), null)).ContinueWith(t =>
            {
                if (t.IsCompletedSuccessfully) { _local = t.Result; Column.Refresh(); }
            }, TaskScheduler.FromCurrentSynchronizationContext());
        }
    }

    /// <summary>This player's state for the status: role, area and players from party_status.json, the party code of its
    /// route (the Internet code, or the tunnel address on the Nightwatch VPN), the password, the mods label and world code.</summary>
    private OwnState ReadOwnState(bool running)
    {
        var status = _status = running ? SeamlessSession.Read(S) : null;
        var hosting = PartyStates.Hosting(status?.role, status?.state);
        var vpn = HostTypes.OnVpnRoute(S);  // an Online party on the Nightwatch VPN route
        var port = int.TryParse(S.Str("party_port"), out var p) && p is >= 1 and <= 65535 ? p : NetworkRoute.DefaultPort;
        var internet = hosting && !vpn ? PartyCodes.ReadFile(GameEnvironment.UserDir(S)).Internet : "";
        var max = int.TryParse(PartyDiscovery.PartySize(int.TryParse(S.Str("party_max"), out var m) ? m : 0) ?? "3", out var size) ? size : 3;
        return OwnStateReader.From(new OwnInputs(running, status, internet, vpn, _tunnelIp, port, SeamlessSettings.Password(S),
            CoopHostMode.FriendsOpen(S), max, OwnPrefix, _modsLabel, SeamlessSettings.Name(S)));
    }

    // ---------------------------------------------------------------- invites

    private InviteRoute RouteNow() =>
        InviteRouting.Route(Ws.Game.Running, Ws.Game.Running ? SeamlessSession.Read(S)?.role : null, !_window.IsVisible ? LauncherView.Hidden : _window.WindowState == WindowState.Minimized ? LauncherView.Minimized : LauncherView.Visible);

    private JoinVerdict Verdict(FriendStatus party) => JoinGate.Decide(party, OwnPrefix, ModsDoubt);

    private void Arrived(PendingInvite invite)
    {
        Ws.Log($"Invite from {invite.FromName} arrived: shown {(invite.Route == InviteRoute.InGame && _bridge != null ? "in the game" : invite.Route == InviteRoute.Notification ? "as a notification (no party game to ask in)" : "in the launcher (no party game to ask in)")}", LogLevel.Step);
        switch (invite.Route)
        {
            case InviteRoute.InGame when _bridge != null:
                _inGame = invite;
                // a guest's invite: the question names the party's host and the guest who sent it
                var via = invite.ViaGuest ? invite.FromName : "";
                if (_state is { Role: "host", Players: > 1 } host)
                    _bridge.Ask(invite.AskId, "invite_host", invite.HostName, count: Math.Min(8, host.Players - 1), via: via);
                else
                    _bridge.Ask(invite.AskId, "invite", invite.HostName, _state is { Role: "guest" } guest ? guest.HostName : "", via: via);
                break;
            default:
                ShowInvite(invite);
                break;
        }
    }

    /// <summary>An invite outside the game (<see cref="PopupFront"/>): the pop-up in the launcher's window, which comes back
    /// and to the front when it was minimized or behind other windows; while a game runs (one that is in no party, so it
    /// can't ask) the launcher stays where it is and a small notice above the game says so instead, without taking its
    /// input. The pop-up is filled in either way, so it is there however the player opens the launcher.</summary>
    private void ShowInvite(PendingInvite invite)
    {
        var plan = WindowFront.Plan(_window);
        Popup.Show(invite, Verdict(invite.Invite.Party), focus: plan != PopupPlan.AloneOnTop);
        if (plan == PopupPlan.AloneOnTop) InviteNotice.Announce(invite, _window);
        else if (!_window.IsActive) _window.BringToFront();  // also in front of the launcher's own other windows
    }

    private void Gone(PendingInvite invite)
    {
        Popup.Hide(invite);
        InviteNotice.Withdraw(invite);
        if (_inGame == invite)
        {
            _bridge?.CancelAsk(invite.AskId);
            _inGame = null;
        }
    }

    /// <summary>What the game wrote: an answer to an invite question, or an Invite pressed on its Friends page.</summary>
    private void GameRequest(GameRequest request)
    {
        if (request.Type == "invite")
        {
            if (Service.Find(request.To) is { } friend) _ = InviteAsync(friend, fromGame: true);
            return;
        }
        if (_inGame is not { } asked || request.Id != asked.AskId) return;
        _inGame = null;
        switch (request.Answer)
        {
            case "yes":
                Service.Take(asked);
                // invite_host: the guests are asked to come along first (InviteRouting.OnInvite), then the join; a guest's
                // invite goes to its host's party: that host's key is the one pinned, for this join and the guests' too
                _ = InviteRouting.OnInvite(request.Kind, asked.HostName, asked.Invite.Party,
                    () => JoinAsync(asked.HostKeyId, asked.HostName, asked.Invite.Party, Verdict(asked.Invite.Party), confirmed: true), asked.HostKeyId);
                break;
            case "no": Service.Ignore(asked); break;
            default: Service.Dismiss(asked); break;
        }
    }

    /// <summary>Join a friend's party. <paramref name="keyId"/>: the friend's key id, which the guest session expects to answer
    /// for the party code (a hello from any other launcher is not trusted: friends-security.md 4 D).</summary>
    private async Task JoinAsync(string keyId, string name, FriendStatus party, JoinVerdict verdict, bool confirmed)
    {
        if (!verdict.CanJoin)
        {
            if (verdict.Why != null) Prompt.Tell(L.T("Join ") + name, verdict.Why);
            return;
        }
        if (Demo)
        {
            Prompt.Tell(L.T("Friends demo"), string.Format(L.T("Here the game would start and join {0}'s party ({1})."), name, FriendRows.Line(party)) +
                (verdict.Vpn ? " " + L.T("The Nightwatch VPN would connect first.") : ""));
            return;
        }
        _window.ShowFriends(false);
        await _window.FriendsPlayPage().JoinFriendAsync(name, party, verdict, confirmed, keyId);
    }

    // ---------------------------------------------------------------- party code

    /// <summary>A new party secret: at once while the game hosts (the game's new_code), else in party_secret.txt for the next
    /// Host start. <paramref name="privacy"/>: after a remove / block, with the privacy notice (user, 10 Dec).</summary>
    public static void RenewPartyCode(bool privacy)
    {
        var dir = GameEnvironment.UserDir(S);
        try
        {
            var hosting = Ws.Game.Running && SeamlessSession.Read(S)?.role == "host";
            if (hosting)
            {
                if (Current?._bridge is { } bridge) bridge.Command(PartyAction.NewCode);
                else PartyCommandWriter.NewCode(dir);
            }
            else PartyCodes.RenewSecret(dir, S.PartyPassword.Length > 0);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            Prompt.Tell(L.T("Party code"), L.F($"The party code could not be renewed: {e.Message}"));
            return;
        }
        Current?._window.FriendsPlayPageIfMade()?.RefreshPartyCode();
        Prompt.Tell(L.T("Party code"), privacy
            ? L.T("To ensure your privacy, your code has been refreshed to keep this person from reaching your lobby.")
            : L.T("Your party code is new. Anyone who had the old one needs the new code; friends get it through the friends list."));
    }
}
