using System.Windows;
using System.Windows.Controls;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online.Lobby;
using Wpf.Ui.Controls;
using TextBlock = System.Windows.Controls.TextBlock;

namespace BloodborneLauncher.Views;

/// <summary>Join: the public lobby (friends.md G), under the Nightwatch VPN lobby's rows and above the parties heard on the
/// local network. Shown only while online features are on (<see cref="LobbyService.Transport"/>); without them the Join page
/// is as before. The list is fetched only while this page shows Join (about every 15 s); a party the VPN lobby lists too
/// shows once (there). Join asks the host for its code (the password first for a passworded party), then starts the game as
/// a pasted code would; a VPN row connects the Nightwatch VPN first, after asking.</summary>
public sealed partial class PlayPage
{
    private readonly LobbyBrowser _publicBrowser = new(() => LobbyService.Transport);
    private readonly StackPanel _publicBox = new() { Visibility = Visibility.Collapsed };
    private readonly TextBlock _publicTitle = Text("", "StatLabel");
    private readonly TextBlock _publicHint = Text("", "Faint");
    private readonly TextBlock _publicCount = Text("", "Faint");
    private readonly StackPanel _publicList = new() { Margin = new Thickness(0, 0, 14, 0) };
    private readonly ScrollViewer _publicScroll;
    private string _publicSignature = "\0";
    /// <summary>A row's join state (by row key): the line under it, and whether it is a refusal (red).</summary>
    private readonly Dictionary<string, (string Text, bool Bad)> _publicStates = new(StringComparer.Ordinal);
    private bool _publicJoining;
    private TextBlock? _lobbyHostLine;

    /// <summary>Adds the public list to the Join rows (called once, right after the VPN lobby's list).</summary>
    private ScrollViewer BuildPublicLobby(Panel found)
    {
        var scroll = new ScrollViewer { Content = _publicList, MaxHeight = 324,
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto, HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled };
        // The pane captions' inset on the left, as the lobby's own lines.
        _publicTitle.Text = L.T("Public lobby");
        _publicTitle.Margin = new Thickness(14, 10, 0, 2);
        _publicHint.Margin = new Thickness(14, 0, 28, 2);
        _publicCount.Margin = new Thickness(14, 0, 28, 4);
        _publicBox.Children.Add(_publicTitle);
        _publicBox.Children.Add(_publicHint);
        _publicBox.Children.Add(_publicCount);
        _publicBox.Children.Add(scroll);
        found.Children.Add(_publicBox);
        return scroll;
    }

    /// <summary>The Host tab's line about the public lobby (under "Show my party in the lobby browser"): listed or not, and how
    /// many asked for the code. Only while online features are on.</summary>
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
        if (host == null || LobbyService.Transport == null || S.Str("party_mode") != "host")
        {
            SetHint(_lobbyHostLine, null);
            return;
        }
        string text;
        if (!host.Listed) text = host.RowError != null ? L.F($"Not in the public lobby: the lobby server refused the row ({host.RowError}).")
            : Ws.Game.Running ? L.T("Not in the public lobby (the party type or your connection does not list it).") : L.T("Listed in the public lobby while your game hosts.");
        else
        {
            text = (host.Route == LobbyRoute.Vpn ? L.T("Listed in the public lobby (VPN).") : L.T("Listed in the public lobby.")) + " " +
                   string.Format(L.T("{0} asked for your code, {1} got it."), host.Asks, host.Released);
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
        _publicBox.Visibility = on ? Visibility.Visible : Visibility.Collapsed;
        if (!on)
        {
            if (_publicBrowser.Answered) _publicBrowser.Forget();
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
        if (!force && signature == _publicSignature) return;
        _publicSignature = signature;
        SetHint(_publicHint, !_publicBrowser.Answered ? (_publicBrowser.Failed ? L.T("The public lobby could not be reached. It is tried again in a moment.") : L.T("Loading the public lobby…"))
            : result.Total == 0 ? L.T("No public parties right now.")
            : result.Rows.Count == 0 ? (_searchBox.Text.Trim().Length > 0 ? L.T("No matching parties.") : "") : "");
        SetHint(_publicCount, _publicBrowser.Answered && result.Total > 0 ? string.Format(L.T("{0} parties, {1} hidden"), result.Total, result.Hidden) : null);
        var offset = _publicScroll.VerticalOffset;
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
        _publicScroll.UpdateLayout();
        _publicScroll.ScrollToVerticalOffset(offset);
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

    /// <summary>"Connect and play": the Nightwatch VPN bar's own action (install after asking, or connect), then wait for the
    /// tunnel. True when it is up.</summary>
    private async Task<bool> ConnectVpnForJoin()
    {
        while (_vpn.Busy || _vpnSetup) await Task.Delay(500);
        _adapters = await Task.Run(NetworkRoute.Enumerate);
        if (VpnLobby.TunnelIp(_adapters) != null) return true;
        await VpnBarClick();
        _adapters = await Task.Run(NetworkRoute.Enumerate);
        return VpnLobby.TunnelIp(_adapters) != null;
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
