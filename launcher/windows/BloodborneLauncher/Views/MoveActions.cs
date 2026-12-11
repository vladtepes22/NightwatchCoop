using System.IO;
using System.Windows;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Core.Online.Move;

namespace BloodborneLauncher.Views;

/// <summary>
/// The window's side of a party move (friends.md F, D "come along") for <see cref="PartyMoves"/>: closing the game cleanly,
/// the Nightwatch VPN through the Co-op page's own install / connect path, the restarts through Play, the friends join path,
/// and the messages. Called from the online service's thread; everything that touches the window runs on its dispatcher.
/// </summary>
internal sealed class MoveActions : IMoveActions
{
    private static Workspace Ws => Workspace.Current;
    private static System.Windows.Threading.Dispatcher Dispatcher => Application.Current.Dispatcher;

    private static Task<T> Ui<T>(Func<Task<T>> work) => Dispatcher.InvokeAsync(work).Task.Unwrap();
    private static Task Ui(Func<Task> work) => Dispatcher.InvokeAsync(work).Task.Unwrap();

    public bool VpnInstalled => NightwatchVpn.Shipped != null && NightwatchVpn.Backend() != null;

    public string OwnName
    {
        get
        {
            try { return Dispatcher.CheckAccess() ? SeamlessSettings.Name(Ws.Settings) : Dispatcher.Invoke(() => SeamlessSettings.Name(Ws.Settings)); }
            catch (TaskCanceledException) { return ""; }  // the window is closing
        }
    }

    /// <summary>The game's own clean quit first (the save is written), up to <see cref="PartyMoves.CloseWait"/>; then
    /// GameRunner's stop (which asks once more before it ends what is left).</summary>
    public Task CloseGameAsync(string userDir) => Ui(async () =>
    {
        if (!Ws.Game.Running) return;
        // the move restarts the game: its window's place stays covered (RestartCoverRule)
        var cover = RestartCover.Over(Paths.PortDir, L.T("Restarting the game…"), () => Ws.Game.Running, () => SeamlessSession.Read(Ws.Settings));
        try { PartyCommandWriter.Write(userDir, PartyAction.Quit); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        var until = DateTime.UtcNow + PartyMoves.CloseWait;
        while (Ws.Game.Running && DateTime.UtcNow < until) await Task.Delay(250);
        if (Ws.Game.Running) await Ws.StopGameAsync();
        cover?.OldGameGone();
    });

    public Task<VpnOutcome> ConnectVpnAsync() => Ui(() => MainWindow.Instance!.FriendsPlayPage().ConnectVpnForMoveAsync());

    public Task<bool> StartGuestAsync(string joinCode, string password, IReadOnlyDictionary<string, string> env) => Ui(async () =>
    {
        if (Ws.Game.Running) return true;
        // a guest that waits at its title for the new code (and may be asked to play alone there) is not covered that long
        if (env.ContainsKey("BB_PARTY_CODE_WAIT")) RestartCover.Current?.TitleOnly();
        if (Ws.Settings.Str("party_mode") != "join")
        {
            Ws.Settings.Set("party_mode", "join");
            Ws.SaveSoon();
        }
        SeamlessSettings.PendingJoin = (joinCode, password);
        // the same host on another route: its player limit and rules as the join before the move had them
        SeamlessSettings.PendingHostOptions = SeamlessSettings.HostOptionsOfLastJoin(joinCode);
        SeamlessSettings.PendingEnv = new Dictionary<string, string>(env);
        try { await MainWindow.Instance!.PlayOrStopAsync(); }
        finally
        {
            SeamlessSettings.PendingJoin = null;
            SeamlessSettings.PendingHostOptions = null;
            SeamlessSettings.PendingEnv = null;
        }
        return Ws.Game.Running;
    });

    public Task<bool> StartHostAsync() => Ui(async () =>
    {
        if (Ws.Game.Running) return true;
        MainWindow.Instance!.FriendsPlayPage().UseNightwatchHostType();
        SeamlessSettings.PendingEnv = MoveEnv.HostRestart();
        try { await MainWindow.Instance.PlayOrStopAsync(); }
        finally { SeamlessSettings.PendingEnv = null; }
        return Ws.Game.Running;
    });

    public Task JoinPartyAsync(string hostName, FriendStatus party, byte[]? hostKeyId) => Ui(async () =>
    {
        var verdict = JoinGate.Decide(party, PartyDiscovery.BuildPrefix(Updater.ReleaseVersion()), FriendsController.Current is { } friends ? friends.ModsDoubt : null);
        if (!verdict.CanJoin)
        {
            if (verdict.Why != null) Prompt.Tell(L.T("Join ") + hostName, verdict.Why);
            return;
        }
        // come along: the host's word for who answers the new party's mailbox (its friend's key) is pinned (review S4)
        await MainWindow.Instance!.FriendsPlayPage().JoinFriendAsync(hostName, party, verdict, confirmed: true,
            hostKeyId is { Length: OnlineCrypto.KeyIdLength } ? FriendCrypto.Hex(hostKeyId) : null);
    });

    public void Notice(Notice notice, string text, bool final) => Dispatcher.BeginInvoke(() =>
    {
        if (notice.Kind is MoveNotice.VpnFailed or MoveNotice.MoveTimedOut or MoveNotice.HostMoveFailed) RestartCover.EndAny();
        var level = notice.Kind switch
        {
            MoveNotice.CodeArrived or MoveNotice.Moving or MoveNotice.HostMoving or MoveNotice.BroughtGuests => LogLevel.Good,
            MoveNotice.VpnFailed or MoveNotice.MoveTimedOut or MoveNotice.HostMoveFailed => LogLevel.Bad,
            _ => LogLevel.Warn,
        };
        Ws.Log(text, level);
        if (final)
        {
            // F2 row 13: the one final message, with the launcher's report path (the logs, with addresses hidden).
            if (Prompt.Choose(MoveTexts.Title(notice.Kind), text, L.T("Close"), L.T("Copy logs for a report")) == 1) MainWindow.CopyLogsForReport();
            return;
        }
        // The player waits in the launcher (its game closed for the move) or pressed yes on the title: tell them in a window.
        if (notice.Kind is MoveNotice.HostStaying or MoveNotice.HostMoveFailed or MoveNotice.MoveTimedOut ||
            (notice.Kind is MoveNotice.HostNotHosting or MoveNotice.Refused or MoveNotice.NotFollowed && !Ws.Game.Running))
            Prompt.Tell(MoveTexts.Title(notice.Kind), text);
    });

    public void NoteFailedHost(byte[] hostKeyId) => NetworkMemory.NoteFailedHost(hostKeyId);

    public void MarkNetworkFailed() => NetworkMemory.MarkFailedHere();

    public void ClearNetworkMark()
    {
        if (NetworkMemory.ClearFailedHere())
            Dispatcher.BeginInvoke(() => Ws.Log(L.T("A direct connection worked on this network: the Nightwatch VPN is no longer suggested here."), LogLevel.Good));
    }
}
