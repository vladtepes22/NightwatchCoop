namespace BloodborneLauncher.Core.Online.Friends;

/// <summary>A friend, a request or a looked-up identity as the transport hands it over: already checked (the friend code
/// recomputed from sign_pub, dh_sig verified, PROTOCOL 2.3 "lookup" / "friends/list"). <see cref="KeyId"/> is the key id as
/// 32 lowercase hex (the form the game files use); <see cref="Name"/> the name from the decrypted note ("" none) and
/// <see cref="NameT"/> that note's time (Unix ms, 0 unknown).</summary>
public sealed record FriendIdentity(string KeyId, string Code, string Name, long NameT = 0);

/// <summary>friends/list: the friends, the requests to me (oldest first), mine still pending, and the keys I blocked.</summary>
public sealed record FriendListSnapshot(IReadOnlyList<FriendIdentity> Friends, IReadOnlyList<FriendIdentity> Incoming,
    IReadOnlyList<FriendIdentity> Outgoing, IReadOnlyList<string> Blocked);

/// <summary>A Worker error on a friend call (PROTOCOL 5): the code ("friend_cap", "unknown_code", ...).</summary>
public sealed class FriendsException(string code) : Exception(code)
{
    public string Code { get; } = code;
}

/// <summary>
/// The network side of the friends system, implemented by the online client session over OnlineService (signed HTTP calls,
/// the presence socket) and by <see cref="DemoFriendsTransport"/> (BB_FRIENDS_DEMO=1). The friends logic
/// (<see cref="FriendsService"/>) sees only checked, decrypted values; the implementation does the crypto with
/// <see cref="FriendCrypto"/> (status seal / open, invite seal / open, notes, key checks) and the retries of PROTOCOL 2.2.
/// Events may be raised on any thread; the service moves them to its own. Calls fail only with
/// <see cref="FriendsException"/>: a Worker error by its code, a network failure as "offline" (the service shows the text
/// and never sees transport exceptions). After a "resync" the implementation re-sends the last status frame itself;
/// <see cref="ConnectionChanged"/>(true) after each "ready" makes the service publish again too.
/// </summary>
public interface IFriendsTransport : IDisposable
{
    /// <summary>This identity's friend code ("NWF-XXXX-XXXX-XXXX-XXXX") and key id (32 lowercase hex).</summary>
    string OwnCode { get; }
    string OwnKeyId { get; }

    /// <summary>The presence socket is open and authenticated ("ready").</summary>
    bool Connected { get; }

    /// <summary>Opens the presence socket (and registers first when needed, PROTOCOL 2.3 "register"); reconnects by itself
    /// with backoff until <see cref="Stop"/>.</summary>
    void Start();
    void Stop();

    /// <summary>POST /v1/id/register (idempotent). Throws <see cref="FriendsException"/>.</summary>
    Task RegisterAsync(CancellationToken ct = default);

    /// <summary>POST /v1/id/lookup for a pasted friend code; the result is self-certified (code recomputed). Throws
    /// <see cref="FriendsException"/> ("bad_code", "unknown_code").</summary>
    Task<FriendIdentity> LookupAsync(string friendCode, CancellationToken ct = default);

    /// <summary>POST /v1/friends/list.</summary>
    Task<FriendListSnapshot> ListAsync(CancellationToken ct = default);

    /// <summary>POST /v1/friends/request with a note carrying <paramref name="myName"/> (kind 7). True when this made a
    /// friendship at once ("friends"), false while it is pending.</summary>
    Task<bool> RequestAsync(FriendIdentity to, string myName, CancellationToken ct = default);

    /// <summary>POST /v1/friends/accept with my name in the note.</summary>
    Task AcceptAsync(FriendIdentity from, string myName, CancellationToken ct = default);

    /// <summary>POST /v1/friends/notes: a new note carrying <paramref name="myName"/> for each of these friends (after a
    /// rename), so their lists name me as I am called now, also while I am offline or appear offline. Returns the friends
    /// whose note went out (a call that fails part-way returns those before it). Throws <see cref="FriendsException"/> when
    /// nothing went out ("not_found": a server without this route).</summary>
    Task<IReadOnlyList<string>> SendNotesAsync(IReadOnlyList<string> keyIds, string myName, CancellationToken ct = default);

    Task DeclineAsync(string keyId, CancellationToken ct = default);
    Task RemoveAsync(string keyId, CancellationToken ct = default);
    Task BlockAsync(string keyId, CancellationToken ct = default);
    Task UnblockAsync(string keyId, CancellationToken ct = default);

    /// <summary>Sends my status to every friend (one body, a wrap per friend; status + status_more above 100 friends). The
    /// service calls it on change only, and again after a reconnect, a resync and friends_changed.</summary>
    Task PublishStatusAsync(FriendStatus status, CancellationToken ct = default);

    /// <summary>"Appear offline": the status frame {"hidden":true}. Friends see me offline; invites to me are dropped.</summary>
    Task PublishHiddenAsync(CancellationToken ct = default);

    /// <summary>An invite frame to one friend (kind 8 under our channel key). The Worker answers "invite_ack": whether it
    /// handed the invite to the friend's socket (an offline or hidden friend never gets it, and which is not said);
    /// "invite_limit" comes back as an error frame (<see cref="FriendsException"/>).</summary>
    Task<InviteSend> SendInviteAsync(string keyId, Invite invite, CancellationToken ct = default);

    /// <summary>A friend's status, opened and parsed (the freshness rule is the service's).</summary>
    event Action<string, FriendStatus>? StatusReceived;
    /// <summary>"offline": that friend closed its last socket, went hidden, or the friendship ended.</summary>
    event Action<string>? FriendOffline;
    /// <summary>An invite from a friend, opened and parsed.</summary>
    event Action<string, Invite>? InviteReceived;
    /// <summary>An invite frame that came and could not be used (the sender's key id, why): for the activity log.</summary>
    event Action<string, string>? InviteUnreadable;
    /// <summary>"friends_changed": call <see cref="ListAsync"/>.</summary>
    event Action? FriendsChanged;
    /// <summary>The socket opened (true, after "ready") or closed (false).</summary>
    event Action<bool>? ConnectionChanged;
    /// <summary>The players online now, as the Worker last sent it over the open presence socket ("online" frame, PROTOCOL 3.2);
    /// null until it came and again once the socket closed (a number from a closed socket is never kept).</summary>
    int? OnlinePlayers { get; }
    /// <summary>The number changed (a value), or went away with the socket (null).</summary>
    event Action<int?>? OnlinePlayersChanged;
    /// <summary>The owner's broadcast (PROTOCOL 12) once its signature verified, or null when the Worker cleared it.</summary>
    event Action<Broadcast?>? BroadcastReceived;
    /// <summary>"ready" said sockets &gt; 1: the identity is open elsewhere too (the small "also open elsewhere" note).</summary>
    event Action<int>? SocketsChanged;
}

/// <summary>What became of a sent invite (the Worker's "invite_ack", PROTOCOL 3.2).</summary>
public enum InviteSend
{
    /// <summary>The Worker handed it to the friend's socket.</summary>
    Delivered,
    /// <summary>The Worker dropped it: the friend is offline, hidden, reconnecting or no longer a friend.</summary>
    NotDelivered,
    /// <summary>No answer in time: our socket may be down (or a Worker from before invite_ack).</summary>
    NoAnswer,
}
