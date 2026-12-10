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

/// <summary>The game starts again as a guest that waits for its code file (BB_PARTY_CODE_FILE, BB_PARTY_CODE_WAIT=600).</summary>
public sealed record StartGuestGame : MoveEffect;

/// <summary>The game starts hosting on the VPN route (the Nightwatch Online host mode) and loads the same save.</summary>
public sealed record StartHostGame : MoveEffect;

/// <summary>The checked VPN code goes into the waiting game's code file.</summary>
public sealed record WriteCodeFile(string Code) : MoveEffect;

/// <summary>A game started for the move that waits for a code which will not come: it quits.</summary>
public sealed record QuitWaitingGame : MoveEffect;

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
public sealed record JoinParty(string HostName, FriendStatus Party) : MoveEffect;

public enum MoveNotice
{
    /// <summary>The host answered Keep playing, or nobody answered in 5 minutes.</summary>
    HostStaying,
    /// <summary>F2 row 7: no live hello for the party (not hosting, or its online features are off).</summary>
    HostNotHosting,
    /// <summary>F2 row 8: the game refused the join (password, full, mismatch); Detail = the game's reason.</summary>
    Refused,
    /// <summary>F2 row 13: the Nightwatch VPN itself failed (install declined / failed, enrollment, blocked, server down).</summary>
    VpnFailed,
    /// <summary>The host said yes: the party is moving (shown to a waiting guest).</summary>
    Moving,
    /// <summary>The host's VPN code arrived and went to the game.</summary>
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

public enum FollowPhase { Asked, Closing, Vpn, Starting, Waiting, Joined, Stayed, Failed }

/// <summary>
/// One player following the party to the Nightwatch VPN (friends.md F steps 4 and 7, "Ends the steps leave open"):
/// <list type="number">
/// <item>Guest: the title's "yes" -> the join request is posted (again every 20 s until the host answers), the host this join
/// failed with is noted for the network mark, the game closes cleanly. Member: a verified move -> the question in game;
/// yes -> "follow" to the host and the game closes; no (or closed) -> "stay" to the host, and it stays.</item>
/// <item>Game closed -> the VPN (installed first when missing). Failed -> the final message (F2 row 13).</item>
/// <item>VPN up -> the game starts again and waits for its code file (600 s).</item>
/// <item>The host's code (verified, in the tunnel /22) -> the code file, whenever it comes (also before the game is up).</item>
/// <item>"stay" before the host said yes, or 5 minutes without an answer -> "&lt;host&gt; is staying on this connection"; "stay"
/// after the host said yes = its move failed. Either way a game waiting for the code quits. A host that said yes but sends no
/// code within the game's wait -> timed out.</item>
/// </list>
/// </summary>
public sealed class FollowFlow
{
    public const long NoAnswerMs = 5 * 60_000, CodeWaitMs = 600_000 + 30_000, RepostMs = 20_000;

    private readonly bool _vpnInstalled;
    private readonly long _start;
    private long _postedAt, _acceptedAt = -1, _yesAt = -1;
    private bool _gameUp, _movingTold;
    private string? _code;

    public FollowKind Kind { get; }
    public byte[] Ref { get; }
    public string RefKey => B64u.Encode(Ref);
    public string Host { get; }
    public string AskId { get; }
    public FollowPhase Phase { get; private set; }
    public bool Done => Phase is FollowPhase.Joined or FollowPhase.Stayed or FollowPhase.Failed;
    public bool Accepted => _acceptedAt >= 0;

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
        var flow = new FollowFlow(FollowKind.Guest, requestId, host, "", vpnInstalled, now, FollowPhase.Closing) { _postedAt = now, _yesAt = now };
        effects = new List<MoveEffect> { new PostToHost(ToHostType.Join, requestId), new NoteFailedJoin(true), new CloseGame() };
        return flow;
    }

    /// <summary>A member that got a verified "move" from its host.</summary>
    public static FollowFlow Member(byte[] moveId, string host, string askId, bool vpnInstalled, long now, out List<MoveEffect> effects)
    {
        var flow = new FollowFlow(FollowKind.Member, moveId, host, askId, vpnInstalled, now, FollowPhase.Asked) { _acceptedAt = now };
        effects = new List<MoveEffect> { new AskInGame(askId, "move_member", flow.Host, Install: !vpnInstalled) };
        return flow;
    }

