using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace BloodborneLauncher.Core.Online.Friends;

/// <summary>
/// An invite: the plaintext of a kind 8 AEAD under the friend channel key (PROTOCOL 1.4 / 1.6). It is the inviter's hosting
/// status (<see cref="FriendStatus"/>: area, players, build, mods label, world code, route, code and password) with "t" and
/// "id"; "seq" is 0. An invite always carries the code, even when the host does not open its party to all friends.
/// Kind 8 follows 1.4's rules: dropped when older than 300 s, newer than now + 120 s, or with an id seen in the last 600 s.
/// </summary>
public sealed record Invite(string Id, long T, FriendStatus Party)
{
    public const long MaxAgeMs = 300_000, MaxAheadMs = 120_000;

    public static Invite Create(FriendStatus hosting, long nowMs) =>
        new(B64u.Encode(RandomNumberGenerator.GetBytes(OnlineCrypto.IdLength)), nowMs, hosting with { T = nowMs, Seq = 0 });

    public byte[] ToJson() => (Party with { T = T, Seq = 0 }).ToJson(B64u.Decode(Id, OnlineCrypto.IdLength));

    /// <summary>The invite in a decrypted kind 8 plaintext, or null: not a hosting status with a code and a valid id, or a
    /// guest's invite ("hk") without the host's name.</summary>
    public static Invite? Parse(ReadOnlySpan<byte> json)
    {
        if (FriendStatus.Parse(json) is not { State: FriendState.Hosting, Code.Length: > 0 } party) return null;
        if (party.HostKey.Length > 0 && party.Name.Length == 0) return null;
        if (StrictJson.ParseNode(json, 4096, 4) is not { } o || StrictJson.NodeStr(o["id"]) is not { } id) return null;
        return B64u.Decode(id, OnlineCrypto.IdLength) == null ? null : new Invite(id, party.T, party);
    }
}

/// <summary>Where an incoming invite is shown (friends.md D, "Invite notifications"): a game in a party (a fresh
/// party_status.json says host or guest) -> only in game (the banner and the YES / NO question); otherwise (no game, or a
/// game that is not in party mode and so never reads the question, review T3) launcher visible -> the launcher's pop-up,
/// launcher minimized or hidden (--play) -> a notification. One route per invite: never two prompts for it. How the last
/// two come up is <see cref="PopupFront"/>'s: without a game the launcher returns to the front with its pop-up, with a
/// game a small notice above it that opens the pop-up.</summary>
public enum InviteRoute { InGame, Popup, Notification }

public enum LauncherView { Visible, Minimized, Hidden }

public static partial class InviteRouting
{
    /// <param name="partyRole">the role in the game's fresh party_status.json (SeamlessSession.Read: null when there is
    /// none or it is older than 5 s).</param>
    public static InviteRoute Route(bool gameRunning, string? partyRole, LauncherView view) =>
        gameRunning && partyRole is "host" or "guest" ? InviteRoute.InGame
        : view == LauncherView.Visible ? InviteRoute.Popup : InviteRoute.Notification;
}

/// <summary>An invite waiting for an answer, with the one route it was shown on.</summary>
public sealed record PendingInvite(string From, string FromName, Invite Invite, DateTimeOffset Expires, InviteRoute Route)
{
    /// <summary>The 8-32 hex id the game echoes in its answer (party_requests.json): the first 16 bytes of the invite id.</summary>
    public string AskId => Convert.ToHexString(B64u.Decode(Invite.Id, OnlineCrypto.IdLength) ?? new byte[16]).ToLowerInvariant();

    /// <summary>A guest of someone's party invites (its invite names the host's key): the party is that host's, not the
    /// inviter's.</summary>
    public bool ViaGuest => Invite.Party.HostKey.Length > 0;

    /// <summary>The key id the join expects to answer for the party code (review S4): the host's as the inviting friend
    /// vouches for it in a guest's invite, else the inviter's own (it is the host).</summary>
    public string HostKeyId => ViaGuest ? Invite.Party.HostKey : From;

    /// <summary>The party's host by name: the inviter, or for a guest's invite the host it names.</summary>
    public string HostName => ViaGuest ? Invite.Party.Name : FromName;

    /// <summary>The pop-up's and the notice's title: "&lt;inviter&gt; sent you an invite", or for a guest's invite
    /// "&lt;guest&gt; invites you to &lt;host&gt;'s party".</summary>
    public string Title => ViaGuest
        ? string.Format(L.T("{0} invites you to {1}'s party"), FromName, HostName)
        : string.Format(L.T("{0} sent you an invite"), FromName);
}

