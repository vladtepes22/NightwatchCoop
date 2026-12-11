using System.IO;
using System.Windows;
using System.Windows.Controls;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online.Friends;
using Wpf.Ui.Controls;

namespace BloodborneLauncher.Views;

/// <summary>Play page, friends (friends.md D): Join from the friends column or an invite, which goes the same way as a pasted
/// code (PendingJoin), with the host's Nocturne or randomized world set up first as the Join lists do it. A friend's
/// passworded party asks the password through the lobby gate first; an invite skips it. A hosting friend's party is always
/// open to friends, Online and Local (user, 12 Dec 2026).</summary>
public sealed partial class PlayPage
{
    /// <summary>The party codes again (after the secret was renewed: a remove or block, or a code someone else used).</summary>
    public void RefreshPartyCode() => UpdateInvite();

    /// <summary>Join a friend's party (the column's Join, an invite's Join or YES in game): the same start as a pasted code,
    /// with the decrypted code and password for this start only. A running game closes first (asked, unless the player said
    /// yes in game already); the host's Nocturne or world is set up as the Join lists do. <paramref name="confirmed"/>: the player already agreed (YES in game). <paramref name="hostKeyId"/>: the
    /// friend's key id (32 hex): the launcher answering for this party code must be that friend's, or no connection code is
    /// sent to it (OnlineService.ExpectHost; friends-security.md 4 D).</summary>
    public async Task JoinFriendAsync(string name, FriendStatus party, JoinVerdict verdict, bool confirmed = false, string? hostKeyId = null)
    {
        if (!verdict.CanJoin) return;
        if (verdict.Kind == FriendJoin.JoinAnyway && !confirmed &&
            !Prompt.Confirm(L.T("Join anyway"), (verdict.Why ?? "") + "\n" + L.T("The game checks again when you join and may refuse it."), L.T("Join anyway")))
            return;
        string code, password;
        var expect = FriendCrypto.KeyIdOf(hostKeyId);
        if (verdict.Code is { } given) (code, password) = (given, party.Password);
        // the password through the friend's lobby row: the launcher answering the released code must be that row's host
        // (review S4), which OfHost matched to the friend's key
        else if (verdict.Password && await FriendLobbyCodeAsync(name, hostKeyId) is { } released) (code, password, expect) = released;
        else return;
        // Guests who come along (below) get the party as this join has it: with the released code and password.
        party = party with { Code = code, Password = password, Locked = false };
        Dictionary<string, string>? keepPlaying = null;  // the character in the world goes on in the new party by itself
        if (Ws.Game.Running)
        {
            var status = SeamlessSession.Read(S);
            keepPlaying = Core.Online.Move.ComeAlongPlan.ContinueAfterJoin(status);
            Ws.Log(keepPlaying != null ? "Join: the character in the world continues in the new party"
                : $"Join: the game restarts to its title (role {status?.role ?? "none"}, state {status?.state ?? "none"})", LogLevel.Step);
            // Hosting with guests: they are asked to come along (friends.md D), as for an invite taken in game.
            var moves = Core.Online.OnlineService.Current?.Moves;
            var guests = moves?.ReachableGuests ?? 0;
            var bring = Core.Online.Move.ComeAlongPlan.BringOnJoin(status?.role, guests, confirmed, moves != null);
            var text = status?.role == "guest" && WorldRejoin.HostName(status) is { Length: > 0 } current
                ? string.Format(L.T("Leave {0}'s party and join {1}? Your game closes first."), current, name)
                : bring
                    ? string.Format(L.T("Join {0} and bring your guests ({1})? Each guest is asked in game; your game closes first."), name, guests)
                    : status?.role == "host"
                        ? string.Format(L.T("Close your party and join {0}? Your guests leave your world."), name)
                        : string.Format(L.T("Close your game and join {0}?"), name);
            if (!confirmed && !Prompt.Confirm(L.T("Join ") + name, text, bring ? L.T("Join with guests") : L.T("Join"))) return;
            if (bring && moves != null)
            {
                try { await moves.BringGuestsAsync(name, party, FriendCrypto.KeyIdOf(hostKeyId ?? "")); }
                catch (Exception e) when (e is System.IO.IOException or InvalidOperationException or ArgumentException or OperationCanceledException) { }
            }
            // The character goes on in the new party: its window's place stays covered over the restart (RestartCoverRule).
            var cover = RestartCover.Over(Paths.PortDir, string.Format(L.T("Joining {0}'s party…"), name), () => Ws.Game.Running,
                () => SeamlessSession.Read(S), untilWorld: keepPlaying != null);
            await Ws.StopGameAsync();
            cover?.OldGameGone();
        }
        StartJoining();
        async void Start()
        {
            Core.Online.OnlineService.ExpectHost(code, expect);
            SeamlessSettings.PendingJoin = (code, password);
            Core.Online.Move.MoveEnv.PendingHostName = name;  // the title's messages name the host (friends.md F)
            SeamlessSettings.PendingHostOptions = JoinOptions.OfParty(party);
            SeamlessSettings.PendingEnv = keepPlaying;
            try { await MainWindow.Instance!.PlayOrStopAsync(); }
            finally { SeamlessSettings.PendingJoin = null; SeamlessSettings.PendingHostOptions = null; SeamlessSettings.PendingEnv = null; }
        }
        // The host's mods: its Nocturne fetched / switched, or its randomized world built, before the join (the label
        // carries the world code; JoinAdvice reads it as the lobby rows do).
        if (party.Mods.Length > 0)
        {
            var dir = GameEnvironment.ModsDir(S);
            var manifest = _rowManifest;
            var local = await Task.Run(() => CuratedMods.Local(S, dir, manifest, baseTokens: true));
            var advice = CuratedMods.JoinAdvice(party.Mods, local, manifest?.Versions.Select(v => v.Version).ToList());
            if (advice.Kind == JoinKind.BuildWorld)
            {
                UseWorldAndJoin(name, party.Mods, advice, null, Start, () => { });
                return;
            }
            if (advice.Kind == JoinKind.GetNocturne && advice.Version is { } version)
            {
                if (!await UseNocturne(name, version)) return;
            }
        }
        Start();
    }