    /// <summary>The member's answer in game ("yes" / "no" / "closed").</summary>
    public List<MoveEffect> Answer(string answer, long now)
    {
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
        Phase = FollowPhase.Vpn;
        return new() { new ConnectVpn() };
    }

    public List<MoveEffect> VpnDone(bool ok, string why, long now)
    {
        if (Phase != FollowPhase.Vpn) return new();
        if (!ok)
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
        Phase = _code != null ? FollowPhase.Joined : FollowPhase.Waiting;
        return new();
    }

    /// <summary>A verified message from the host for this flow's reference.</summary>
    public List<MoveEffect> FromHost(PartyMessage m, long now)
    {
        if (Done || !m.Ref.AsSpan().SequenceEqual(Ref)) return new();
        switch (m.Type)
        {
            case PartyMessageType.Move when Kind == FollowKind.Guest:
                if (_acceptedAt < 0) _acceptedAt = now;
                if (_movingTold) return new();
                _movingTold = true;
                return new() { new Notice(MoveNotice.Moving, Host) };
            case PartyMessageType.Code:
                if (Phase == FollowPhase.Asked || _code == m.Code) return new();
                _code = m.Code;
                if (Phase == FollowPhase.Waiting) Phase = FollowPhase.Joined;
                return new() { new WriteCodeFile(m.Code), new Notice(MoveNotice.CodeArrived, Host) };
            case PartyMessageType.Stay:
                if (_code != null) return new();
                var accepted = _acceptedAt >= 0 && (Kind == FollowKind.Member || _movingTold);
                if (Phase == FollowPhase.Asked)
                {
                    Phase = FollowPhase.Stayed;  // the host's move ended before this member answered
                    return new() { new CancelInGame(AskId), new Notice(MoveNotice.HostMoveFailed, Host) };
                }
                return Stop(accepted ? MoveNotice.HostMoveFailed : MoveNotice.HostStaying);
            default:
                return new();
        }
    }

    public List<MoveEffect> Tick(long now)
    {
        if (Done || Phase == FollowPhase.Asked) return new();
        if (Kind == FollowKind.Guest && _acceptedAt < 0)
        {
            if (now - _start >= NoAnswerMs) return Stop(MoveNotice.HostStaying);
            if (now - _postedAt >= RepostMs)
            {
                _postedAt = now;
                return new() { new PostToHost(ToHostType.Join, Ref) };
            }
            return new();
        }
        if (_code == null && now - (_yesAt >= 0 ? _yesAt : _start) >= CodeWaitMs) return Stop(MoveNotice.MoveTimedOut, failed: true);
        return new();
    }

    private List<MoveEffect> Stop(MoveNotice notice, bool failed = false)
    {
        Phase = failed ? FollowPhase.Failed : FollowPhase.Stayed;
        var effects = new List<MoveEffect> { new Notice(notice, Host) };
        if (_gameUp) effects.Add(new QuitWaitingGame());
        return effects;
    }
}

public enum HostPhase { Idle, Asked, Members, Closing, Vpn, Starting, Hosting, Done, Failed }

