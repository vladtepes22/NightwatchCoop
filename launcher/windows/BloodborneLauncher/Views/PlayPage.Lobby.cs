using System.Windows;
using System.Windows.Controls;
using BloodborneLauncher.Core;
using System.IO;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Core.Online.Lobby;
using Wpf.Ui.Controls;
using TextBlock = System.Windows.Controls.TextBlock;

namespace BloodborneLauncher.Views;

/// <summary>Join: the public lobby (friends.md G). Its rows (Internet and VPN) and the Nightwatch VPN lobby's games are one
/// list (review 10 Dec), above the parties heard on the local network; the public rows only while online features are on
/// (<see cref="LobbyService.Transport"/>). The list is fetched only while this page shows Join (about every 15 s); a party
/// the VPN lobby lists too shows once (there). Join asks the host for its code (the password first for a passworded party),
/// then starts the game as a pasted code would; a VPN row connects the Nightwatch VPN first, after asking. A friend's
/// passworded party is joined the same way from the friends column (<see cref="FriendLobbyCodeAsync"/>).</summary>
public sealed partial class PlayPage
{
    private readonly LobbyBrowser _publicBrowser = new(() => LobbyService.Transport);
    private readonly StackPanel _publicList = new();
    private string _publicSignature = "\0";
    /// <summary>The two halves of the one lobby list, for its status and count lines (<see cref="ShowLobbyLines"/>): every
    /// row (the own one aside), the rows the filters hide, and the rows drawn.</summary>
    private (int Total, int Hidden, int Shown) _netRows, _vpnRows;
    /// <summary>A row's join state (by row key): the line under it, and whether it is a refusal (red).</summary>
    private readonly Dictionary<string, (string Text, bool Bad)> _publicStates = new(StringComparer.Ordinal);
    private bool _publicJoining;
    private TextBlock? _lobbyHostLine;

    /// <summary>The one list's status line and count (both halves): loading, unreachable, nothing, or what the filters hide.</summary>
    private void ShowLobbyLines()
    {
        var online = LobbyService.Transport != null;
        var up = VpnLobby.TestTarget() != null || VpnLobby.TunnelIp(_adapters) != null;
        var total = _netRows.Total + _vpnRows.Total;
        var searching = _searchBox.Text.Trim().Length > 0;
        SetHint(_lobbyHint, _netRows.Shown + _vpnRows.Shown > 0 ? null
            : online && !_publicBrowser.Answered ? (_publicBrowser.Failed ? L.T("The lobby could not be reached. It is tried again in a moment.") : L.T("Loading the lobby…"))
            : searching ? L.T("No matching parties.")
            : total > 0 ? null
            : !online && !up ? L.T("Connect to the Nightwatch VPN to see its games.")
            : !online && _lobby?.Answered != true ? L.T("Waiting for the lobby…")
            : L.T("No parties in the lobby right now."));
        SetHint(_lobbyCount, total > 0 ? string.Format(L.T("{0} parties, {1} hidden"), total, _netRows.Hidden + _vpnRows.Hidden) : null);
    }

    /// <summary>The Host tab's line about the lobby (beside Player limit): listed or not, and how many asked to join. Only
    /// while online features are on, for an Online party (VPN / LAN parties are never in the Internet lobby).</summary>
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
        string text;
        if (!host.Listed) text = host.RowError != null ? L.F($"Not in the lobby: the lobby server refused the row ({host.RowError}).")
            : Ws.Game.Running ? L.T("Not in the lobby right now (your connection does not list it).") : L.T("Listed in the lobby while your game hosts.");
        else
        {
            text = (host.Route == LobbyRoute.Vpn ? L.T("Listed in the lobby (VPN).") : L.T("Listed in the lobby.")) + " " +
                   string.Format(L.T("{0} asked to join, {1} were let in."), host.Asks, host.Released);
            if (host.GateClosed) text += "\n" + L.T("Too many wrong passwords: your party takes none for 15 minutes.");
        }
        SetHint(_lobbyHostLine, text);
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

