using BloodborneLauncher.Core.Online.Friends;

namespace BloodborneLauncher.Core.Online.Move;

// The pure halves of piece F (friends.md F, F2; security 4 F) and of "come along" (friends.md D): state machines that take
// events with the time and give back the effects to run. The I/O around them (PartyMoves) runs the effects and feeds their
// results back. Nothing here touches files, the network, the VPN or the game.

/// <summary>Something a flow wants done.</summary>
public abstract record MoveEffect;

/// <summary>A YES / NO question in game (party_command.json "ask").</summary>
public sealed record AskInGame(string Id, string Kind, string Who, string Target = "", int Count = 0, bool Install = false) : MoveEffect;

public sealed record CancelInGame(string Id) : MoveEffect;

/// <summary>The game quits cleanly (party_command.json "quit"), then GameRunner's stop for what is left.</summary>
public sealed record CloseGame : MoveEffect;

/// <summary>The Nightwatch VPN: installed when missing (the player said yes; Windows asks for permission), enrolled, connected.</summary>
public sealed record ConnectVpn : MoveEffect;

/// <summary>The game starts again as a guest that waits for its code file (MoveEnv.Restart with the flow's wait).</summary>
public sealed record StartGuestGame : MoveEffect;

/// <summary>The game starts hosting on the VPN route (an Online party on the Nightwatch VPN) and loads the same save.</summary>
public sealed record StartHostGame : MoveEffect;

/// <summary>The checked VPN code goes into the waiting game's code file.</summary>
public sealed record WriteCodeFile(string Code) : MoveEffect;

/// <summary>A code that will not come: the code file says "alone", so a game waiting on the title plays alone (as the title's
/// CANCEL) and a game about to start does so at once. Never a quit.</summary>
public sealed record PlayAlone : MoveEffect;

/// <summary>A kind-10 message to the host (a join request, a member's answer).</summary>
public sealed record PostToHost(ToHostType Type, byte[] Ref) : MoveEffect;

/// <summary>A host-signed kind-4 message to one guest or member.</summary>
public sealed record SendParty(byte[] Tag, byte[] JoinPub, PartyMessage Message) : MoveEffect;

/// <summary>The per-network mark (friends.md E): a guest counts the host it failed with and marks its network from two hosts
/// on; a host marks its network at once.</summary>
public sealed record NoteFailedJoin(bool Guest) : MoveEffect;

/// <summary>A message to the player (texts: <see cref="MoveTexts"/>).</summary>
public sealed record Notice(MoveNotice Kind, string Name = "", string Detail = "", int Count = 0) : MoveEffect;

/// <summary>Join another party through the friends join path (come along).</summary>
/// <param name="HostKey">The party host's key id the join expects (come along's target_key; null: none known).</param>
public sealed record JoinParty(string HostName, FriendStatus Party, byte[]? HostKey = null) : MoveEffect;

public enum MoveNotice
{
    /// <summary>The host answered Keep playing (or its question closed unanswered).</summary>
    HostStaying,
    /// <summary>F2 row 7: no live hello for the party (not hosting, or its online features are off).</summary>
    HostNotHosting,
    /// <summary>F2 row 8: the game refused the join (password, full, mismatch); Detail = the game's reason.</summary>
    Refused,
    /// <summary>F2 row 13: the Nightwatch VPN itself failed (install declined / failed, enrollment, blocked, server down).</summary>
    VpnFailed,
    /// <summary>The host said yes: the party is moving (shown to a waiting guest).</summary>
    Moving,
    /// <summary>The host's VPN code arrived and went to the game (a game playing alone restarts into the join).</summary>
    CodeArrived,
    /// <summary>A move that started never delivered a code.</summary>
    MoveTimedOut,
    /// <summary>The host's own move failed after it said yes ("stay" after "move").</summary>
    HostMoveFailed,
    /// <summary>Host: members that did not follow (Name = the ones that said no, Count = no answer).</summary>
    NotFollowed,
    /// <summary>Host: the party is moving; Count = members asked.</summary>
    HostMoving,
    /// <summary>Member: the new host's party has no seat (Name = the old host, Detail = the new one).</summary>
    NoRoom,
    /// <summary>Host: guests told to come along (Count) and guests without a seat (Detail = count as text).</summary>
    BroughtGuests,
}

/// <summary>The ids the game echoes (8-32 hex, online_ask_rules.h ValidId).</summary>
public static class AskIds
{
    public static string New() => Convert.ToHexString(System.Security.Cryptography.RandomNumberGenerator.GetBytes(8)).ToLowerInvariant();
}

/// <summary>A failed guest (after its title "yes") or a member (after a verified move) following the host to the VPN.</summary>
public enum FollowKind { Guest, Member }

public enum FollowPhase { Asked, Closing, Vpn, Starting, Waiting, Alone, Offered, Joined, Stayed, Failed }

