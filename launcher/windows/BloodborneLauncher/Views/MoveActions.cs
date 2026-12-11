using System.IO;
using System.Windows;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Core.Online.Move;

namespace BloodborneLauncher.Views;

/// <summary>
/// The window's side of come along (friends.md D) and a failed join's messages for <see cref="PartyMoves"/>: closing the
/// game cleanly, the friends join path, and the messages. Called from the online service's thread; everything that touches the window runs on its dispatcher.
/// </summary>
internal sealed class MoveActions : IMoveActions
{
    private static Workspace Ws => Workspace.Current;
    private static System.Windows.Threading.Dispatcher Dispatcher => Application.Current.Dispatcher;

    private static Task<T> Ui<T>(Func<Task<T>> work) => Dispatcher.InvokeAsync(work).Task.Unwrap();
    private static Task Ui(Func<Task> work) => Dispatcher.InvokeAsync(work).Task.Unwrap();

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
        // come along restarts the game: its window's place stays covered (RestartCoverRule)
        var cover = RestartCover.Over(Paths.PortDir, L.T("Restarting the game…"), () => Ws.Game.Running, () => SeamlessSession.Read(Ws.Settings));
        try { PartyCommandWriter.Write(userDir, PartyAction.Quit); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        var until = DateTime.UtcNow + PartyMoves.CloseWait;
        while (Ws.Game.Running && DateTime.UtcNow < until) await Task.Delay(250);
        if (Ws.Game.Running) await Ws.StopGameAsync();
        cover?.OldGameGone();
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

    public void Notice(Notice notice, string text) => Dispatcher.BeginInvoke(() =>
    {
        Ws.Log(text, notice.Kind == MoveNotice.BroughtGuests ? LogLevel.Good : LogLevel.Warn);
        // The player waits in the launcher: tell them in a window.
        if (notice.Kind is MoveNotice.HostNotHosting or MoveNotice.Refused && !Ws.Game.Running)
            Prompt.Tell(MoveTexts.Title(notice.Kind), text);
    });
}
