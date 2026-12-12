namespace BloodborneLauncher.Core.Online.Friends;

/// <summary>What the launcher knows about this player right now, for its own status (<see cref="OwnStatus.Build"/>).</summary>
public sealed record OwnState(bool GameRunning, string Role, string Area, int Players, int Max, int Ng, string Build, string Mods,
    string World, string Code, string Password, string HostName, string Name);

public static class OwnStatus
{
    /// <summary>My status from my state: in the launcher (no game), hosting (the party_status role "host"), in a party
    /// ("guest"), else playing alone. Always open to friends, Online and Local (user, 12 Dec): the code when the
    /// party has no password, else only the lock; the password never goes out in a status (friends type it, user 10 Dec).
    /// T and Seq are set when it is published.</summary>
    public static FriendStatus Build(OwnState s)
    {
        var name = NameRules.Clean(s.Name);
        if (!s.GameRunning) return new FriendStatus { State = FriendState.Launcher, Name = name };
        if (s.Role == "host")
        {
            var open = s.Code.Length > 0;
            var locked = s.Password.Length > 0;
            return new FriendStatus
            {
                State = FriendState.Hosting, Name = name, Area = NameRules.CleanArea(s.Area),
                Players = Math.Clamp(s.Players, 0, FriendStatus.MaxPlayers), Max = Math.Clamp(s.Max, 0, FriendStatus.MaxPlayers),
                Ng = s.Ng, Build = s.Build, Mods = s.Mods, World = s.World,
                Code = open && !locked ? s.Code : "", Locked = open && locked,
            };
        }
        if (s.Role == "guest") return new FriendStatus { State = FriendState.InParty, Name = name, Host = s.HostName.Length > 0 ? NameRules.Clean(s.HostName) : "" };
        return new FriendStatus { State = FriendState.Alone, Name = name, Area = NameRules.CleanArea(s.Area) };
    }

    /// <summary>The party an invite carries: the hosting status with the code and the password, so the invited player
    /// joins at once without typing it. Null when not hosting with a code.</summary>
    public static FriendStatus? BuildInvite(OwnState s) =>
        s.GameRunning && s.Role == "host" && s.Code.Length > 0
            ? Build(s with { Password = "" }) with { Code = s.Code, Password = s.Password, Locked = false }
            : null;

    /// <summary>The same content (time and sequence aside): no new status is sent.</summary>
    public static bool Same(FriendStatus? a, FriendStatus? b) => a != null && b != null && (a with { T = 0, Seq = 0 }) == (b with { T = 0, Seq = 0 });
}

/// <summary>The player's texts for the Worker's friend errors (PROTOCOL 5).</summary>
public static class FriendErrors
{
    public static string Text(string code) => code switch
    {
        "bad_code" => L.T("That is not a friend code. Friend codes look like NWF-XXXX-XXXX-XXXX-XXXX."),
        "unknown_code" or "unknown_identity" => L.T("No player has this friend code."),
        "self" => L.T("That is your own friend code."),
        "you_blocked" => L.T("You blocked this player. Unblock them first (Requests and blocked)."),
        "no_request" => L.T("That request is gone."),
        "friend_cap" => string.Format(L.T("A friend list holds at most {0} friends."), FriendLimits.MaxFriends),
        "request_limit" => L.T("Too many friend requests for now. Try again later."),
        "target_full" => L.T("This player has too many open requests right now."),
        "already" => L.T("You are friends already."),
        "pending" => L.T("Your request is already waiting for an answer."),
        "rate_limited" or "too_many_sockets" or "banned" => L.T("The friends server asks to wait a moment. Try again in a minute."),
        "offline" => L.T("The friends server can't be reached right now."),
        _ => L.T("The friends server refused this. Try again later."),
    };
}