/// <summary>
/// One player following the party to the Nightwatch VPN (friends.md F steps 4 and 7, "Ends the steps leave open"; user, 10 Dec:
/// the guest keeps asking until the host answers; friends-review T6: a guest asking from the world keeps playing):
/// <list type="number">
/// <item>Guest on the title: its "yes" -> the join request is posted (one request id; re-posts are delivery retries, the host
/// asks once per id), the host this join failed with is noted for the network mark, the game closes cleanly. Guest in the
/// world (F2 rows 9 / 11, <see cref="InWorld"/>): the request is posted the same way, but the game keeps playing (phase
/// Alone) until the host says yes. Member: a verified move -> the question in game; yes -> "follow" to the host and the game
/// closes; no (or closed) -> "stay" to the host, and it stays.</item>
/// <item>Game closed -> the VPN (installed first when missing). Failed -> the final message (F2 row 13).</item>
/// <item>VPN up -> the game starts again and waits on the title for its code file: <see cref="TitleWaitS"/> while the host
/// has not answered (the request re-posted every <see cref="RepostMs"/>), <see cref="AcceptedWaitS"/> once it said yes.
/// The wait ends without a code -> the game plays alone (as the title's CANCEL, engine code_wait_alone) and says so
/// (<see cref="GameAlone"/>); the request goes on, re-posted every <see cref="AloneRepostMs"/>, for as long as that game
/// runs.</item>
/// <item>The host's code (verified, in the tunnel /22) -> the code file, whenever it comes. A game still waiting takes it.
/// A game playing alone is asked first (kind "moved", YES first: "&lt;host&gt; is moving the party ... Join now?"; also on
/// the host's "move" before the code): YES -> the clean close and the restart into the join (the VPN checked again on the
/// way), NO -> it keeps playing alone and the request ends; a question that could not open is asked again
/// (<see cref="OfferAgainMs"/>, at most <see cref="MaxOffers"/> times).</item>
/// <item>"stay" before the host said yes -> "&lt;host&gt; is staying on this connection"; "stay" after the yes = its move
/// failed; no code within <see cref="CodeWaitMs"/> of the yes -> timed out. The game is never quit for it: a game waiting on
/// the title is told to play alone (the code file's "alone" line), one playing alone keeps playing, and a game closed for
/// the move comes back (without the VPN step) to play alone.</item>
/// <item>The player closes the game (or the launcher) while the request waits: it ends quietly.</item>
/// </list>
/// </summary>
public sealed class FollowFlow
{
    public const long CodeWaitMs = 600_000 + 30_000, RepostMs = 20_000, OfferAgainMs = 30_000;
    public const int TitleWaitS = 60, AcceptedWaitS = 600, MaxOffers = 3;
    /// <summary>The request's re-post interval while the game plays alone (a setting for the end-to-end test).</summary>
    public static long AloneRepostMs { get; set; } = 30_000;

    private readonly bool _vpnInstalled;
    private readonly long _start;
    private long _postedAt, _acceptedAt = -1, _yesAt = -1, _offerAgainAt = -1;
    private int _offers;
    private bool _gameUp, _movingTold, _stayed, _rejoined;
    private FollowPhase _endPhase = FollowPhase.Stayed;
    private string? _code;

    public FollowKind Kind { get; }
    public byte[] Ref { get; }
    public string RefKey => B64u.Encode(Ref);
    public string Host { get; }
    public string AskId { get; }
    /// <summary>The id the restarted game answers with when its code wait ends without a code (BB_PARTY_CODE_ALONE).</summary>
    public string WaitId { get; } = AskIds.New();
    /// <summary>The id of the in-game question "&lt;host&gt; is moving the party ... Join now?" (kind "moved").</summary>
    public string OfferId { get; } = AskIds.New();
    /// <summary>A guest that asked from the world (rows 9 / 11): its game was never closed for the request.</summary>
    public bool FromWorld { get; private set; }
    public FollowPhase Phase { get; private set; }
    public bool Done => Phase is FollowPhase.Joined or FollowPhase.Stayed or FollowPhase.Failed;
    public bool Accepted => _acceptedAt >= 0;
    /// <summary>Join requests posted so far (the first and every re-post).</summary>
    public int Posts { get; private set; }
    /// <summary>The restarted game's wait for its code on the title: short while the host has not answered.</summary>
    public int CodeWaitS => Kind == FollowKind.Guest && !Accepted ? TitleWaitS : AcceptedWaitS;

    private FollowFlow(FollowKind kind, byte[] reference, string host, string askId, bool vpnInstalled, long now, FollowPhase phase)
    {
        Kind = kind;
        Ref = reference;
        Host = NameRules.Clean(host);
        AskId = askId;
        _vpnInstalled = vpnInstalled;
        _start = now;
        Phase = phase;
    }

    /// <summary>A guest whose title question got "yes" (the host's hello is live: <see cref="JoinFailure.CanMove"/>).</summary>
    public static FollowFlow Guest(byte[] requestId, string host, bool vpnInstalled, long now, out List<MoveEffect> effects)
    {
        var flow = new FollowFlow(FollowKind.Guest, requestId, host, "", vpnInstalled, now, FollowPhase.Closing) { _postedAt = now, _yesAt = now, Posts = 1 };
        effects = new List<MoveEffect> { new PostToHost(ToHostType.Join, requestId), new NoteFailedJoin(true), new CloseGame() };
        return flow;
    }

    /// <summary>A guest whose game asked from the world (F2 rows 9 / 11: "yes, ask"): the request goes out, the game keeps
    /// playing until the host says yes (friends-review T6), then the player is asked to join.</summary>
    public static FollowFlow InWorld(byte[] requestId, string host, bool vpnInstalled, long now, out List<MoveEffect> effects)
    {
        var flow = new FollowFlow(FollowKind.Guest, requestId, host, "", vpnInstalled, now, FollowPhase.Alone)
            { _postedAt = now, _yesAt = now, Posts = 1, _gameUp = true, FromWorld = true };
        effects = new List<MoveEffect> { new PostToHost(ToHostType.Join, requestId), new NoteFailedJoin(true) };
        return flow;
    }

    /// <summary>A member that got a verified "move" from its host.</summary>
    public static FollowFlow Member(byte[] moveId, string host, string askId, bool vpnInstalled, long now, out List<MoveEffect> effects)
    {
        var flow = new FollowFlow(FollowKind.Member, moveId, host, askId, vpnInstalled, now, FollowPhase.Asked) { _acceptedAt = now };
        effects = new List<MoveEffect> { new AskInGame(askId, "move_member", flow.Host, Install: !vpnInstalled) };
        return flow;
    }

    /// <summary>The game's answer to this flow's question: the member's "yes" / "no" / "closed", or the guest's answer to
    /// "join now?" (kind "moved").</summary>
    public List<MoveEffect> Answer(string answer, long now)
    {
        if (Phase == FollowPhase.Offered)
        {
            switch (answer)
            {
                case "yes":
                    Phase = FollowPhase.Closing;
                    if (_code != null) _rejoined = true;  // the restart goes with the code in its file
                    var fx = new List<MoveEffect> { new CloseGame() };
                    if (_code != null) fx.Insert(0, new Notice(MoveNotice.CodeArrived, Host));
                    return fx;
                case "no":
                    Phase = FollowPhase.Stayed;  // keeps playing alone; the request ends
                    return new();
                default:
                    // the question could not open (a long cutscene, a menu) or went with a world change: asked again
                    if (_offers >= MaxOffers) Phase = FollowPhase.Stayed;
                    else _offerAgainAt = now + OfferAgainMs;
                    return new();
            }
        }
        if (Kind != FollowKind.Member || Phase != FollowPhase.Asked) return new();
        if (answer == "yes")
        {
            Phase = FollowPhase.Closing;
            _yesAt = now;
            return new() { new PostToHost(ToHostType.Follow, Ref), new CloseGame() };
        }
        Phase = FollowPhase.Stayed;
        return new() { new PostToHost(ToHostType.Stay, Ref) };
    }

