using System.Windows;
using System.Windows.Controls;
using BloodborneLauncher.Core;
using System.IO;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Core.Online.Lobby;
using Wpf.Ui.Controls;
using TextBlock = System.Windows.Controls.TextBlock;

namespace BloodborneLauncher.Views;

/// <summary>Join: the public lobby (friends.md G), above the parties heard on the local network; its rows only while online
/// features are on (<see cref="LobbyService.Transport"/>). The list is fetched only while this page shows Join (about every
/// 15 s). Join asks the host for its code (the password first for a passworded party), then starts the game as a pasted
/// code would. A friend's passworded party is joined the same way from the friends column
/// (<see cref="FriendLobbyCodeAsync"/>).</summary>
public sealed partial class PlayPage
{
    private readonly LobbyBrowser _publicBrowser = new(() => LobbyService.Transport);
    private readonly StackPanel _publicList = new();
    private string _publicSignature = "\0";
    /// <summary>The lobby list, for its status and count lines (<see cref="ShowLobbyLines"/>): every row (the own one aside),
    /// the rows the filters hide, and the rows drawn.</summary>
    private (int Total, int Hidden, int Shown) _netRows;
    /// <summary>A row's join state (by row key): the line under it, and whether it is a refusal (red).</summary>
    private readonly Dictionary<string, (string Text, bool Bad)> _publicStates = new(StringComparer.Ordinal);
    private bool _publicJoining;
    private IReadOnlyList<LobbyRow>? _patchRows;
    private bool _gameplayPatches, _gameplayMods;
    private string _rowsMode = "";
    private TextBlock? _lobbyHostLine;

    /// <summary>The lobby's status line and count: loading or unreachable, and what the filters hide. An empty list says
    /// nothing here: the one "No parties right now." line under the search covers both lists (RefreshParties).</summary>
    private void ShowLobbyLines()
    {
        var online = LobbyService.Transport != null;
        SetHint(_lobbyHint, _netRows.Shown == 0 && online && !_publicBrowser.Answered
            ? (_publicBrowser.Failed ? L.T("The lobby could not be reached. It is tried again in a moment.") : L.T("Loading the lobby…"))
            : null);
        SetHint(_lobbyCount, _netRows.Total > 0 ? string.Format(L.T("{0} parties, {1} hidden"), _netRows.Total, _netRows.Hidden) : null);
    }

    /// <summary>The Host tab's line about the lobby (beside Player limit): listed or not, and how many asked to join. Only
    /// while online features are on, for an Online party (Local parties are never in the Internet lobby).</summary>
    private void BuildLobbyHostLine(Panel showRows)
    {
        _lobbyHostLine = Text("", "Faint");
        _lobbyHostLine.Margin = new Thickness(14, 0, 14, 4);
        _lobbyHostLine.Visibility = Visibility.Collapsed;
        showRows.Children.Add(_lobbyHostLine);
    }

    private void UpdateLobbyHostLine()
    {
        if (_lobbyHostLine == null) return;
        var host = LobbyHostFeed.Host;
        if (host == null || LobbyService.Transport == null || S.Str("party_mode") != "host" || IsLan)
        {
            SetHint(_lobbyHostLine, null);
            return;
        }
        var running = Ws.Game.Running;
        var status = running ? SeamlessSession.Read(S) : null;
        var role = running ? LobbyHostRules.GameRole(Core.Online.OnlineService.StartMode, status?.role) : "";
        SetHint(_lobbyHostLine, LobbyHostRules.HostLine(running, role, role == "guest" ? WorldRejoin.HostName(status) : "", CoopHostMode.AppearOffline(S),
            host.Listed, host.RowError, host.Asks, host.Released, host.GateClosed));
    }

    /// <summary>Is the Join list on screen? (the page shown in Join mode, the window not minimised)</summary>
    private bool PublicListVisible() =>
        IsLoaded && IsVisible && S.Str("party_mode") == "join" && Window.GetWindow(this) is not { WindowState: WindowState.Minimized };