    /// <summary>Draws the public rows (only when they or their states changed): name, the details line (VPN mark, players,
    /// version, Randomizer / mods, NG, time of day, area, the host's friend-code tail), a lock for a password, and Join.</summary>
    internal void RedrawPublicLobby(bool force = false)
    {
        var prefix = PartyDiscovery.BuildPrefix(Updater.ReleaseVersion());
        var vpnShown = VpnLobby.Rows(_lobby?.Games ?? new List<LobbyGame>(), VpnLobby.TestTarget() != null);
        var rows = LobbyList.WithoutVpnLobby(_publicBrowser.Rows, vpnShown);
        var result = LobbyList.Apply(rows, prefix, S.Bool("lobby_hide_full"), S.Bool("lobby_hide_wrong_build"), S.Bool("lobby_no_password"),
            _searchBox.Text, LobbyService.Identity?.KeyId);
        var tunnelUp = VpnLobby.TunnelIp(_adapters) != null;
        var manifest = _rowManifest;
        var offered = manifest?.Versions.Select(v => v.Version).ToList();
        LocalMods? local = null;
        if (result.Rows.Any(r => !r.Randomized && r.Mods.Length > 0))
        {
            RefreshRowManifest();
            local = CuratedMods.Local(S, GameEnvironment.ModsDir(S), manifest);
        }
        var signature = result.Total + "|" + result.Hidden + "|" + _publicBrowser.Answered + "|" + _publicBrowser.Failed + "|" + _searchBox.Text + "|" +
                        tunnelUp + "|" + _publicJoining + "|" + local + "|" + (offered == null ? "-" : string.Join(",", offered)) + "|" +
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
            var vpnDown = row.Route == LobbyRoute.Vpn && !tunnelUp;
            // A randomized party's world comes with the code (checked then); other mods are known from the row.
            var advice = local != null && !row.Randomized && row.Mods.Length > 0 ? CuratedMods.JoinAdvice(row.Mods, local, offered) : (JoinChoice?)null;
            var useNocturne = open && advice is { Kind: JoinKind.GetNocturne, Version: not null };
            _publicStates.TryGetValue(row.Key, out var state);
            var picked = row;
            TextBlock? rowHint = null;
            var join = SmallButton(!sameVersion ? L.T("Different version") : row.Full ? L.T("Full") :
                                   vpnDown ? L.T("Connect and play") :
                                   useNocturne ? string.Format(L.T("Use Nocturne {0} and join"), advice!.Value.Version) : L.T("Join"),
                SymbolRegular.Link24, (_, _) =>
                {
                    if (useNocturne) UseNocturneAndJoin(picked.Title, advice!.Value.Version!, rowHint, () => JoinPublic(picked, rowHint));
                    else JoinPublic(picked, rowHint);
                });
            join.IsEnabled = open && !_publicJoining;
            var card = Card(SymbolRegular.People24, row.Title, null, WithAccessMark(!row.Password, LockInfo(row.Password), join), out var hint);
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

    /// <summary>Join on a public row: the VPN first for a VPN row (asked), the password for a passworded party (asked again
    /// after a wrong one while tries are left), the ask, then the game starts with the released code.</summary>
    private async void JoinPublic(LobbyRow row, TextBlock? hint)
    {
        if (Ws.Game.Running)
        {
            Prompt.Tell(L.T("Join ") + row.Title, L.T("Restart the game to join ") + row.Title + ".");
            return;
        }
        if (_publicJoining || LobbyService.Transport is not { } transport || LobbyService.Identity is not { } identity) return;
        if (row.Route == LobbyRoute.Vpn && VpnLobby.TunnelIp(_adapters) == null)
        {
            if (NightwatchVpn.Shipped == null)
            {
                Prompt.Tell(L.T("Join ") + row.Title, L.F($"{row.Title} plays over {HostCheck.VpnName}, which this launcher does not include."));
                return;
            }
            if (!Prompt.Confirm(L.T("Join ") + row.Title, L.F($"{row.Title} plays over {HostCheck.VpnName}. Connect to it and join?"), L.T("Connect and play")))
                return;
            SetPublicState(row.Key, L.T("Connecting…"));
            if (!await ConnectVpnForJoin())
            {
                SetPublicState(row.Key, _vpnNote.Length > 0 ? _vpnNote : L.T("Couldn't connect to the Nightwatch VPN."), bad: true);
                return;
            }
        }
        string? reason = null;
        using var guest = new LobbyGuest(transport, identity);
        while (true)
        {
            var password = "";
            if (row.Password)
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
                StartPublicJoin(row, release, hint);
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
    private void StartPublicJoin(LobbyRow row, LobbyRelease release, TextBlock? hint)
    {
        var hostOptions = LobbyRows.RulesEnv(row.Rules);
        if (PartyDiscovery.PartySize(row.Max) is { } size) hostOptions["BB_PARTY_MAX"] = size;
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
        JoinWithCode(row, release, hostOptions);
    }

    private async void JoinWithCode(LobbyRow row, LobbyRelease release, Dictionary<string, string> hostOptions)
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
        try { await MainWindow.Instance!.PlayOrStopAsync(); }
        finally
        {
            SeamlessSettings.PendingJoin = null;
            SeamlessSettings.PendingHostOptions = null;
            SetPublicState(row.Key, null);
        }
    }
}