    public List<MoveEffect> GameClosed(long now)
    {
        if (Phase != FollowPhase.Closing) return new();
        if (_stayed)
        {
            // the host stays: the game comes back to play alone (its code file says so), no VPN step
            Phase = FollowPhase.Starting;
            return new() { new StartGuestGame() };
        }
        Phase = FollowPhase.Vpn;
        return new() { new ConnectVpn() };
    }

    public List<MoveEffect> VpnDone(bool ok, string why, long now)
    {
        if (Phase != FollowPhase.Vpn) return new();
        if (!ok && !_stayed)
        {
            Phase = FollowPhase.Failed;
            return new() { new Notice(MoveNotice.VpnFailed, Host, why) };
        }
        Phase = FollowPhase.Starting;
        return new() { new StartGuestGame() };
    }

    /// <summary>The waiting game started (or could not: <paramref name="ok"/> false ends the flow quietly; the launcher said why).</summary>
    public List<MoveEffect> GameStarted(bool ok, long now)
    {
        if (Phase != FollowPhase.Starting) return new();
        if (!ok)
        {
            Phase = FollowPhase.Failed;
            return new();
        }
        _gameUp = true;
        Phase = _stayed ? _endPhase : _code != null ? FollowPhase.Joined : FollowPhase.Waiting;
        return new();
    }

    /// <summary>The restarted game's code wait ended without a code (party_requests.json kind "code_wait"): it plays alone.</summary>
    public List<MoveEffect> GameAlone(long now)
    {
        if (Phase == FollowPhase.Waiting)
        {
            Phase = FollowPhase.Alone;
            return new();
        }
        // the code reached the file just after the game's last look: the game plays alone, so it restarts into the join
        if (Phase == FollowPhase.Joined && _code != null && _gameUp)
        {
            if (_rejoined)
            {
                Phase = FollowPhase.Failed;  // the code did not work after a restart either: leave the game alone
                return new();
            }
            return Rejoin(now, new List<MoveEffect>());
        }
        return new();
    }

    /// <summary>The game is gone and the launcher did not close it (the player quit): a request still waiting, or a "join
    /// now?" not answered, ends quietly.</summary>
    public List<MoveEffect> GameGone(long now)
    {
        switch (Phase)
        {
            case FollowPhase.Waiting or FollowPhase.Alone or FollowPhase.Offered:
                Phase = FollowPhase.Stayed;
                _gameUp = false;
                return new();
            default:
                return new();
        }
    }

    /// <summary>A verified message from the host for this flow's reference.</summary>
    public List<MoveEffect> FromHost(PartyMessage m, long now)
    {
        if (Done || _stayed || !m.Ref.AsSpan().SequenceEqual(Ref)) return new();
        switch (m.Type)
        {
            case PartyMessageType.Move when Kind == FollowKind.Guest:
                if (_acceptedAt < 0) _acceptedAt = now;
                if (_movingTold) return new();
                _movingTold = true;
                var moving = new List<MoveEffect> { new Notice(MoveNotice.Moving, Host) };
                // playing alone: asked now (the game can close and connect the VPN while the host restarts)
                return Phase == FollowPhase.Alone ? Offer(now, moving) : moving;
            case PartyMessageType.Code:
                if (Phase == FollowPhase.Asked || _code == m.Code) return new();
                _code = m.Code;
                if (Kind == FollowKind.Guest && _acceptedAt < 0) _acceptedAt = now;  // a code is a yes too ("move" may have been lost)
                var effects = new List<MoveEffect> { new WriteCodeFile(m.Code) };
                if (Phase == FollowPhase.Alone) return Offer(now, effects);  // asked first; the notice with its yes
                if (Phase == FollowPhase.Offered) return effects;           // asked already (on the "move")
                effects.Add(new Notice(MoveNotice.CodeArrived, Host));
                if (Phase == FollowPhase.Waiting) Phase = FollowPhase.Joined;
                return effects;
            case PartyMessageType.Stay:
                if (_code != null) return new();
                var accepted = _acceptedAt >= 0 && (Kind == FollowKind.Member || _movingTold);
                if (Phase == FollowPhase.Asked)
                {
                    Phase = FollowPhase.Stayed;  // the host's move ended before this member answered
                    return new() { new CancelInGame(AskId), new Notice(MoveNotice.HostMoveFailed, Host) };
                }
                if (Phase == FollowPhase.Offered)
                {
                    Phase = FollowPhase.Stayed;  // asked to join a move that failed: the question goes, it keeps playing
                    return new() { new CancelInGame(OfferId), new Notice(MoveNotice.HostMoveFailed, Host) };
                }
                return Stop(accepted ? MoveNotice.HostMoveFailed : MoveNotice.HostStaying);
            default:
                return new();
        }
    }

    /// <summary>The game plays alone and the host said yes (its "move" or its code): the player is asked in game whether to
    /// join now (YES first: this guest asked for it). Its yes closes the game cleanly and restarts it into the join.</summary>
    private List<MoveEffect> Offer(long now, List<MoveEffect> effects)
    {
        Phase = FollowPhase.Offered;
        _offers++;
        _offerAgainAt = -1;
        effects.Insert(0, new AskInGame(OfferId, "moved", Host, Install: !_vpnInstalled));
        return effects;
    }

    /// <summary>The restarted game missed a code that came just after its last look and plays alone: the same question.</summary>
    private List<MoveEffect> Rejoin(long now, List<MoveEffect> effects) => Offer(now, effects);

