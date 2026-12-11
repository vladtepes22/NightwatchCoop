using System.Windows.Threading;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Core.Online.Lobby;
using BloodborneLauncher.Views;

namespace BloodborneLauncher
{
    /// <summary>The online features' hooks in the window (friends.md step 3): start / stop the service with the master switch,
    /// hand it the game's view once a second, and show its notices. Network work never runs on this thread.</summary>
    public partial class MainWindow
    {
        private DispatcherTimer? _onlineTimer;
        private bool _slotNoticeShown;

        /// <summary>Starts or stops the online service to match the "Online features" switch (also called when it changes).</summary>
        internal void SyncOnlineFeatures()
        {
            var ws = Workspace.Current;
            var service = OnlineService.Sync(ws.Settings.Bool(OnlineService.SettingKey), MakeService);
            // Friends over this service (friends.md D, step 5); without one the friends features are absent (the demo aside).
            FriendsController.TransportFactory = service == null ? null
                : () => OnlineService.Current is { } current ? new LiveFriendsTransport(new OnlineFriendsLink(current)) : null;
            SyncFriends();
            SyncLobby(service);
            if (service == null) _broadcasts?.Off();  // the owner's broadcast goes with the online features
            if (_onlineTimer == null)
            {
                _onlineTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(1) };
                _onlineTimer.Tick += (_, _) =>
                {
                    _broadcasts?.Tick();
                    if (OnlineService.Current is { } current)
                        current.Update(new GameView(ws.Game.Running, GameEnvironment.UserDir(ws.Settings)));
                };
                _onlineTimer.Start();
            }
        }

        private static bool _faultsLogged;

        private OnlineService MakeService()
        {
            var ws = Workspace.Current;
            if (!_faultsLogged)
            {
                _faultsLogged = true;
                // review T4: a caught fault in the online pieces is logged (where and the exception type, no data) and they go on
                OnlineFaults.Faulted += (where, type) => Ui(() => Workspace.Current?.Log(
                    L.F($"Online features: an error was caught in {where} ({type}); they keep running."), LogLevel.Warn));
            }
            // A saved server address outside the project's domain (an older launcher took any https host from the release
            // notes) is never used: said once, then forgotten.
            if (OnlineOptions.SavedServerRefused(ws.Settings.Str(OnlineService.ServerSettingKey)))
            {
                ws.Settings.Set(OnlineService.ServerSettingKey, "");
                ws.SaveSoon();
                ws.Log(L.F($"Online features: the saved server address is outside {OnlineOptions.ProjectDomain}; it was removed and the built-in one is used."), LogLevel.Warn);
            }
            var service = new OnlineService(OnlineOptions.ForLauncher(ws.Settings.Str(OnlineService.ServerSettingKey))) { MoveActions = new MoveActions() };
            service.IdentityLoaded += how => Ui(() => { OnIdentityLoaded(how); SyncLobby(OnlineService.Current); });
            service.Unsupported += () => Ui(() => ws.Log(L.T("Online features need a launcher update: the server no longer answers this version."), LogLevel.Warn));
            service.ClockRefused += () => Ui(() => ws.Log(L.T("Online features: this PC's date and time are more than two days off. Set them right (Windows Settings, Time & language), then restart the launcher."), LogLevel.Warn));
            service.HostStateChanged += state => Ui(() => OnHostState(service, state));
            service.GuestStateChanged += state => Ui(() => OnGuestState(service, state));
            service.GuestCodesHanded += n => Ui(() => ws.Log(n == 1
                ? L.T("Online: a guest's connection code arrived and was passed to the game.")
                : L.F($"Online: {n} guests' connection codes arrived and were passed to the game."), LogLevel.Info));
            service.RelayChanged += line => Ui(() => ws.Log(line.Kind switch
            {
                RelayLine.GuestRelayed => L.T("Connection: Relay. You are connected to the host through the relay server (encrypted between you and the host)."),
                RelayLine.GuestFailed => L.T("Connection: the relay server could not connect you to the host either."),
                RelayLine.HostGuests => line.Guests == 1
                    ? L.T("Connection: Relay. A guest is connected to your party through the relay server.")
                    : L.F($"Connection: Relay. {line.Guests} guests are connected to your party through the relay server."),
                _ => L.T("Connection: the relay server did not answer; guests who cannot reach you directly cannot join."),
            }, line.Kind is RelayLine.GuestFailed or RelayLine.HostFailed ? LogLevel.Warn : LogLevel.Info));
            return service;
        }

