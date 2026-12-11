using BloodborneLauncher.Core.Online.Friends;

namespace BloodborneLauncher.Core.Online.Move;

// The pure half of "come along" (friends.md D) and of a failed join's messages (F2 rows 7 and 8): state machines and rules
// that take events with the time and give back the effects to run. The I/O around them (PartyMoves) runs the effects and
// feeds their results back. Nothing here touches files, the network or the game.

/// <summary>Something a flow wants done.</summary>
public abstract record MoveEffect;

/// <summary>A YES / NO question in game (party_command.json "ask").</summary>
public sealed record AskInGame(string Id, string Kind, string Who, string Target = "", int Count = 0) : MoveEffect;

/// <summary>The game quits cleanly (party_command.json "quit"), then GameRunner's stop for what is left.</summary>
public sealed record CloseGame : MoveEffect;

/// <summary>A host-signed kind-4 message to one member.</summary>
public sealed record SendParty(byte[] Tag, byte[] JoinPub, PartyMessage Message) : MoveEffect;

/// <summary>A message to the player (texts: <see cref="MoveTexts"/>).</summary>
public sealed record Notice(MoveNotice Kind, string Name = "", string Detail = "", int Count = 0) : MoveEffect;

/// <summary>Join another party through the friends join path (come along).</summary>
/// <param name="HostKey">The party host's key id the join expects (come along's target_key; null: none known).</param>
public sealed record JoinParty(string HostName, FriendStatus Party, byte[]? HostKey = null) : MoveEffect;

public enum MoveNotice
{
    /// <summary>F2 row 7: no live hello for the party (not hosting, or its online features are off).</summary>
    HostNotHosting,
    /// <summary>F2 row 8: the game refused the join (password, full, mismatch); Detail = the game's reason.</summary>
    Refused,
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

public enum ComePhase { Asked, Closing, Done }

/// <summary>A member's side of "come along" (friends.md D): its host joins another party and brings its guests. A verified
/// come-along -> the question in game; yes -> the game closes cleanly, then the join of the new party through the friends
/// join path (its Nocturne / world set up); no -> nothing.</summary>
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

    public static ComeAlongFlow Start(PartyMessage m, string askId, out List<MoveEffect> effects)
    {
        if (m.Type != PartyMessageType.ComeAlong || m.Party == null) throw new ArgumentException("not a come-along");
        effects = new() { new AskInGame(askId, "come_along", m.Host, m.Target) };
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
    /// (the user, 11 Dec: the invited host joined but stayed on the title). Null (the title, as a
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

/// <summary>F2 rows 7 and 8 on the guest's side: what a failed join ends in.</summary>
public static class JoinFailure
{
    public const long HelloLifeMs = 300_000, NoHelloAfterMs = 35_000;

    /// <summary>The host's hello is live (its launcher is there and hosting); otherwise row 7: "&lt;host&gt; isn't hosting
    /// right now".</summary>
    public static bool HelloLive(long? helloT, long nowMs) => helloT is { } t && nowMs - t <= HelloLifeMs && t - nowMs <= 120_000;

    /// <summary>friends-review T1: what the launcher tells the guest's title (party_command.json "online_host") about this
    /// join's host: live while its hello is live and the session has not seen another host; otherwise the title says the
    /// host isn't hosting.</summary>
    public static bool HostLive(long? helloT, bool hostMismatch, long nowMs) => !hostMismatch && HelloLive(helloT, nowMs);

    /// <summary>T1: how long a join may see no hello before the title is told the host is not hosting.</summary>
    public const long NoHelloWordMs = 10_000;

    /// <summary>T1: the word for the title: true while the host is live; false once a hello was seen but is not live any more,
    /// or none came for <see cref="NoHelloWordMs"/> of joining; null: nothing to say yet.</summary>
    public static bool? TitleWord(bool live, bool helloSeen, long? joiningSinceMs, long nowMs) =>
        live ? true : helloSeen || (joiningSinceMs is { } since && nowMs - since >= NoHelloWordMs) ? false : null;

    /// <summary>Row 7, before any question: the game has been connecting for 35 s and no hello was ever seen.</summary>
    public static bool NotHosting(long? joiningSinceMs, bool helloSeen, long nowMs) =>
        !helloSeen && joiningSinceMs is { } since && nowMs - since >= NoHelloAfterMs;

    /// <summary>Row 8: the game refused the join (state "error" before the link was up): its reason, shown as text only (capped,
    /// control characters dropped). Null for anything else; a lost link after being in is not a refusal.</summary>
    public static string? Refusal(string? role, string? state, string? detail, bool wasInParty)
    {
        if (role != "guest" || state != "error" || wasInParty) return null;
        if ((detail ?? "").StartsWith(KickWatch.Detail, StringComparison.Ordinal)) return null;  // the kick: KickWatch tells every join
        var text = new string((detail ?? "").Where(c => !char.IsControl(c)).Take(200).ToArray()).Trim();
        return text;
    }
}

/// <summary>The extra variable of a game start for the title's login messages (friends.md F, engine online_ask.cpp): the
/// host's name for a join with an Internet party code while online features run. Whether the title says "&lt;host&gt; isn't
/// hosting right now" comes from party_command.json "online_host" (PartyMoves; friends-review T1); the title runs for any
/// join the launcher starts (BB_PARTY_SERVER_RELAY is always set).</summary>
public static class MoveEnv
{
    /// <summary>The host's name for the next join's question (a friend's name; empty: the game says "the host").</summary>
    public static string PendingHostName { get; set; } = "";

    /// <summary>The variables for a game start now (SeamlessSettings.Apply): only while the launcher's online service runs.
    /// Takes <see cref="PendingHostName"/> (one start).</summary>
    public static Dictionary<string, string> ForStart(string? code)
    {
        var service = OnlineService.Current;
        var name = PendingHostName;
        PendingHostName = "";
        return Join(service?.Moves != null, code, name, service?.Options.AllowLoopback ?? false);
    }

    public static Dictionary<string, string> Join(bool movesOn, string? code, string hostName, bool allowLoopback)
    {
        var env = new Dictionary<string, string>();
        if (!movesOn || !CodePolicy.InternetParty(GuestCodes.DecodeParty(code), allowLoopback)) return env;
        var name = hostName.Length > 0 ? NameRules.Clean(hostName) : "";
        if (name.Length > 0) env["BB_ONLINE_HOST_NAME"] = name;
        return env;
    }

    /// <summary>A restart as host whose character continues (a guest's Invite that restarts it as host): Continue loads the
    /// same save.</summary>
    public static Dictionary<string, string> HostRestart() => new() { ["BB_PARTY_AUTOCONTINUE"] = "1" };
}