/// <summary>
/// The host's side of a move (friends.md F steps 5-7): join requests are taken at most 5 a minute per party and bundled into
/// one in-game question at most every 30 s; while it is open, new requests join it. NO (or the question closed, or 5 minutes
/// unanswered) -> "stay" (Keep playing) to the bundled guests. YES -> the network is marked, each waiting guest hears "move",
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
    private string _askId = "";
    private long _lastAsk = long.MinValue / 2, _askedAt, _membersAt, _codeAt, _codePostedAt = long.MinValue / 2;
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

    /// <summary>A guest's join request. Over the rate (5 a minute) or a reference seen before: dropped.</summary>
    public List<MoveEffect> Request(ToHostMessage m, long now)
    {
        if (m.Type != ToHostType.Join || Ended || _seenRefs.Contains(m.RefKey)) return new();
        while (_window.Count > 0 && _window.Peek() <= now - RequestWindowMs) _window.Dequeue();
        if (_window.Count >= MaxRequestsPerWindow) return new();
        _window.Enqueue(now);
        _seenRefs.Add(m.RefKey);
        var requester = new Requester(m.Ref, m.Name, m.Tag, m.JoinPub);
        switch (Phase)
        {
            case HostPhase.Idle:
                _bundle.Add(requester);
                return now - _lastAsk >= AskEveryMs ? Ask(now) : new();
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

    private List<MoveEffect> Ask(long now)
    {
        _askId = _newAskId();
        Phase = HostPhase.Asked;
        _askedAt = _lastAsk = now;
        return new() { new AskInGame(_askId, "move_host", WhoText(_bundle.Select(r => r.Name).ToList()), Install: !_vpnInstalled) };
    }

    /// <summary>The host's answer in game. <paramref name="members"/>: the party's members now (tag, J), asked on YES.</summary>
    public List<MoveEffect> Answer(string askId, string answer, IEnumerable<(byte[] Tag, byte[] JoinPub)> members, long now)
    {
        if (Phase != HostPhase.Asked || askId != _askId) return new();
        if (answer != "yes") return Decline();
        Phase = HostPhase.Members;
        _membersAt = now;
        MoveId = _newMoveId();
        var effects = new List<MoveEffect> { new NoteFailedJoin(false) };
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

    private List<MoveEffect> Decline()
    {
        var effects = _bundle.Select(r => (MoveEffect)new SendParty(r.Tag, r.JoinPub, new PartyMessage(PartyMessageType.Stay, r.Ref))).ToList();
        _bundle.Clear();
        Phase = HostPhase.Idle;
        return effects;
    }

    /// <summary>A member's answer to the move (kind 10 follow / stay). Only members asked, only for this move.</summary>
    public List<MoveEffect> MemberAnswer(ToHostMessage m, long now)
    {
        if (m.Type == ToHostType.Join || !Moving || !m.Ref.AsSpan().SequenceEqual(MoveId) || !_members.TryGetValue(m.TagKey, out var member) ||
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
            case HostPhase.Idle when _bundle.Count > 0 && now - _lastAsk >= AskEveryMs:
                return Ask(now);
            case HostPhase.Asked when now - _askedAt >= AskLifeMs:
                var effects = new List<MoveEffect> { new CancelInGame(_askId) };
                effects.AddRange(Decline());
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
        return new() { new JoinParty(Message.Target, Message.Party!) };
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

    public static List<MoveEffect> Effects(IReadOnlyList<(byte[] Tag, byte[] JoinPub)> members, string ownName, string targetName, FriendStatus party,
        Func<byte[]> newRef)
    {
        var (come, noRoom) = Split(members, party);
        var effects = new List<MoveEffect>();
        foreach (var (tag, joinPub) in come)
            effects.Add(new SendParty(tag, joinPub, new PartyMessage(PartyMessageType.ComeAlong, newRef(), ownName, Target: targetName, Party: party)));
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
/// the game's data gets through; row 11 "drops": the connection keeps dropping after a working session); YES is the title's
/// "unreachable" YES: the join request to the host, the guest follows the move. Row 10 "peer_lost" (a guest in the host's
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
/// Internet party code while the move can run (online features on, a launcher that can move) lets the title ask about the
/// Nightwatch VPN after the login wait.</summary>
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

    /// <summary>A moved guest's or member's restart: no code in the environment, the code file instead, a 10-minute wait, and
    /// no title question (this join is on the VPN already).</summary>
    public static Dictionary<string, string> Restart(string codeFile) => new()
    {
        ["BB_PARTY_CODE"] = "",
        ["BB_PARTY_CODE_FILE"] = codeFile,
        ["BB_PARTY_CODE_WAIT"] = "600",
        ["BB_ONLINE_HELP"] = "0",
    };

    /// <summary>The host's restart on the VPN route: Continue loads the same save.</summary>
    public static Dictionary<string, string> HostRestart() => new() { ["BB_PARTY_AUTOCONTINUE"] = "1" };

    /// <summary>The code file's text (party_runtime.cpp guest_code reads "internet=" first).</summary>
    public static string CodeFileText(string code) => "internet=" + code + "\n";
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