    /// <summary>The timer's step: fetch when due (only while visible), then redraw when anything changed.</summary>
    private void RefreshPublicLobby()
    {
        UpdateLobbyHostLine();
        var on = LobbyService.Transport != null && S.Str("party_mode") == "join";
        if (!on)
        {
            if (_publicBrowser.Answered) _publicBrowser.Forget();
            if (_publicList.Children.Count > 0) { _publicList.Children.Clear(); _publicSignature = "\0"; }
            _netRows = default;
            ShowLobbyLines();
            return;
        }
        _publicBrowser.Tick(PublicListVisible());
        RedrawPublicLobby();
    }

    /// <summary>Draws the public rows (only when they or their states changed): name, the details line (players,
    /// version, Randomizer / mods, NG, time of day, area), a lock for a password, and Join.</summary>
    internal void RedrawPublicLobby(bool force = false)
    {
        var prefix = PartyDiscovery.BuildPrefix(Updater.ReleaseVersion());
        var result = LobbyList.Apply(_publicBrowser.Rows, prefix, S.Bool("lobby_hide_full"), S.Bool("lobby_hide_wrong_build"), S.Bool("lobby_no_password"),
            _searchBox.Text, LobbyService.Identity?.KeyId);
        var manifest = _rowManifest;
        var offered = manifest?.Versions.Select(v => v.Version).ToList();
        LocalMods? local = null;
        if (result.Rows.Any(r => !r.Randomized && !r.StandardGame && r.Mods.Length > 0))
        {
            RefreshRowManifest();
            local = CuratedMods.Local(S, GameEnvironment.ModsDir(S), manifest);
        }
        var cleanJoin = default(JoinOverrides);
        if (result.Rows.Any(r => r.StandardGame && !r.Full && LobbyList.SameVersion(r.Build, prefix)))
        {
            // Patches and mods are read once per lobby fetch, not on every timer tick and search keystroke.
            var mode = CuratedMods.Mode(S);
            if (force || mode != _rowsMode || !ReferenceEquals(_patchRows, _publicBrowser.Rows))
            {
                var profile = Patches.LoadProfile();
                _gameplayPatches = Patches.Discover(GameEnvironment.PatchesDir(S)).Any(p => !p.Cosmetic && Patches.IsOn(p, profile));
                _gameplayMods = mode == "my" && CuratedMods.MyGameplayMods(S, GameEnvironment.ModsDir(S), PartyHashes.ModsOfLastStart());
                _rowsMode = mode;
                _patchRows = _publicBrowser.Rows;
            }
            cleanJoin = new(mode is "nocturne" or "world" || _gameplayMods, _gameplayPatches);
        }
        var signature = cleanJoin + "|" + result.Total + "|" + result.Hidden + "|" + _publicBrowser.Answered + "|" + _publicBrowser.Failed + "|" + _searchBox.Text + "|" +
                        _publicJoining + "|" + local + "|" + (offered == null ? "-" : string.Join(",", offered)) + "|" +
                        string.Join(";", result.Rows.Select(r => $"{r.Key}/{r.Players}/{r.Max}/{r.Build}/{r.Mods}/{r.Ng}/{r.Phase}/{r.Area}")) + "|" +
                        string.Join(";", _publicStates.Select(p => p.Key + "=" + p.Value.Text));
        _netRows = _publicBrowser.Answered ? (result.Total, result.Hidden, result.Rows.Count) : default;
        ShowLobbyLines();
        if (!force && signature == _publicSignature) return;
        _publicSignature = signature;
        var offset = _lobbyScroll.VerticalOffset;
        _publicList.Children.Clear();
        foreach (var row in result.Rows)
        {
            var sameVersion = LobbyList.SameVersion(row.Build, prefix);
            var open = sameVersion && !row.Full;
            // A randomized party's world comes with the code (checked then); other mods are known from the row.
            var off = open && row.StandardGame ? cleanJoin : default;
            var advice = !row.StandardGame && local != null && !row.Randomized && row.Mods.Length > 0 ? CuratedMods.JoinAdvice(row.Mods, local, offered) : (JoinChoice?)null;
            var useNocturne = open && advice is { Kind: JoinKind.GetNocturne, Version: not null };
            _publicStates.TryGetValue(row.Key, out var state);
            var picked = row;
            TextBlock? rowHint = null;
            var join = SmallButton(!sameVersion ? L.T("Different version") : row.Full ? L.T("Full") :
                                   useNocturne ? string.Format(L.T("Use Nocturne {0} and join"), advice!.Value.Version) : LobbyText.JoinLabel(off),
                SymbolRegular.Link24, (_, _) =>
                {
                    if (useNocturne) UseNocturneAndJoin(picked.Title, advice!.Value.Version!, rowHint, () => JoinPublic(picked, rowHint));
                    else JoinPublic(picked, rowHint, off: off);
                });
            join.IsEnabled = open && !_publicJoining;
            UIElement buttons = join;
            if (sameVersion && LobbyRows.Invadable(row))
            {
                // the host allows invasions (row rule 8): Invade asks for the code as Join does (no password), or for the
                // party's address alone (a password: the code stays behind the gate), then starts as an invader
                var invade = SmallButton(L.T("Invade"), SymbolRegular.Shield24, (_, _) => JoinPublic(picked, rowHint, invade: true));
                Tint(invade, true);
                invade.ToolTip = L.T("Join as a hostile phantom. The host allows invasions: no password is needed or sent.");
                invade.IsEnabled = !_publicJoining;
                buttons = Row(invade, join);
            }
            var card = Card(SymbolRegular.People24, row.Title, null, WithAccessMark(!row.Password, LockInfo(row.Password), buttons), out var hint);
            rowHint = hint;
            if (!open) card.Opacity = 0.6;
            SetHint(hint, LobbyText.Details(row) +
                          (sameVersion ? "" : "\n" + L.T("This host runs another version of the co-op: update the launcher or ask the host to.")));
            if (hint.Parent is Panel details)
            {
                var at = details.Children.IndexOf(hint) + 1;
                if (state.Text is { Length: > 0 })
                {
                    var line = state.Bad ? NoteLine(state.Text, hint.FontSize) : Text(state.Text, "Faint");
                    line.Margin = new Thickness(0, 2, 0, 0);
                    details.Children.Insert(at, line);
                }
                if (advice is { } said && sameVersion)
                    foreach (var note in ModsNotes(said, hint.FontSize).Reverse()) details.Children.Insert(at, note);
            }
            _publicList.Children.Add(card);
        }
        _lobbyScroll.UpdateLayout();
        _lobbyScroll.ScrollToVerticalOffset(offset);
    }