/// <summary>
/// The friends logic between the transport and the UI (friends.md D): the list with its statuses (freshness rule), requests,
/// my status (sent only when it changes; "Appear offline"), invites with expiry / replace / mute / block and their route,
/// and the friend cap. All state changes happen on the thread that made the service (the UI thread); transport events are
/// posted there.
/// </summary>
public sealed class FriendsService : IDisposable
{
    private readonly IFriendsTransport _transport;
    private readonly Func<DateTimeOffset> _clock;
    private readonly SynchronizationContext? _context;
    private readonly Dictionary<string, Friend> _friends = new(StringComparer.Ordinal);
    private readonly StatusFreshness _freshness = new();
    private readonly StatusSequencer _sequencer = new();
    private readonly List<DateTimeOffset> _sentRequests = new();
    private FriendStatus? _lastPublished;
    private FriendStatus? _wanted;
    private bool _hiddenSent;
    private bool _notesBusy, _notesOff;
    private DateTimeOffset _notesRetry = DateTimeOffset.MinValue;

    /// <param name="hidden">"Appear offline" as it was saved: the first thing this service publishes is then the hidden
    /// state, never a status.</param>
    public FriendsService(IFriendsTransport transport, Func<DateTimeOffset>? clock = null, bool hidden = false)
    {
        Hidden = hidden;
        _transport = transport;
        _clock = clock ?? (() => DateTimeOffset.UtcNow);
        _context = SynchronizationContext.Current;
        transport.StatusReceived += (from, status) => Post(() => OnStatus(from, status));
        transport.FriendOffline += from => Post(() => OnOffline(from));
        transport.InviteReceived += (from, invite) => Post(() => OnInvite(from, invite));
        transport.InviteUnreadable += (from, why) => Post(() => InviteDropped?.Invoke(_friends.TryGetValue(from, out var f) ? f.Name : "", why));
        transport.FriendsChanged += () => Post(() => _ = RefreshAsync());
        transport.ConnectionChanged += up => Post(() => OnConnection(up));
        transport.OnlinePlayersChanged += n => Post(() =>
        {
            OnlinePlayers = n;
            Changed?.Invoke();
            OnlinePlayersShown?.Invoke(n);
        });
        transport.BroadcastReceived += b => Post(() => BroadcastShown?.Invoke(b));
        transport.SocketsChanged += n => Post(() => { OtherWindows = Math.Max(0, n - 1); Changed?.Invoke(); });
    }

    public IFriendsTransport Transport => _transport;
    public string OwnCode => _transport.OwnCode;
    public bool Connected => _transport.Connected;
    /// <summary>The players online now (the Worker's count, PROTOCOL 3.2) while the presence socket is up; null otherwise.</summary>
    public int? OnlinePlayers { get; private set; }
    /// <summary>Any service's <see cref="OnlinePlayers"/> changed (a value, or null when its socket closed): the main window's
    /// "Online players" text follows it, whichever service exists (none = the online features are off).</summary>
    public static event Action<int?>? OnlinePlayersShown;
    /// <summary>A verified owner broadcast arrived (null: cleared): the main window's banner (BroadcastBoard) takes it.</summary>
    public static event Action<Broadcast?>? BroadcastShown;
    /// <summary>Other launcher windows open on this identity ("also open elsewhere").</summary>
    public int OtherWindows { get; private set; }
    public IReadOnlyCollection<Friend> Friends => _friends.Values;
    public IReadOnlyList<FriendIdentity> Incoming { get; private set; } = Array.Empty<FriendIdentity>();
    public IReadOnlyList<FriendIdentity> Outgoing { get; private set; } = Array.Empty<FriendIdentity>();
    public IReadOnlyList<string> Blocked { get; private set; } = Array.Empty<string>();
    public InviteBook Invites { get; } = new();
    /// <summary>"Appear offline": friends see me offline and no invite reaches me. My own invites still go out (with the party
    /// code and password), so a hidden host is joined by the players it invites and by nobody else: its party is in no
    /// lobby (Lobby.LobbyHostRules).</summary>
    public bool Hidden { get; private set; }
    /// <summary>The names kept between launcher starts (each friend's last name, which notes carry my name); memory only
    /// unless the launcher gives it a file.</summary>
    public FriendNames Names { get; init; } = new(null);
    /// <summary>The player switched "Appear offline" (the new value): the launcher saves it.</summary>
    public event Action<bool>? HiddenChanged;
    /// <summary>Where a new invite goes now (the UI sets it: game running, launcher visible / minimized / hidden).</summary>
    public Func<InviteRoute> RouteNow { get; set; } = () => InviteRoute.Popup;