/// <summary>
/// The receiving side's invites (friends.md D): an invite expires after 5 minutes or when its host stops hosting; a newer
/// invite replaces the older (one prompt at a time); Ignore (or NO in game) mutes that inviter for 1 minute; a block stops its
/// invites for good; an id is taken once (600 s memory). Not thread-safe: the friends service calls it on one thread.
/// </summary>
public sealed class InviteBook
{
    public static readonly TimeSpan Lifetime = TimeSpan.FromMinutes(5), Mute = TimeSpan.FromMinutes(1), IdMemory = TimeSpan.FromSeconds(600);

    private readonly Dictionary<string, DateTimeOffset> _muted = new(StringComparer.Ordinal);
    private readonly HashSet<string> _blocked = new(StringComparer.Ordinal);
    private readonly Dictionary<string, DateTimeOffset> _seen = new(StringComparer.Ordinal);

    public PendingInvite? Current { get; private set; }

    public bool IsMuted(string from, DateTimeOffset now) => _muted.TryGetValue(from, out var until) && now < until;
    public bool IsBlocked(string from) => _blocked.Contains(from);

    /// <summary>An invite arrived. Returns the pending invite to show, or null when it is dropped (blocked or muted inviter,
    /// too old / too far ahead, an id already seen). <paramref name="replaced"/> is the older invite it pushed out.</summary>
    /// <summary>Why the last <see cref="Receive"/> took no invite ("" when it took one): for the activity log.</summary>
    public string LastDrop { get; private set; } = "";

    public PendingInvite? Receive(string from, string fromName, Invite invite, DateTimeOffset now, InviteRoute route, out PendingInvite? replaced)
    {
        replaced = null;
        foreach (var old in _seen.Where(p => now - p.Value > IdMemory).Select(p => p.Key).ToList()) _seen.Remove(old);
        var nowMs = now.ToUnixTimeMilliseconds();
        LastDrop = IsBlocked(from) ? "blocked" : IsMuted(from, now) ? "muted for a minute after a No / Ignore"
            : invite.T < nowMs - Invite.MaxAgeMs || invite.T > nowMs + Invite.MaxAheadMs ? "its time is off (older than its limit, or a clock that differs)"
            : !_seen.TryAdd(invite.Id, now) ? "seen before" : "";
        if (LastDrop.Length > 0) return null;
        var start = DateTimeOffset.FromUnixTimeMilliseconds(Math.Min(invite.T, nowMs));
        replaced = Current;
        Current = new PendingInvite(from, NameRules.Clean(fromName), invite, start + Lifetime, route);
        return Current;
    }

    /// <summary>The invite that expired at <paramref name="now"/> (it is gone), or null.</summary>
    public PendingInvite? Expire(DateTimeOffset now)
    {
        if (Current is not { } c || now < c.Expires) return null;
        Current = null;
        return c;
    }

    /// <summary>The inviter stopped hosting (or went offline, or the friendship ended): its invite is gone. The one dropped, or null.</summary>
    public PendingInvite? HostStopped(string from)
    {
        if (Current is not { } c || c.From != from) return null;
        Current = null;
        return c;
    }

    /// <summary>A friend's newer status: the invite goes with its party. A host's invite when its inviter stops hosting; a
    /// guest's invite when its inviter is no longer in a party, or when the host it names (a friend here too) stops hosting.
    /// The one dropped, or null.</summary>
    public PendingInvite? StatusChanged(string from, bool wasHosting, FriendState state)
    {
        if (Current is not { } c) return null;
        var gone = c.ViaGuest
            ? (c.From == from && state != FriendState.InParty) || (c.HostKeyId == from && wasHosting && state != FriendState.Hosting)
            : c.From == from && wasHosting && state != FriendState.Hosting;
        if (!gone) return null;
        Current = null;
        return c;
    }

    /// <summary>Ignore in the pop-up, NO in game: the invite goes and the inviter is muted for a minute.</summary>
    public void Ignore(PendingInvite invite, DateTimeOffset now)
    {
        _muted[invite.From] = now + Mute;
        if (Current == invite) Current = null;
    }

    /// <summary>The question closed without an answer (the game ended): the invite goes, nobody is muted.</summary>
    public void Dismiss(PendingInvite invite)
    {
        if (Current == invite) Current = null;
    }

    /// <summary>Join pressed (or YES in game): the invite is taken.</summary>
    public void Take(PendingInvite invite)
    {
        if (Current == invite) Current = null;
    }

    /// <summary>A block: no invite from this identity again (the Worker drops them too).</summary>
    public void Block(string from)
    {
        _blocked.Add(from);
        _muted.Remove(from);
        if (Current?.From == from) Current = null;
    }

    public void Unblock(string from) => _blocked.Remove(from);

    /// <summary>The Worker's block list (friends/list "blocked").</summary>
    public void SetBlocked(IEnumerable<string> blocked)
    {
        _blocked.Clear();
        foreach (var b in blocked) _blocked.Add(b);
        if (Current is { } c && _blocked.Contains(c.From)) Current = null;
    }
}