        private void Ui(Action action) => Dispatcher.BeginInvoke(action);

        private OnlineLobbyTransport? _lobby;

        /// <summary>The public lobby's transport and identity (friends.md G): set together once the service's identity is loaded
        /// (LobbyHostFeed makes its host only with both), null while the switch is off.</summary>
        private void SyncLobby(OnlineService? service)
        {
            if (service?.Identity is { } identity)
            {
                if (_lobby != null && LobbyService.Transport == _lobby && LobbyService.Identity == identity) return;
                _lobby?.Dispose();
                _lobby = new OnlineLobbyTransport(service);
                LobbyService.Identity = identity;
                LobbyService.Transport = _lobby;
                _lobby.Start();
            }
            else if (service == null)
            {
                if (_lobby != null && LobbyService.Transport == _lobby) { LobbyService.Transport = null; LobbyService.Identity = null; }
                _lobby?.Dispose();
                _lobby = null;
            }
        }

        private void OnIdentityLoaded(IdentityLoad how)
        {
            if (how == IdentityLoad.Recreated)
                Prompt.Tell(L.T("Online features"), L.T("This PC's online identity could not be read and a new one was made. Friends who added you before need to add your new friend code."));
            else if (how == IdentityLoad.NotSaved)
                Workspace.Current.Log(L.T("Online features: this PC's identity could not be saved; it lasts until the launcher closes."), LogLevel.Warn);
        }

        private void OnHostState(OnlineService service, HostHelloState state)
        {
            if (state != HostHelloState.SlotTaken || _slotNoticeShown) return;
            _slotNoticeShown = true;
            var ws = Workspace.Current;
            // Online shows no party code (friends and the lobby carry it); Local hosts hand theirs out
            var online = !HostTypes.IsLan(ws.Settings);
            if (!Prompt.Confirm(L.T("Someone else is using your party code"),
                    online
                        ? L.T("Another launcher answers for your party (the same settings on a second PC?), so guests' connection details cannot reach you automatically. A new party code fixes this; friends and the lobby get it by themselves.")
                        : L.T("Another launcher answers for your party code, so guests' connection codes cannot reach you automatically. A new party code fixes this; give guests the new code."),
                    L.T("New party code")))
                return;
            try
            {
                service.NewPartyCode(GameEnvironment.UserDir(ws.Settings), ws.Game.Running, ws.Settings.PartyPassword.Length > 0);
                ws.Log(online ? L.T("A new party code was made; friends and the lobby use it from now on.")
                              : L.T("A new party code was made; share the new code with your guests."), LogLevel.Good);
                _slotNoticeShown = false;
            }
            catch (Exception e) when (e is System.IO.IOException or UnauthorizedAccessException)
            {
                ws.Log(L.T("Could not make a new party code: ") + e.Message, LogLevel.Warn);
            }
        }

        private void OnGuestState(OnlineService service, GuestJoinState state)
        {
            var ws = Workspace.Current;
            switch (state)
            {
                case GuestJoinState.Sent:
                    // a pasted code trusts the first launcher that answers: its friend code's tail says who that was (review S4)
                    if (service.Guest is { HostExpected: false, HostFriendCode: { } code })
                        ws.Log(L.F($"Online: your connection code was sent to the host's launcher (friend code ending {Core.Online.Friends.FriendRows.Tail(code)}). If that is not your host's, ask them for a new party code."), LogLevel.Info);
                    else ws.Log(L.T("Online: your connection code was sent to the host's launcher."), LogLevel.Info);
                    break;
                case GuestJoinState.WrongHost:
                    ws.Log(L.T("Online: the launcher answering for this party is not the one expected; your connection code was not sent."), LogLevel.Warn);
                    break;
                case GuestJoinState.HostChanged:
                    if (Prompt.Confirm(L.T("The host's launcher changed"),
                            L.T("A different launcher than last time answers for this party code. If the host reinstalled or moved PCs, send your connection code anyway; if you are not sure, ask the host for a new party code."),
                            L.T("Send anyway")))
                        service.TrustHost();
                    break;
            }
        }
    }
}