    /// <summary>The list, a status, a request or the connection changed: redraw.</summary>
    public event Action? Changed;
    /// <summary>An invite to show on its route (the pop-up, the Windows notification, or the in-game question).</summary>
    public event Action<PendingInvite>? InviteArrived;
    /// <summary>An invite went away (expired, replaced, its host stopped hosting, answered): hide its prompt.</summary>
    public event Action<PendingInvite>? InviteGone;
    /// <summary>A friend was removed or blocked: the party secret must be renewed (friends-security.md 4 D).</summary>
    public event Action? SecretRenewalNeeded;

    /// <summary>Runs a transport event on the UI context; a handler that throws is noted, never the launcher's error dialog
    /// (review T4).</summary>
    private void Post(Action action)
    {
        void Run() => OnlineFaults.Guard("friends", action);
        if (_context != null && SynchronizationContext.Current != _context) _context.Post(_ => Run(), null);
        else Run();
    }

    public void Start() => _transport.Start();

    public void Dispose()
    {
        _transport.Stop();
        _transport.Dispose();
    }

    // ---------------------------------------------------------------- the list

    /// <summary>friends/list: friends (kept statuses survive), requests, blocks. A friend no longer listed is dropped.</summary>
    public async Task RefreshAsync()
    {
        FriendListSnapshot list;
        try { list = await _transport.ListAsync(); }
        catch (FriendsException) { return; }
        catch (Exception e)
        {
            OnlineFaults.Note("friends list", e);  // the next refresh tries again (review T4: never broken for good)
            return;
        }
        Apply(list);
        await PublishAsync(force: true);  // a new friend has no wrap until we send one (PROTOCOL 3.2)
        await SendNotesAsync();
    }

    public void Apply(FriendListSnapshot list)
    {
        var keep = new HashSet<string>(list.Friends.Select(f => f.KeyId), StringComparer.Ordinal);
        foreach (var gone in _friends.Keys.Where(k => !keep.Contains(k)).ToList())
        {
            _friends.Remove(gone);
            _freshness.Forget(gone);
            DropInviteFrom(gone);
        }
        foreach (var f in list.Friends.Take(FriendLimits.MaxFriends))
        {
            if (FriendCrypto.KeyIdOf(f.KeyId) == null) continue;
            if (!_friends.TryGetValue(f.KeyId, out var known))
            {
                known = _friends[f.KeyId] = new Friend { KeyId = f.KeyId, Code = f.Code, NoteName = NameRules.Clean(f.Name) };
                if (Names.Seen(f.KeyId) is { } seen) (known.SeenName, known.SeenT) = seen;
            }
            else if (f.Name.Length > 0) known.NoteName = NameRules.Clean(f.Name);
            if (f.Name.Length > 0) known.NoteT = f.NameT;
        }
        Names.Keep(_friends.Keys);
        Incoming = list.Incoming.Select(r => r with { Name = NameRules.Clean(r.Name) }).ToList();
        Outgoing = list.Outgoing.ToList();
        Blocked = list.Blocked.ToList();
        Invites.SetBlocked(Blocked);
        Changed?.Invoke();
    }

    private void OnStatus(string from, FriendStatus status)
    {
        if (!_friends.TryGetValue(from, out var friend)) return;
        if (!_freshness.Accept(from, status.Seq, status.T)) return;
        var wasHosting = friend.State == FriendState.Hosting;
        friend.Status = status;
        if (status.Name.Length > 0)
        {
            // The name stays with the friend when it goes offline and over a launcher restart; written when it changed, or
            // when the remembered time lies before the note's (the offline row takes the newer of the two).
            var name = NameRules.Clean(status.Name);
            var write = name != friend.SeenName || friend.SeenT < friend.NoteT;
            friend.SeenName = name;
            friend.SeenT = Math.Max(friend.SeenT, status.T);
            if (write) Names.SetSeen(from, name, friend.SeenT);
        }
        if (Invites.StatusChanged(from, wasHosting, status.State) is { } gone) InviteGone?.Invoke(gone);
        Changed?.Invoke();
    }