    public List<MoveEffect> Tick(long now)
    {
        if (Done || Phase == FollowPhase.Asked) return new();
        if (Phase == FollowPhase.Offered)
        {
            if (_offerAgainAt >= 0 && now >= _offerAgainAt)
            {
                _offerAgainAt = -1;
                _offers++;
                return new() { new AskInGame(OfferId, "moved", Host, Install: !_vpnInstalled) };
            }
            if (_code != null || _acceptedAt < 0 || now - _acceptedAt < CodeWaitMs) return new();
        }
        else if (_stayed) return new();
        if (Kind == FollowKind.Guest && _acceptedAt < 0)
        {
            if (now - _postedAt >= (Phase == FollowPhase.Alone ? AloneRepostMs : RepostMs))
            {
                _postedAt = now;
                Posts++;
                return new() { new PostToHost(ToHostType.Join, Ref) };
            }
            return new();
        }
        // a guest counts from the host's yes (it may have played alone long before it), a member from its own yes
        var since = Kind == FollowKind.Guest ? _acceptedAt : _yesAt >= 0 ? _yesAt : _start;
        if (_code == null && now - since >= CodeWaitMs)
        {
            if (Phase == FollowPhase.Offered)
            {
                Phase = FollowPhase.Failed;  // asked to join, the code never came: the question goes, it keeps playing
                return new() { new CancelInGame(OfferId), new Notice(MoveNotice.MoveTimedOut, Host) };
            }
            return Stop(MoveNotice.MoveTimedOut, failed: true);
        }
        return new();
    }

    /// <summary>The move is off: the message, and the game plays alone (never quit for it).</summary>
    private List<MoveEffect> Stop(MoveNotice notice, bool failed = false)
    {
        _stayed = true;
        _endPhase = failed ? FollowPhase.Failed : FollowPhase.Stayed;
        var effects = new List<MoveEffect> { new Notice(notice, Host) };
        switch (Phase)
        {
            case FollowPhase.Waiting:
                effects.Add(new PlayAlone());  // the title goes on as its CANCEL
                Phase = _endPhase;
                break;
            case FollowPhase.Closing or FollowPhase.Vpn or FollowPhase.Starting:
                effects.Add(new PlayAlone());  // the game closed for the move comes back to play alone
                break;
            default:
                Phase = _endPhase;  // playing alone already: it keeps playing
                break;
        }
        return effects;
    }
}

public enum HostPhase { Idle, Asked, Members, Closing, Vpn, Starting, Hosting, Done, Failed }

/// <summary>
/// The host's side of a move (friends.md F steps 5-7): join requests are taken at most 5 a minute per party, only from a guest
/// the host's game was handed a code of lately (the caller's <c>seen</c>; friends-review S2), and bundled into one in-game
/// question at most every 30 s; while it is open, new requests join it. The question is not a dialog mid-fight: the game
/// shows a banner and the host opens it from the System menu (engine ParkedAsk). NO -> "stay" (Keep playing) to the bundled
/// guests, each of them muted for <see cref="MuteMs"/> and no new question for <see cref="QuietMs"/> (requests meanwhile wait
/// in the bundle); the question closed, or 5 minutes unanswered -> "stay" without the mute. YES -> the network is marked
/// (not while members are in over the Internet: it works here; friends-review T5), each waiting guest hears "move",
/// each member gets a host-signed "move" (and is asked in its own game); when every member answered or after 15 s the game
/// closes cleanly, the VPN connects (installed first when missing), the game hosts on the VPN route and loads the same save.
/// Once the status shows hosting with a tunnel code, 3 s later the code goes (host-signed) to every waiting guest and every
/// member that said yes, again every 30 s for 10 minutes (the mailbox keeps nothing for long); requests during the move get
/// "move" and then the code. Three minutes after the code went out the host is told who did not follow. A failed VPN ->
/// the final message here and "stay" to everyone waiting.
/// </summary>
public sealed class HostMoveFlow
{
    public const long AskEveryMs = 30_000, RequestWindowMs = 60_000, AskLifeMs = 5 * 60_000, MemberWaitMs = 15_000,
        CodeDelayMs = 3_000, RepostMs = 30_000, ServeMs = 10 * 60_000, FollowReportMs = 3 * 60_000;
    public const int MaxRequestsPerWindow = 5;
    /// <summary>After the host's NO: the guests it answered are not heard for this long, and no new question comes for
    /// <see cref="QuietMs"/> (friends-review S2).</summary>
    public static long MuteMs { get; set; } = 15 * 60_000;
    /// <summary>The party's quiet after a NO (a setting for the end-to-end test).</summary>
    public static long QuietMs { get; set; } = 10 * 60_000;

    private sealed record Requester(byte[] Ref, string Name, byte[] Tag, byte[] JoinPub);
    private sealed record Member(byte[] Tag, byte[] JoinPub);

    private readonly Func<string> _newAskId;
    private readonly Func<byte[]> _newMoveId;
    private readonly bool _vpnInstalled;
    private readonly string _ownName;
    private readonly Queue<long> _window = new();
    private readonly HashSet<string> _seenRefs = new(StringComparer.Ordinal);
    private readonly List<Requester> _bundle = new(), _moving = new();
    private readonly Dictionary<string, Member> _members = new(StringComparer.Ordinal);
    private readonly Dictionary<string, (bool Follow, string Name)> _answers = new(StringComparer.Ordinal);
    private readonly Dictionary<string, long> _muted = new(StringComparer.Ordinal);
    private string _askId = "";
    private long _lastAsk = long.MinValue / 2, _askedAt, _membersAt, _codeAt, _codePostedAt = long.MinValue / 2, _quietUntil = long.MinValue / 2;
    private bool _reported;
    private string? _code;

    public HostPhase Phase { get; private set; } = HostPhase.Idle;
    public byte[] MoveId { get; private set; } = Array.Empty<byte>();
    public string AskId => _askId;
    /// <summary>Past the question: the move is under way (the mailbox must stay alive until it ends).</summary>
    public bool Moving => Phase is HostPhase.Members or HostPhase.Closing or HostPhase.Vpn or HostPhase.Starting or HostPhase.Hosting;
    public bool Ended => Phase is HostPhase.Done or HostPhase.Failed;
    public int Waiting => _bundle.Count;

    public HostMoveFlow(string ownName, bool vpnInstalled, Func<string>? newAskId = null, Func<byte[]>? newMoveId = null)
    {
        _ownName = NameRules.Clean(ownName);
        _vpnInstalled = vpnInstalled;
        _newAskId = newAskId ?? AskIds.New;
        _newMoveId = newMoveId ?? (() => System.Security.Cryptography.RandomNumberGenerator.GetBytes(16));
    }

