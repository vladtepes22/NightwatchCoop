namespace BloodborneLauncher.Core.Online.Friends;

/// <summary>Invite routing, the game's side of "bring your guests along" (friends.md D "Routing", "Come along?").</summary>
public static partial class InviteRouting
{
    /// <summary>YES in game to an invite question. For "invite_host" (this player hosts with guests) each guest first gets a
    /// host-signed "come along" with the new party's code, as far as that party has seats (the rest are told there is no
    /// room), and only then <paramref name="join"/> runs (the friends join path, which closes this game first). Any other
    /// kind joins at once. Call it on the UI thread: <paramref name="join"/> continues there.</summary>
    public static async Task OnInvite(string kind, string fromName, FriendStatus party, Func<Task> join, string? fromKeyId = null)
    {
        if (kind == "invite_host" && OnlineService.Current?.Moves is { } moves)
        {
            try { await moves.BringGuestsAsync(fromName, party, FriendCrypto.KeyIdOf(fromKeyId ?? "")); }
            catch (Exception e) when (e is System.IO.IOException or InvalidOperationException or ArgumentException or OperationCanceledException) { }
        }
        await join();
    }
}