    /// <summary>Invite from nobody's party (Friends.GuestInvites, user 11 Dec 2026): the game hosts an Online party so the
    /// invite has a party to carry. <paramref name="restart"/>: a running (unlinked Join) game closes under the black cover
    /// (RestartCoverRule) and starts again as a host whose character continues (MoveEnv.HostRestart); otherwise a closed
    /// game starts as a host (the title: the player picks the character). The Host tab's type becomes Online (Local has
    /// no party code to invite with). True when the game runs as a host.</summary>
    public async Task<bool> HostForInviteAsync(bool restart, string friendName)
    {
        if (Ws.Game.Running)
        {
            if (!restart) return true;
            Ws.Log("Invite: the game restarts as a host, the character continues", LogLevel.Step);
            var cover = RestartCover.Over(Paths.PortDir, string.Format(L.T("Hosting a party for {0}…"), friendName), () => Ws.Game.Running,
                () => SeamlessSession.Read(S));
            await Ws.StopGameAsync();
            if (Ws.Game.Running)
            {
                cover?.Close();  // the stop was refused: the game stays as it was
                return false;
            }
            cover?.OldGameGone();
        }
        StartHosting();
        if (IsLan)
        {
            S.Set(HostTypes.TypeKey, HostTypes.Online);
            ApplyHostMode();
            _hostMode.Select(0, notify: false);
            ShowHostTypeNote();
        }
        Ws.SaveSoon();
        ShowMode();
        UpdateInvite();
        SeamlessSettings.PendingEnv = restart ? Core.Online.Move.MoveEnv.HostRestart() : null;
        try { await MainWindow.Instance!.PlayOrStopAsync(); }
        finally { SeamlessSettings.PendingEnv = null; }
        return Ws.Game.Running;
    }

    /// <summary>"Use Nocturne X" for a friend's party: fetched or switched as the lobby's row does it. False when declined or failed.</summary>
    private async Task<bool> UseNocturne(string hostName, string version)
    {
        var dir = GameEnvironment.ModsDir(S);
        var manifest = _rowManifest;
        var installed = await Task.Run(() => CuratedMods.Installed(dir, manifest));
        var download = !(installed.Kind == InstalledKind.Known && string.Equals(installed.Version, version, StringComparison.OrdinalIgnoreCase));
        var mb = manifest?.Find(version) is { } entry ? (int)Math.Ceiling(entry.Size / 1e6) : 0;
        var text = download
            ? string.Format(L.T("{0} plays with Nocturne {1}. It is downloaded now ({2} MB) and your game switches to Nocturne mode (your other mods are paused; My mods brings them back). Continue?"), hostName, version, mb)
            : string.Format(L.T("{0} plays with Nocturne {1}. Your game switches to Nocturne mode (your other mods are paused; My mods brings them back). Continue?"), hostName, version);
        if (!Prompt.Confirm(L.T("Nocturne"), text, download ? L.T("Download and join") : L.T("Switch and join"))) return false;
        try
        {
            await CuratedMods.UseNocturneAsync(S, dir, version, manifest, null);
            Ws.SaveSoon();
            return true;
        }
        catch (Exception e) when (e is IOException or InvalidDataException or System.Net.Http.HttpRequestException or TaskCanceledException or UnauthorizedAccessException)
        {
            Prompt.Tell(L.T("Nocturne"), L.F($"Nocturne could not be set up: {e.Message}"));
            return false;
        }
    }
}