    /// <summary>The line under a row (null clears it); redraws.</summary>
    internal void SetPublicState(string rowKey, string? text, bool bad = false)
    {
        if (text == null) _publicStates.Remove(rowKey);
        else _publicStates[rowKey] = (text, bad);
        RedrawPublicLobby();
    }

    /// <summary>The fetches and rows behind the list (the shots fill it without the page's timer).</summary>
    internal LobbyBrowser PublicBrowser => _publicBrowser;

    /// <summary>The password of a passworded public party, with the reason of a refused one above the field; null when
    /// cancelled or left empty.</summary>
    internal static string? AskLobbyPassword(string host, string? reason)
    {
        var message = (reason != null ? reason + "\n" : "") + L.T("Type the host's party password.");
        var password = Prompt.Secret(L.T("Join ") + host, message, new Prompt.Field(L.T("Password"), "", L.T("Party password")), L.T("Join"));
        if (password == null) return null;
        if (password.Trim().Length > 0) return password;
        Prompt.Tell(L.T("No password"), L.T("This party has a password: ask the host for it."));
        return null;
    }

    /// <summary>Join on a public row: the password for a passworded party (asked again
    /// after a wrong one while tries are left), the ask, then the game starts with the released code.</summary>
    private async void JoinPublic(LobbyRow row, TextBlock? hint, bool invade = false, JoinOverrides off = default)
    {
        if (Ws.Game.Running)
        {
            Prompt.Tell(L.T("Join ") + row.Title, L.T("Restart the game to join ") + row.Title + ".");
            return;
        }
        if (invade && !Prompt.Confirm(L.T("Invade"), string.Format(L.T("Invade {0}'s world? You join as a hostile phantom: the host and their guests can kill you and you can kill them. You go home when you die or when they die."), row.Title), L.T("Invade")))
            return;
        if (_publicJoining || LobbyService.Transport is not { } transport || LobbyService.Identity is not { } identity) return;
        string? reason = null;
        using var guest = new LobbyGuest(transport, identity);
        if (invade && row.Password)
        {
            // A party with a password: its code is released only through the gate, so the host's launcher is asked for
            // what an invader dials (the address; a relay pass when the host has the relay). No password is sent.
            _publicJoining = true;
            SetPublicState(row.Key, L.T("Asking the host…"));
            LobbyJoinResult asked;
            try { asked = await guest.InvadeAsync(row); }
            finally { _publicJoining = false; }
            if (asked.Invade is not { } grant)
            {
                SetPublicState(row.Key, LobbyText.Refusal(asked), bad: true);
                return;
            }
            // the relay pass counts only for a relay the Worker names: a host cannot point this game anywhere else
            var pass = grant.Relay;
            if (pass != null)
            {
                var known = false;
                try
                {
                    using var timeout = new CancellationTokenSource(8000);
                    known = Core.Online.OnlineService.Current?.Client is { } client && Core.Online.RelayOption.On(S) &&
                            await Core.Online.RelayTokens.KnownRelayAsync(client, pass.Addr, timeout.Token);
                }
                catch (Exception e) when (e is OperationCanceledException or System.Net.Http.HttpRequestException or IOException) { }
                if (!known) pass = null;
            }
            SetPublicState(row.Key, L.T("Joining…"));
            InvadeAddress(row, grant.Address, pass);
            return;
        }
        while (true)
        {
            var password = "";
            if (row.Password && !invade)
            {
                if (AskLobbyPassword(row.Title, reason) is not { } typed)
                {
                    SetPublicState(row.Key, null);
                    return;
                }
                password = typed;
            }
            _publicJoining = true;
            SetPublicState(row.Key, row.Password ? L.T("Checking the password…") : L.T("Asking the host for the party code…"));
            LobbyJoinResult result;
            try { result = await guest.RequestAsync(row, password); }
            finally { _publicJoining = false; }
            if (result.Release is { } release)
            {
                SetPublicState(row.Key, L.T("Joining…"));
                if (invade) JoinWithCode(row, release with { Password = "" }, JoinOptions.OfRow(row), invade: true);
                else StartPublicJoin(row, release, hint, off);
                return;
            }
            reason = LobbyText.Refusal(result);
            SetPublicState(row.Key, reason, bad: true);
            if (result.Refusal != LobbyRefusal.WrongPassword || result.TriesLeft is not > 0) return;
        }
    }