    private void OnOffline(string from)
    {
        if (!_friends.TryGetValue(from, out var friend)) return;
        friend.Status = null;
        DropInviteFrom(from);
        Changed?.Invoke();
    }

    private void OnConnection(bool up)
    {
        // For the activity log: an invite to or from this launcher is lost while this socket is down (user, 12 Dec 2026).
        Note?.Invoke(up ? "Friends server: connected" : "Friends server: connection lost, reconnecting");
        if (up) _ = RefreshAsync();
        else
        {
            // Nobody's status is known while the socket is closed; the Worker's cached copies after the next "ready" count
            // again (they may repeat the (seq, t) last kept).
            foreach (var f in _friends.Values) f.Status = null;
            _freshness.Clear();
            _lastPublished = null;
            _hiddenSent = false;
        }
        Changed?.Invoke();
    }

    public IReadOnlyList<FriendGroup> Groups(string ownBuildPrefix, bool selfHosting, string? search = null, Func<FriendStatus, string?>? modsDoubt = null) =>
        FriendRows.Groups(_friends.Values, ownBuildPrefix, selfHosting, search, modsDoubt);

    public IReadOnlyList<FriendGroup> Groups(string ownBuildPrefix, InviteOffer offer, string? search = null, Func<FriendStatus, string?>? modsDoubt = null) =>
        FriendRows.Groups(_friends.Values, ownBuildPrefix, offer, search, modsDoubt);

    public Friend? Find(string keyId) => _friends.GetValueOrDefault(keyId);

    // ---------------------------------------------------------------- requests

    /// <summary>Add friend with a pasted code. Returns null on success ("sent" or "now friends" in <paramref name="madeFriends"/>),
    /// else the player's text for why not. The code is parsed strictly before anything is sent, and the looked-up key must
    /// recompute to it (the transport checks; a mismatch is "bad_code").</summary>
    public async Task<(string? Error, bool MadeFriends)> AddAsync(string pasted, string myName)
    {
        if (OnlineCrypto.ParseFriendCode(pasted) is not { } code) return (FriendErrors.Text("bad_code"), false);
        if (OnlineCrypto.ParseFriendCode(OwnCode) == code) return (FriendErrors.Text("self"), false);
        if (_friends.Values.Any(f => OnlineCrypto.ParseFriendCode(f.Code) == code)) return (FriendErrors.Text("already"), false);
        if (!FriendLimits.CanAdd(_friends.Count)) return (FriendErrors.Text("friend_cap"), false);
        var now = _clock();
        _sentRequests.RemoveAll(t => now - t > TimeSpan.FromDays(1));
        if (FriendLimits.RequestCap(_sentRequests, now) is { } cap) return (FriendErrors.Text(cap), false);
        try
        {
            var who = await _transport.LookupAsync(code);
            if (Outgoing.Any(o => o.KeyId == who.KeyId)) return (FriendErrors.Text("pending"), false);
            var made = await _transport.RequestAsync(who, myName);
            if (made) Names.SetSent(new[] { who.KeyId }, NameRules.Clean(myName));
            _sentRequests.Add(now);
            await RefreshAsync();
            return (null, made);
        }
        catch (FriendsException e) { return (FriendErrors.Text(e.Code), false); }
    }

    public async Task<string?> AcceptAsync(FriendIdentity from, string myName)
    {
        if (!FriendLimits.CanAdd(_friends.Count)) return FriendErrors.Text("friend_cap");
        try { await _transport.AcceptAsync(from, myName); }
        catch (FriendsException e) { return FriendErrors.Text(e.Code); }
        Names.SetSent(new[] { from.KeyId }, NameRules.Clean(myName));  // the accept's note carries this name
        await RefreshAsync();
        return null;
    }

    public async Task DeclineAsync(string keyId)
    {
        try { await _transport.DeclineAsync(keyId); }
        catch (FriendsException) { }
        await RefreshAsync();
    }