    /// <summary>The question's "who": the first name, "+n" for the others bundled with it.</summary>
    public static string WhoText(IReadOnlyList<string> names)
    {
        if (names.Count == 0) return NameRules.Fallback;
        if (names.Count == 1) return NameRules.Clean(names[0]);
        var suffix = " +" + (names.Count - 1);
        return NameRules.Clean(NameRules.Clean(names[0], NameRules.MaxNameElements - suffix.Length, NameRules.Fallback) + suffix);
    }

    /// <summary>A guest's join request (or a member's report of another it can't reach, type Lost: Name = that member).
    /// Dropped: a guest the host's game was not handed a code of lately (<paramref name="seen"/> false), a muted guest, over
    /// the rate (5 a minute) or a reference seen before.</summary>
    public List<MoveEffect> Request(ToHostMessage m, long now, bool seen = true)
    {
        if (m.Type is not (ToHostType.Join or ToHostType.Lost) || Ended || !seen || _seenRefs.Contains(m.RefKey)) return new();
        if (_muted.TryGetValue(m.TagKey, out var until))
        {
            if (now < until) return new();
            _muted.Remove(m.TagKey);
        }
        while (_window.Count > 0 && _window.Peek() <= now - RequestWindowMs) _window.Dequeue();
        if (_window.Count >= MaxRequestsPerWindow) return new();
        _window.Enqueue(now);
        _seenRefs.Add(m.RefKey);
        var requester = new Requester(m.Ref, m.Name, m.Tag, m.JoinPub);
        switch (Phase)
        {
            case HostPhase.Idle:
                _bundle.Add(requester);
                return CanAsk(now) ? Ask(now) : new();
            case HostPhase.Asked:
                _bundle.Add(requester);
                return new();
            default:
                _moving.Add(requester);
                var effects = new List<MoveEffect> { new SendParty(m.Tag, m.JoinPub, new PartyMessage(PartyMessageType.Move, m.Ref, _ownName)) };
                if (_code != null && now >= _codeAt) effects.Add(CodeFor(requester.Tag, requester.JoinPub, requester.Ref));
                return effects;
        }
    }

    /// <summary>A muted guest (after the host's NO), for the tests and the log.</summary>
    public bool Muted(byte[] tag, long now) => _muted.TryGetValue(B64u.Encode(tag), out var until) && now < until;

    private bool CanAsk(long now) => now - _lastAsk >= AskEveryMs && now >= _quietUntil;

    private List<MoveEffect> Ask(long now)
    {
        _askId = _newAskId();
        Phase = HostPhase.Asked;
        _askedAt = _lastAsk = now;
        return new() { new AskInGame(_askId, "move_host", WhoText(_bundle.Select(r => r.Name).ToList()), Install: !_vpnInstalled) };
    }

    /// <summary>The host's answer in game. <paramref name="members"/>: the party's members now (tag, J), asked on YES.
    /// <paramref name="internetMembersIn"/>: members play in the host's world over the Internet right now (the network works
    /// for direct joins: not marked).</summary>
    public List<MoveEffect> Answer(string askId, string answer, IEnumerable<(byte[] Tag, byte[] JoinPub)> members, long now,
        bool internetMembersIn = false)
    {
        if (Phase != HostPhase.Asked || askId != _askId) return new();
        if (answer != "yes") return Decline(now, mute: answer == "no");
        Phase = HostPhase.Members;
        _membersAt = now;
        MoveId = _newMoveId();
        var effects = new List<MoveEffect>();
        if (!internetMembersIn) effects.Add(new NoteFailedJoin(false));
        foreach (var r in _bundle)
        {
            _moving.Add(r);
            effects.Add(new SendParty(r.Tag, r.JoinPub, new PartyMessage(PartyMessageType.Move, r.Ref, _ownName)));
        }
        _bundle.Clear();
        var requesterTags = _moving.Select(r => B64u.Encode(r.Tag)).ToHashSet(StringComparer.Ordinal);
        foreach (var (tag, joinPub) in members)
        {
            var key = B64u.Encode(tag);
            if (requesterTags.Contains(key) || _members.ContainsKey(key)) continue;
            _members[key] = new Member(tag, joinPub);
            effects.Add(new SendParty(tag, joinPub, new PartyMessage(PartyMessageType.Move, MoveId, _ownName)));
        }
        effects.Add(new Notice(MoveNotice.HostMoving, Count: _members.Count));
        if (_members.Count == 0)
        {
            Phase = HostPhase.Closing;
            effects.Add(new CloseGame());
        }
        return effects;
    }

    private List<MoveEffect> Decline(long now, bool mute)
    {
        var effects = _bundle.Select(r => (MoveEffect)new SendParty(r.Tag, r.JoinPub, new PartyMessage(PartyMessageType.Stay, r.Ref))).ToList();
        if (mute)
        {
            foreach (var r in _bundle) _muted[B64u.Encode(r.Tag)] = now + MuteMs;
            _quietUntil = now + QuietMs;
            if (_muted.Count > 256)
                foreach (var old in _muted.Where(e => e.Value <= now).Select(e => e.Key).ToList()) _muted.Remove(old);
        }
        _bundle.Clear();
        Phase = HostPhase.Idle;
        return effects;
    }

    /// <summary>A member's answer to the move (kind 10 follow / stay). Only members asked, only for this move.</summary>
    public List<MoveEffect> MemberAnswer(ToHostMessage m, long now)
    {
        if (m.Type is ToHostType.Join or ToHostType.Lost || !Moving || !m.Ref.AsSpan().SequenceEqual(MoveId) || !_members.TryGetValue(m.TagKey, out var member) ||
            _answers.ContainsKey(m.TagKey))
            return new();
        var follow = m.Type == ToHostType.Follow;
        _answers[m.TagKey] = (follow, m.Name);
        var effects = new List<MoveEffect>();
        if (follow && _code != null && now >= _codeAt) effects.Add(CodeFor(member.Tag, member.JoinPub, MoveId));
        if (Phase == HostPhase.Members && _answers.Count >= _members.Count)
        {
            Phase = HostPhase.Closing;
            effects.Add(new CloseGame());
        }
        return effects;
    }