    /// <summary>A friend's passworded party (friends column Join, user 10 Dec: friends type the password too; only an invite
    /// skips it): the friend's own lobby row is fetched, the password asked (again after a wrong one while tries are left)
    /// and the code released through the host's gate, as for any guest. Null when there is no row, or it was cancelled or
    /// refused (the player is told).</summary>
    internal async Task<(string Code, string Password, byte[] Host)?> FriendLobbyCodeAsync(string name, string? hostKeyId)
    {
        if (LobbyService.Transport is not { } transport || LobbyService.Identity is not { } identity)
        {
            Prompt.Tell(L.T("Join ") + name, L.T("Turn on Online features under Advanced networking and troubleshooting to join a party with a password."));
            return null;
        }
        LobbyRow? row = null;
        try { row = LobbyList.OfHost(LobbyRows.ParseList(await transport.FetchListAsync(CancellationToken.None))?.Rows ?? new List<LobbyRow>(), FriendCrypto.KeyIdOf(hostKeyId)); }
        catch (Exception e) when (e is System.Net.Http.HttpRequestException or TaskCanceledException or InvalidOperationException or IOException) { }
        if (row == null)
        {
            Prompt.Tell(L.T("Join ") + name, string.Format(L.T("{0}'s party has a password and is not in the lobby right now. Ask {0} for an invite: invited players join without the password."), name));
            return null;
        }
        string? reason = null;
        using var guest = new LobbyGuest(transport, identity);
        while (true)
        {
            if (AskLobbyPassword(name, reason) is not { } password) return null;
            var result = await guest.RequestAsync(row, password);
            if (result.Release is { } release) return (release.Code, release.Password, row.Host);
            reason = LobbyText.Refusal(result);
            if (result.Refusal != LobbyRefusal.WrongPassword || result.TriesLeft is not > 0)
            {
                Prompt.Tell(L.T("Join ") + name, reason);
                return null;
            }
        }
    }