    /// <summary>Remove a friend (both edges go; the party secret is renewed: the removed player may hold the code), or
    /// cancel my pending request to someone (the same Worker call; no renewal, it never was a friend).</summary>
    public async Task<string?> RemoveAsync(string keyId)
    {
        try { await _transport.RemoveAsync(keyId); }
        catch (FriendsException e) { return FriendErrors.Text(e.Code); }
        var wasFriend = _friends.ContainsKey(keyId);
        Drop(keyId);
        if (wasFriend) SecretRenewalNeeded?.Invoke();
        await RefreshAsync();
        return null;
    }

    /// <summary>Block (a friend, a requester): permanent; its invites and requests stop; the party secret is renewed.</summary>
    public async Task<string?> BlockAsync(string keyId)
    {
        try { await _transport.BlockAsync(keyId); }
        catch (FriendsException e) { return FriendErrors.Text(e.Code); }
        Invites.Block(keyId);
        var wasFriend = _friends.ContainsKey(keyId);
        Drop(keyId);
        if (wasFriend) SecretRenewalNeeded?.Invoke();
        await RefreshAsync();
        return null;
    }

    public async Task UnblockAsync(string keyId)
    {
        try { await _transport.UnblockAsync(keyId); }
        catch (FriendsException) { }
        Invites.Unblock(keyId);
        await RefreshAsync();
    }

    private void Drop(string keyId)
    {
        _friends.Remove(keyId);
        _freshness.Forget(keyId);
        Names.Forget(keyId);
        DropInviteFrom(keyId);
        Changed?.Invoke();
    }

    // ---------------------------------------------------------------- my status

    /// <summary>My state changed (or the timer looked again): a new status goes out only when its content changed.</summary>
    public async Task UpdateOwnAsync(OwnState state)
    {
        _wanted = OwnStatus.Build(state);
        await PublishAsync(force: false);
        await SendNotesAsync();
    }

    /// <summary>How long a failed note update waits before the next try.</summary>
    public static readonly TimeSpan NotesRetry = TimeSpan.FromMinutes(5);

    /// <summary>My name in my friends' lists: a friend whose note from me carries another name (I renamed, or the request
    /// went out under an older name) gets a new note, so its list names me as I am called now while I am offline or appear
    /// offline too. Nothing is sent while every note is current.</summary>
    private async Task SendNotesAsync()
    {
        if (_notesBusy || _notesOff || !_transport.Connected || _wanted is not { Name.Length: > 0 } own) return;
        var name = own.Name;
        var stale = _friends.Keys.Where(k => Names.Sent(k) != name).ToList();
        var now = _clock();
        if (stale.Count == 0 || now < _notesRetry) return;
        _notesBusy = true;
        try
        {
            var sent = await _transport.SendNotesAsync(stale, name);
            Names.SetSent(sent, name);
            if (sent.Count < stale.Count) _notesRetry = now + NotesRetry;
        }
        catch (FriendsException e)
        {
            if (e.Code == "not_found") _notesOff = true;  // a server without the route: the names still travel in statuses
            else _notesRetry = now + NotesRetry;
        }
        finally { _notesBusy = false; }
    }

    public FriendStatus? LastPublished => _lastPublished;

    public async Task SetHiddenAsync(bool hidden)
    {
        if (Hidden == hidden) return;
        Hidden = hidden;
        _hiddenSent = false;
        _lastPublished = null;
        if (hidden && Invites.Current is { } c) { Invites.Dismiss(c); InviteGone?.Invoke(c); }
        HiddenChanged?.Invoke(hidden);
        await PublishAsync(force: true);
        Changed?.Invoke();
    }

    private async Task PublishAsync(bool force)
    {
        if (!_transport.Connected) return;
        try
        {
            if (Hidden)
            {
                if (_hiddenSent && !force) return;
                await _transport.PublishHiddenAsync();
                _hiddenSent = true;
                return;
            }
            if (_wanted == null) return;
            if (!force && OwnStatus.Same(_wanted, _lastPublished)) return;
            var now = _clock().ToUnixTimeMilliseconds();
            var status = _wanted with { T = now, Seq = _sequencer.Next(now) };
            await _transport.PublishStatusAsync(status);
            _lastPublished = status;
        }
        catch (FriendsException) { }
    }