    public List<MoveEffect> GameClosed(long now)
    {
        if (Phase != HostPhase.Closing) return new();
        Phase = HostPhase.Vpn;
        return new() { new ConnectVpn() };
    }

    public List<MoveEffect> VpnDone(bool ok, string why, long now)
    {
        if (Phase != HostPhase.Vpn) return new();
        if (!ok) return Fail(new Notice(MoveNotice.VpnFailed, "", why));
        Phase = HostPhase.Starting;
        return new() { new StartHostGame() };
    }

    /// <summary>The host's game did not start again (the launcher said why): everyone waiting is let go.</summary>
    public List<MoveEffect> HostStartFailed(long now) => Phase == HostPhase.Starting ? Fail(null) : new();

    private List<MoveEffect> Fail(Notice? notice)
    {
        Phase = HostPhase.Failed;
        var effects = new List<MoveEffect>();
        if (notice != null) effects.Add(notice);
        foreach (var r in _moving) effects.Add(new SendParty(r.Tag, r.JoinPub, new PartyMessage(PartyMessageType.Stay, r.Ref)));
        foreach (var (key, member) in _members)
            if (!_answers.TryGetValue(key, out var a) || a.Follow)
                effects.Add(new SendParty(member.Tag, member.JoinPub, new PartyMessage(PartyMessageType.Stay, MoveId)));
        return effects;
    }

    /// <summary>The game hosts again: <paramref name="tunnelCode"/> is its checked VPN code (null: not on the tunnel yet).</summary>
    public List<MoveEffect> Hosting(string? tunnelCode, long now)
    {
        if (Phase != HostPhase.Starting || tunnelCode == null) return new();
        Phase = HostPhase.Hosting;
        _code = tunnelCode;
        _codeAt = now + CodeDelayMs;
        return new();
    }

    private SendParty CodeFor(byte[] tag, byte[] joinPub, byte[] reference) =>
        new(tag, joinPub, new PartyMessage(PartyMessageType.Code, reference, Code: _code!));

    public List<MoveEffect> Tick(long now)
    {
        switch (Phase)
        {
            case HostPhase.Idle when _bundle.Count > 0 && CanAsk(now):
                return Ask(now);
            case HostPhase.Asked when now - _askedAt >= AskLifeMs:
                var effects = new List<MoveEffect> { new CancelInGame(_askId) };
                effects.AddRange(Decline(now, mute: false));
                return effects;
            case HostPhase.Members when now - _membersAt >= MemberWaitMs:
                Phase = HostPhase.Closing;
                return new() { new CloseGame() };
            case HostPhase.Hosting:
                return Serve(now);
            default:
                return new();
        }
    }

    private List<MoveEffect> Serve(long now)
    {
        var effects = new List<MoveEffect>();
        if (now < _codeAt) return effects;
        if (now - _codeAt > ServeMs)
        {
            Phase = HostPhase.Done;
            return effects;
        }
        if (now - _codePostedAt >= RepostMs)
        {
            _codePostedAt = now;
            foreach (var r in _moving) effects.Add(CodeFor(r.Tag, r.JoinPub, r.Ref));
            foreach (var (key, member) in _members)
                if (_answers.TryGetValue(key, out var a) && a.Follow) effects.Add(CodeFor(member.Tag, member.JoinPub, MoveId));
        }
        if (!_reported && now - _codeAt >= FollowReportMs)
        {
            _reported = true;
            var stayed = _answers.Values.Where(a => !a.Follow).Select(a => a.Name).ToList();
            var silent = _members.Keys.Count(k => !_answers.ContainsKey(k));
            if (stayed.Count > 0 || silent > 0) effects.Add(new Notice(MoveNotice.NotFollowed, string.Join(", ", stayed), Count: silent));
        }
        return effects;
    }
}

public enum ComePhase { Asked, Closing, Done }

/// <summary>A member's side of "come along" (friends.md D): its host joins another party and brings its guests. A verified
/// come-along -> the question in game; yes -> the game closes cleanly, then the join of the new party through the friends
/// join path (its Nocturne / world set up, the VPN when the party is on it); no -> nothing.</summary>
public sealed class ComeAlongFlow
{
    public PartyMessage Message { get; }
    public string AskId { get; }
    public ComePhase Phase { get; private set; } = ComePhase.Asked;

    private ComeAlongFlow(PartyMessage message, string askId)
    {
        Message = message;
        AskId = askId;
    }

    public static ComeAlongFlow Start(PartyMessage m, string askId, bool vpnInstalled, out List<MoveEffect> effects)
    {
        if (m.Type != PartyMessageType.ComeAlong || m.Party == null) throw new ArgumentException("not a come-along");
        effects = new() { new AskInGame(askId, "come_along", m.Host, m.Target, Install: m.Party.Route == PartyRoute.Vpn && !vpnInstalled) };
        return new ComeAlongFlow(m, askId);
    }

    public List<MoveEffect> Answer(string answer, long now)
    {
        if (Phase != ComePhase.Asked) return new();
        if (answer != "yes")
        {
            Phase = ComePhase.Done;
            return new();
        }
        Phase = ComePhase.Closing;
        return new() { new CloseGame() };
    }

    public List<MoveEffect> GameClosed(long now)
    {
        if (Phase != ComePhase.Closing) return new();
        Phase = ComePhase.Done;
        return new() { new JoinParty(Message.Target, Message.Party!, Message.TargetKey) };
    }
}

/// <summary>The host's side of "come along": which members get the new party's code (as many as it has free seats: its max
/// minus its players minus this host) and which are told there is no room.</summary>
public static class ComeAlongPlan
{
    public static int FreeSeats(FriendStatus party) =>
        party.Max <= 0 ? int.MaxValue : Math.Max(0, party.Max - Math.Max(1, party.Players) - 1);

    public static (List<T> Come, List<T> NoRoom) Split<T>(IReadOnlyList<T> members, FriendStatus party)
    {
        var free = FreeSeats(party);
        var come = members.Take(Math.Min(free, members.Count)).ToList();
        return (come, members.Skip(come.Count).ToList());
    }