    /// <summary>A released code goes the way of a pasted one (SeamlessSettings.PendingJoin) with the host's rules and size; a
    /// randomized party's world label is checked by the randomizer's own parser first (CuratedMods.JoinAdvice) and the world
    /// built or switched to as for the other lists.</summary>
    private void StartPublicJoin(LobbyRow row, LobbyRelease release, TextBlock? hint, JoinOverrides off)
    {
        var hostOptions = JoinOptions.OfRow(row);
        if (release.World is { } world)
        {
            var advice = CuratedMods.JoinAdvice(world, CuratedMods.Local(S, GameEnvironment.ModsDir(S), _rowManifest),
                _rowManifest?.Versions.Select(v => v.Version).ToList());
            if (advice.Kind == JoinKind.BuildWorld && !LobbyService.Demo)
            {
                UseWorldAndJoin(row.Title, world, advice, hint, () => JoinWithCode(row, release, hostOptions), () => _publicSignature = "\0");
                return;
            }
            if (advice.Kind != JoinKind.Join && !LobbyService.Demo && CuratedMods.WorldProblemText(advice) is { } problem)
            {
                SetPublicState(row.Key, problem, bad: true);
                return;
            }
        }
        JoinWithCode(row, release, hostOptions, off: release.World == null ? off : default);
    }

    /// <summary>An invasion of a party with a password: the game dials the host's address as an invader (BB_PARTY_INVADE=1, no
    /// password, no party code), with the relay pass of the host's answer when there is one.</summary>
    private async void InvadeAddress(LobbyRow row, string address, LobbyRelayPass? relay)
    {
        if (LobbyService.Demo)
        {
            Prompt.Tell(L.T("Public lobby (demo)"), L.F($"{row.Title} answered the invade request. A real invasion would start the game now."));
            SetPublicState(row.Key, null);
            return;
        }
        SeamlessSettings.PendingJoin = (address, "");
        SeamlessSettings.PendingHostOptions = JoinOptions.OfRow(row);
        SeamlessSettings.PendingInvade = true;
        SeamlessSettings.PendingInvadeRelay = relay;
        try { await MainWindow.Instance!.PlayOrStopAsync(); }
        finally
        {
            SeamlessSettings.PendingJoin = null;
            SeamlessSettings.PendingHostOptions = null;
            SeamlessSettings.PendingInvade = false;
            SeamlessSettings.PendingInvadeRelay = null;
            SetPublicState(row.Key, null);
        }
    }

    private async void JoinWithCode(LobbyRow row, LobbyRelease release, Dictionary<string, string> hostOptions, bool invade = false, JoinOverrides off = default)
    {
        if (LobbyService.Demo)
        {
            Prompt.Tell(L.T("Public lobby (demo)"), L.F($"{row.Title} released its party code. A real join would start the game with it now.") +
                (release.World != null ? " " + L.T("The code came with the host's randomized world.") : ""));
            SetPublicState(row.Key, null);
            return;
        }
        // the launcher answering this code's mailbox must be the row's host (review S4): a squatter on the mailbox gets nothing
        Core.Online.OnlineService.ExpectHost(release.Code, row.Host);
        SeamlessSettings.PendingJoin = (release.Code, release.Password);
        SeamlessSettings.PendingHostOptions = hostOptions;
        SeamlessSettings.PendingOff = off;
        SeamlessSettings.PendingInvade = invade;  // BB_PARTY_INVADE=1, no password (SeamlessSettings.Apply)
        try { await MainWindow.Instance!.PlayOrStopAsync(); }
        finally
        {
            SeamlessSettings.PendingJoin = null;
            SeamlessSettings.PendingHostOptions = null;
            SeamlessSettings.PendingOff = default;
            SeamlessSettings.PendingInvade = false;
            SetPublicState(row.Key, null);
        }
    }
}