    // ---------------------------------------------------------------- invites

    /// <summary>A dropped invite is sent once more after this long (the friend's launcher may be reconnecting).</summary>
    public static TimeSpan InviteRetryDelay { get; set; } = TimeSpan.FromSeconds(1.5);

    /// <summary>Lines for the activity log: the friends server's connection, each invite's short id and what became of it.</summary>
    public event Action<string>? Note;

    /// <summary>Invite a friend to my party (I am hosting) or, as a guest, to my host's party: the invite carries the party's
    /// hosting status with the code and the password (<see cref="OwnStatus.BuildInvite"/>, <see cref="GuestInvites.Build"/>:
    /// the latter with the host's key id), so the friend joins without typing it.</summary>
    public async Task<string?> InviteAsync(string keyId, FriendStatus? hosting)
    {
        if (hosting is not { State: FriendState.Hosting, Code.Length: > 0 }) return L.T("Host a party first.");
        if (!_friends.TryGetValue(keyId, out var friend) || !friend.Online) return L.T("This friend is offline.");
        // One invite (one id), sent at most twice: the friend's launcher drops the second copy if both arrive ("seen before").
        var invite = Invite.Create(hosting, _clock().ToUnixTimeMilliseconds());
        var tag = invite.Id.Length > 8 ? invite.Id[..8] : invite.Id;
        for (var attempt = 1; ; attempt++)
        {
            InviteSend result;
            try { result = await _transport.SendInviteAsync(keyId, invite); }
            catch (FriendsException e)
            {
                Note?.Invoke($"Invite {tag} to {friend.Name}: {e.Code}");
                return e.Code == "invite_limit" ? L.T("Too many invites for now. Try again in a few minutes.") : FriendErrors.Text(e.Code);
            }
            var what = result switch
            {
                InviteSend.Delivered => "handed to the friend's launcher",
                InviteSend.NotDelivered => "dropped by the server (the friend is offline or reconnecting)",
                _ => "no answer from the server",
            };
            Note?.Invoke($"Invite {tag} to {friend.Name} (try {attempt}): {what}");
            if (result == InviteSend.Delivered) return null;
            if (attempt == 2)
                return result == InviteSend.NotDelivered
                    ? string.Format(L.T("{0} didn't get the invite: their launcher isn't connected right now. Try again in a moment."), friend.Name)
                    : L.T("The friends server didn't answer. Try the invite again in a moment.");
            await Task.Delay(InviteRetryDelay);
        }
    }

    /// <summary>An invite came and was not shown (the sender's name, why): for the activity log, never a prompt.</summary>
    public event Action<string, string>? InviteDropped;

    private void OnInvite(string from, Invite invite)
    {
        if (Hidden || !_friends.TryGetValue(from, out var friend))
        {
            InviteDropped?.Invoke("", Hidden ? "you appear offline" : "not from a friend");
            return;
        }
        var pending = Invites.Receive(from, friend.Name, invite, _clock(), RouteNow(), out var replaced);
        if (pending == null)
        {
            InviteDropped?.Invoke(friend.Name, Invites.LastDrop);
            return;
        }
        if (replaced != null) InviteGone?.Invoke(replaced);
        InviteArrived?.Invoke(pending);
    }

    /// <summary>Called about once a second: an invite whose 5 minutes are up goes away.</summary>
    public void Tick()
    {
        if (Invites.Expire(_clock()) is { } gone) InviteGone?.Invoke(gone);
    }

    public void Ignore(PendingInvite invite)
    {
        Invites.Ignore(invite, _clock());
        InviteGone?.Invoke(invite);
    }

    public void Dismiss(PendingInvite invite)
    {
        Invites.Dismiss(invite);
        InviteGone?.Invoke(invite);
    }

    public void Take(PendingInvite invite)
    {
        Invites.Take(invite);
        InviteGone?.Invoke(invite);
    }

    private void DropInviteFrom(string from)
    {
        if (Invites.HostStopped(from) is { } gone) InviteGone?.Invoke(gone);
    }
}