    /// <summary>The friends column's Join (or the launcher's invite pop-up) while this player hosts: the guests its mailbox can
    /// reach are asked to come along first, as for an invite taken in game. Not when the player already said yes in game (that
    /// path brought them, InviteRouting.OnInvite), not without guests and not without the online service.</summary>
    public static bool BringOnJoin(string? role, int reachableGuests, bool confirmedInGame, bool movesOn) =>
        role == "host" && reachableGuests > 0 && !confirmedInGame && movesOn;

    /// <summary>A join that closes this player's own party game while the character is in the world (YES in game to an
    /// invite, the column's Join, come along): the restarted game continues that character by itself once the link is up,
    /// as the move to the VPN does (the user, 11 Dec: the invited host joined but stayed on the title). Null (the title, as a
    /// join from a closed game: the player picks the character) when no party game runs, or it is on its own title.</summary>
    public static Dictionary<string, string>? ContinueAfterJoin(SeamlessSession.Status? status) =>
        ContinueAfterJoin(status?.role, CharacterLoaded(status));

    /// <summary>This player's character is loaded: its own member row is in the host's world, or names an area. The row's
    /// in_world alone is not it: for a guest it means "in the host's world", so a guest who waits in its own world for the
    /// summons reads false there (the user's two-launcher test, 11 Dec); at the title a row has no area.</summary>
    public static bool CharacterLoaded(SeamlessSession.Status? status) =>
        status?.members?.Any(m => m.local && (m.in_world || m.area.Length > 0)) == true;

    public static Dictionary<string, string>? ContinueAfterJoin(string? role, bool characterInWorld) =>
        role is "host" or "guest" && characterInWorld ? new() { ["BB_PARTY_AUTOCONTINUE"] = "1" } : null;

    /// <param name="targetKey">The target host's key id (this host's friend), sent along so each member's join pins it (review S4).</param>
    public static List<MoveEffect> Effects(IReadOnlyList<(byte[] Tag, byte[] JoinPub)> members, string ownName, string targetName, FriendStatus party,
        Func<byte[]> newRef, byte[]? targetKey = null)
    {
        var (come, noRoom) = Split(members, party);
        var effects = new List<MoveEffect>();
        foreach (var (tag, joinPub) in come)
            effects.Add(new SendParty(tag, joinPub, new PartyMessage(PartyMessageType.ComeAlong, newRef(), ownName, Target: targetName, Party: party,
                TargetKey: targetKey)));
        foreach (var (tag, joinPub) in noRoom)
            effects.Add(new SendParty(tag, joinPub, new PartyMessage(PartyMessageType.NoRoom, newRef(), ownName, Target: targetName)));
        effects.Add(new Notice(MoveNotice.BroughtGuests, targetName, noRoom.Count.ToString(), come.Count));
        return effects;
    }
}

/// <summary>F2 rows 7 and 8 on the guest's side: what a failed join ends in when it is not the VPN question.</summary>
public static class JoinFailure
{
    public const long HelloLifeMs = 300_000, NoHelloAfterMs = 35_000;

    /// <summary>A move can be asked for only while the host's hello is live (its launcher is there and hosting); otherwise
    /// row 7: "&lt;host&gt; isn't hosting right now".</summary>
    public static bool CanMove(long? helloT, long nowMs) => helloT is { } t && nowMs - t <= HelloLifeMs && t - nowMs <= 120_000;

    /// <summary>friends-review T1: what the launcher tells the guest's title (party_command.json "online_host") about this
    /// join's host: live while its hello is live and the session has not seen another host, so the title's login dialog
    /// may offer the Nightwatch VPN; otherwise it says the host isn't hosting.</summary>
    public static bool HostLive(long? helloT, bool hostMismatch, long nowMs) => !hostMismatch && CanMove(helloT, nowMs);

    /// <summary>Row 7, before any question: the game has been connecting for 35 s and no hello was ever seen.</summary>
    public static bool NotHosting(long? joiningSinceMs, bool helloSeen, long nowMs) =>
        !helloSeen && joiningSinceMs is { } since && nowMs - since >= NoHelloAfterMs;

    /// <summary>Row 8: the game refused the join (state "error" before the link was up): its reason, shown as text only (capped,
    /// control characters dropped). Null for anything else; a lost link after being in is not a refusal.</summary>
    public static string? Refusal(string? role, string? state, string? detail, bool wasInParty)
    {
        if (role != "guest" || state != "error" || wasInParty) return null;
        var text = new string((detail ?? "").Where(c => !char.IsControl(c)).Take(200).ToArray()).Trim();
        return text;
    }
}

/// <summary>What the launcher does with a connection signal of the guest's game (F2 rows 9 / 10 / 11, engine online_signals.cpp).</summary>
public enum SignalAction { None, GuestMove, ReportToHost }

/// <summary>
/// F2 rows 9 / 10 / 11 on the guest's side. The game asks the player itself (row 9 "no_traffic": the link is up but none of
/// the game's data gets through; row 11 "drops": the connection keeps dropping after a working session); YES posts the same
/// join request to the host as the title's "unreachable" YES, but the game keeps playing until the host's yes
/// (<see cref="FollowFlow.InWorld"/>, friends-review T6). Row 10 "peer_lost" (a guest in the host's
/// world with this one is heard on no path) asks nobody here: the host is asked to move the party and every member, this one
/// included, is asked by the host's move (the request goes out under this member's own join key, so the host's "move" for
/// it reaches the member session that is listening). Only during a join run, once per run, and never while a move runs.
/// </summary>
public static class GameSignals
{
    public const string NoTraffic = "no_traffic", Drops = "drops", PeerLost = "peer_lost";

    public static SignalAction Action(GameRequest r, bool joinRun, bool moveRunning, bool reportedThisRun)
    {
        if (!joinRun || moveRunning) return SignalAction.None;
        if (r.Type == "answer" && r.Kind is NoTraffic or Drops) return r.Answer == "yes" ? SignalAction.GuestMove : SignalAction.None;
        if (r.Type == "signal" && r.Kind == PeerLost && !reportedThisRun) return SignalAction.ReportToHost;
        return SignalAction.None;
    }
}

/// <summary>The extra variables of a game start for the online help (friends.md F, engine online_ask.cpp): a join with an
/// Internet party code while the move can run (online features on, a launcher that can move) lets the title answer the
/// login wait: the Nightwatch VPN question only once the launcher has told the game the host is live (party_command.json
/// "online_host", PartyMoves; friends-review T1), "&lt;host&gt; isn't hosting right now" otherwise.</summary>
public static class MoveEnv
{
    /// <summary>The host's name for the next join's question (a friend's name; empty: the game says "the host").</summary>
    public static string PendingHostName { get; set; } = "";

    /// <summary>The variables for a game start now (SeamlessSettings.Apply): only while the launcher's service can move a party.
    /// Takes <see cref="PendingHostName"/> (one start).</summary>
    public static Dictionary<string, string> ForStart(string? code)
    {
        var service = OnlineService.Current;
        var name = PendingHostName;
        PendingHostName = "";
        return Join(service?.Moves != null, code, name, service?.MoveActions?.VpnInstalled ?? true, service?.Options.AllowLoopback ?? false, AskIds.New());
    }

    public static Dictionary<string, string> Join(bool movesOn, string? code, string hostName, bool vpnInstalled, bool allowLoopback, string joinId)
    {
        var env = new Dictionary<string, string>();
        if (!movesOn || !PartyCommandWriter.ValidAskId(joinId) || !CodePolicy.InternetParty(GuestCodes.DecodeParty(code), allowLoopback)) return env;
        env["BB_ONLINE_HELP"] = "1";
        env["BB_ONLINE_JOIN_ID"] = joinId;
        var name = hostName.Length > 0 ? NameRules.Clean(hostName) : "";
        if (name.Length > 0) env["BB_ONLINE_HOST_NAME"] = name;
        if (!vpnInstalled) env["BB_ONLINE_VPN_MISSING"] = "1";
        return env;
    }

    /// <summary>A moved guest's or member's restart: no code in the environment, the code file instead, waited for
    /// <paramref name="waitS"/> seconds on the title (FollowFlow.CodeWaitS: 60 while the host has not answered, 600 after its
    /// yes), with the title's login waiting for the link meanwhile and Continue pressed once it is up; a wait that ends without a code plays alone and answers
    /// <paramref name="aloneId"/> (engine code_wait_alone). No title question (this join is on the VPN already).</summary>
    public static Dictionary<string, string> Restart(string codeFile, string aloneId, int waitS)
    {
        if (!PartyCommandWriter.ValidAskId(aloneId)) throw new ArgumentException("not an ask id");
        waitS = Math.Clamp(waitS, 1, 600);
        return new()
        {
            ["BB_PARTY_CODE"] = "",
            ["BB_PARTY_CODE_FILE"] = codeFile,
            ["BB_PARTY_CODE_WAIT"] = waitS.ToString(System.Globalization.CultureInfo.InvariantCulture),
            ["BB_PARTY_CODE_ALONE"] = aloneId,
            ["BB_PARTY_LOGIN_WAIT"] = Math.Min(600, waitS + 30).ToString(System.Globalization.CultureInfo.InvariantCulture),
            ["BB_PARTY_AUTOCONTINUE"] = "1",  // Continue once the link is up: the join needs no input (not while playing alone)
            ["BB_ONLINE_HELP"] = "0",
        };
    }

    /// <summary>The code file's "stop waiting, play alone" text (party_runtime.cpp guest_code).</summary>
    public const string AloneFileText = "alone\n";

    /// <summary>The host's restart on the VPN route: Continue loads the same save.</summary>
    public static Dictionary<string, string> HostRestart() => new() { ["BB_PARTY_AUTOCONTINUE"] = "1" };

    /// <summary>The code file's text (party_runtime.cpp guest_code reads "internet=" first).</summary>
    public static string CodeFileText(string code) => "internet=" + code + "\n";
}

/// <summary>
/// The per-network "a join failed here without the VPN" mark (friends.md E / F, friends-review T5): it asks the VPN question at
/// Host and keeps the host's lobby row off the Internet list. It lasts <see cref="Life"/> from the failure, and goes as soon as
/// a direct join works on that network: a guest whose join with an Internet code reached the host's party, or a host over
/// the Internet (its reach checked, so not a LAN / VPN host) with a member in its world. A host's YES to a move does not set
/// it while members play in its world (<see cref="MembersIn"/>): the network works for them.
/// </summary>
public static class NetworkMark
{
    public static readonly TimeSpan Life = TimeSpan.FromDays(7);

    public static bool Active(bool failedJoin, DateTime? failedAt, DateTime now) =>
        failedJoin && failedAt is { } at && now - at <= Life && at - now <= TimeSpan.FromDays(1);

    /// <summary>Members other than this player connected and in the host's world.</summary>
    public static int MembersIn(SeamlessSession.Status? status) =>
        status?.members?.Count(m => m is { connected: true, in_world: true, local: false }) ?? 0;

    public static bool GuestDirectWorked(string? role, string? state, bool internetCode) => internetCode && PartyStates.InParty(role, state);

    public static bool HostDirectWorked(SeamlessSession.Status? status) =>
        status is { role: "host" } && PartyStates.Hosting(status.role, status.state) && status.reach is { Length: > 0 } && MembersIn(status) > 0;
}

/// <summary>The network mark from a guest's side (friends.md F: a guest marks its own network only when it failed with two or
/// more hosts; one host's failure is that host's network). Hosts are kept as salted hashes, at most 8, for 30 days.</summary>
public static class FailedHosts
{
    public const int Keep = 8, MarkFrom = 2;
    public static readonly TimeSpan Life = TimeSpan.FromDays(30);

    /// <summary>Adds <paramref name="host"/> (a salted hash) and returns the hosts still remembered, newest last.</summary>
    public static Dictionary<string, DateTime> Add(IReadOnlyDictionary<string, DateTime>? old, string host, DateTime now)
    {
        var kept = (old ?? new Dictionary<string, DateTime>()).Where(e => now - e.Value <= Life && e.Key != host)
            .OrderBy(e => e.Value).ToList();
        kept.Add(new(host, now));
        return kept.Skip(Math.Max(0, kept.Count - Keep)).ToDictionary(e => e.Key, e => e.Value);
    }

    public static bool ShouldMark(IReadOnlyDictionary<string, DateTime> hosts) => hosts.Count >= MarkFrom;
}
