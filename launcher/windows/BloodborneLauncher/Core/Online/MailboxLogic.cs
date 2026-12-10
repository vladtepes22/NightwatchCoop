using System.IO;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace BloodborneLauncher.Core.Online;

/// <summary>A party's mailbox (PROTOCOL.md 1.8): the id the Worker sees and the outer-layer key, which never leaves.</summary>
public sealed record MailboxKeys(byte[] Id, byte[] Key)
{
    /// <summary>The mailbox of a party code (one PBKDF2 at 600,000 iterations: off the UI thread).</summary>
    public static MailboxKeys From(PartyCodeInfo code, string? password)
    {
        var (id, key) = OnlineCrypto.Mailbox(code.Secret, code.Port, password);
        return new MailboxKeys(id, key);
    }

    /// <summary>A value that names the same inputs without running the KDF (so the KDF runs once per code).</summary>
    public static string InputsTag(PartyCodeInfo code, string? password) =>
        Convert.ToHexString(SHA256.HashData(OnlineCrypto.MailboxInput(code.Secret, code.Port, password)));
}

/// <summary>Why a mailbox blob was not used (counted, never logged with content).</summary>
public enum BlobRefusal { Outer, NotSealedToUs, Json, Replay, Code, JoinKey }

/// <summary>A guest code the host's launcher opened: the checked endpoint (BBG1, or BBG6 when the guest has no IPv4 code),
/// its IPv6 code beside a BBG1 one if any, the guest's per-join key J and its tag, and whether the sender says it is a member
/// already (a repost; never trusted: who is a member is the host's game's word, <see cref="MemberRules"/>, review S1).</summary>
public sealed record GuestCodeMessage(GuestEndpoint Code, GuestEndpoint? Code6, byte[] JoinPub, byte[] Tag, bool Member, string Nat = "")
{
    public IEnumerable<GuestEndpoint> All => Code6 == null ? new[] { Code } : new[] { Code, Code6 };
}

/// <summary>The blob formats inside a mailbox (PROTOCOL.md 1.4, 1.8, 1.9) as the launchers use them:
/// <list type="bullet">
/// <item>every blob: outer layer kind 1 under the mailbox key;</item>
/// <item>host hello: the 1.9 JSON, verified against the slot owner's key;</item>
/// <item>guest code (guest -> "host"): Seal(hello.sess_pub, kind 2, mbox, zeros, {"t","id","guest_code","j"[,"guest_code6"]
/// [,"member":true][,"nat"]}) where "guest_code" is the game's BBG1 code (or its BBG6 one when it has no BBG1), "guest_code6"
/// its BBG6 code beside a BBG1 one (the game's guest_code "BBG1-..., BBG6-..."), "j" the guest's per-join ECDH key J (65 B
/// b64u), "member" marks a member's repost and "nat" is the guest's NAT as its game measured it (<see cref="NatWords"/>: the
/// game's party_status "reach"), so the host's game can say why a punch towards it failed;</item>
/// <item>relay candidates (host -> the guest's tag): Seal(J, kind 3, mbox, tag, {"t","id","relay":[BBG1 codes, 1-4]}). Only
/// the host learns J (it travels sealed to the hosting session's key), so a kind-3 blob that opens under J came from
/// the host.</item>
/// </list>
/// Every reader takes exactly these keys (no more, no fewer), checks "t" and "id" with a <see cref="ReplayGuard"/>, and
/// passes codes through the endpoint rules before anything reaches the game.</summary>
public static class MailboxCrypto
{
    public const int MaxRelayCandidates = 4;
    private static readonly byte[] Zeros = new byte[16];

    public static byte[] Outer(MailboxKeys box, ReadOnlySpan<byte> inner) =>
        OnlineCrypto.AeadSeal(box.Key, AeadKind.MailboxOuter, box.Id, Zeros, inner);

    public static byte[]? OpenOuter(MailboxKeys box, ReadOnlySpan<byte> blob) =>
        OnlineCrypto.AeadOpen(box.Key, AeadKind.MailboxOuter, box.Id, Zeros, blob);

    // ---------------------------------------------------------------- hello

    public static byte[] HelloBlob(MailboxKeys box, OnlineIdentity identity, byte[] sessPub, long nowMs) =>
        Outer(box, HostHello.Build(identity, box.Id, sessPub, nowMs));

    /// <summary>The hello in a fetched / pushed blob: outer layer, 1.9's checks, and the Worker's slot owner key must be the
    /// hello's own signing key.</summary>
    public static HostHello? OpenHello(MailboxKeys box, byte[] ownerPub, byte[] blob, ReplayGuard guard, long nowMs)
    {
        var inner = OpenOuter(box, blob);
        if (inner == null) return null;
        var hello = HostHello.Read(inner, box.Id, guard, nowMs);
        return hello != null && OnlineCrypto.Same(hello.SignPub, ownerPub) ? hello : null;
    }

    // ---------------------------------------------------------------- guest code (kind 2)

    /// <summary>The NAT words a guest code may carry (the game's party_status "reach", engine online_verdict_rules.h).</summary>
    public static readonly string[] NatWords = { "open", "cone", "hard", "blocked" };

    public static byte[] GuestCodeBlob(MailboxKeys box, byte[] sessPub, GuestEndpoint code, GuestEndpoint? code6, byte[] joinPub, bool member,
        long nowMs, string? nat = null)
    {
        if (code6 != null && (code.Kind != CodeKind.Guest4 || code6.Kind != CodeKind.Guest6)) throw new ArgumentException("BBG1 then BBG6");
        var fields = new JsonObject { ["guest_code"] = code.Code, ["j"] = B64u.Encode(joinPub) };
        if (code6 != null) fields["guest_code6"] = code6.Code;
        if (member) fields["member"] = true;
        if (nat != null && NatWords.Contains(nat)) fields["nat"] = nat;
        var sealed_ = OnlineCrypto.Seal(sessPub, AeadKind.GuestCode, box.Id, Zeros, OnlineEnvelope.Wrap(fields, nowMs));
        return Outer(box, sealed_);
    }

    /// <summary>A guest code sealed to this hosting session's key, checked by <paramref name="accept"/>; null with the reason
    /// for anything else (a blob of another kind, another session or another mailbox fails the AEAD and reads as
    /// <see cref="BlobRefusal.NotSealedToUs"/>).</summary>
    public static GuestCodeMessage? OpenGuestCode(MailboxKeys box, byte[] sessPriv, byte[] blob, ReplayGuard guard, long nowMs,
        Func<GuestEndpoint, bool> accept, out BlobRefusal why)
    {
        why = BlobRefusal.Outer;
        var inner = OpenOuter(box, blob);
        if (inner == null) return null;
        why = BlobRefusal.NotSealedToUs;
        var plain = OnlineCrypto.Open(sessPriv, AeadKind.GuestCode, box.Id, Zeros, inner);
        if (plain == null) return null;
        why = BlobRefusal.Json;
        var json = StrictJson.Parse(plain, 1024);
        if (json == null || !json.Has("t") || !json.Has("id") || !json.Has("guest_code") || !json.Has("j") ||
            json.Names.Any(n => n is not ("t" or "id" or "guest_code" or "j" or "guest_code6" or "member" or "nat"))) return null;
        var nat = "";
        if (json.Has("nat"))
        {
            if (json.Str("nat") is not { } word || !NatWords.Contains(word)) return null;
            nat = word;
        }
        var member = false;
        if (json.Has("member"))
        {
            if (json.Bool("member") is not { } flag) return null;
            member = flag;
        }
        why = BlobRefusal.JoinKey;
        if (json.Bytes("j", P256.PublicLength) is not { } joinPub || !P256.IsValidPublic(joinPub)) return null;
        why = BlobRefusal.Code;
        if (GuestCodes.DecodeGuest(json.Str("guest_code")) is not { } code || !accept(code)) return null;
        GuestEndpoint? code6 = null;
        if (json.Has("guest_code6") && (code.Kind != CodeKind.Guest4 || GuestCodes.DecodeGuest6(json.Str("guest_code6")) is not { } six ||
                                        !accept(code6 = six))) return null;
        why = BlobRefusal.Replay;
        if (!guard.Accept(json, nowMs)) return null;
        return new GuestCodeMessage(code, code6, joinPub, OnlineCrypto.Tag(joinPub), member, nat);
    }

    /// <summary>The game's guest_code field ("BBG1-...", "BBG6-..." or "BBG1-..., BBG6-...") as the codes to post: the first
    /// BBG1 code that passes <paramref name="accept"/> (else the first BBG6 one), and a BBG6 one beside it. Null when none
    /// passes.</summary>
    public static (GuestEndpoint Code, GuestEndpoint? Code6)? OwnCodes(string? text, Func<GuestEndpoint, bool> accept)
    {
        if (string.IsNullOrEmpty(text) || text.Length > 256) return null;
        GuestEndpoint? four = null, six = null;
        foreach (var part in text.Split(',', StringSplitOptions.TrimEntries | StringSplitOptions.RemoveEmptyEntries))
        {
            if (GuestCodes.DecodeGuest(part) is not { } code || !accept(code)) continue;
            if (code.Kind == CodeKind.Guest4) four ??= code;
            else six ??= code;
        }
        if (four != null) return (four, six);
        return six != null ? (six, null) : null;
    }

    // ---------------------------------------------------------------- relay candidates (kind 3)

    public static byte[] RelayBlob(MailboxKeys box, byte[] joinPub, IReadOnlyList<GuestEndpoint> codes, long nowMs)
    {
        if (codes.Count is 0 or > MaxRelayCandidates) throw new ArgumentException("1 to 4 relay candidates");
        var list = new JsonArray();
        foreach (var c in codes)
        {
            if (c.Kind != CodeKind.Guest4) throw new ArgumentException("relay candidates are BBG1 codes");
            list.Add(c.Code);
        }
        var sealed_ = OnlineCrypto.Seal(joinPub, AeadKind.RelayCandidates, box.Id, OnlineCrypto.Tag(joinPub),
            OnlineEnvelope.Wrap(new JsonObject { ["relay"] = list }, nowMs));
        return Outer(box, sealed_);
    }

    /// <summary>The relay candidates in a blob for our tag, each through <paramref name="accept"/> (BBG1 only); null when the
    /// blob is not a kind-3 message to us.</summary>
    public static List<GuestEndpoint>? OpenRelay(MailboxKeys box, byte[] joinPriv, byte[] blob, ReplayGuard guard, long nowMs,
        Func<GuestEndpoint, bool> accept)
    {
        var inner = OpenOuter(box, blob);
        if (inner == null) return null;
        var tag = OnlineCrypto.Tag(P256.PublicOf(joinPriv));
        var plain = OnlineCrypto.Open(joinPriv, AeadKind.RelayCandidates, box.Id, tag, inner);
        if (plain == null) return null;
        var json = StrictJson.Parse(plain, 1024);
        if (json == null || !json.HasExactly("t", "id", "relay") || json.Raw("relay") is not { ValueKind: JsonValueKind.Array } list ||
            list.GetArrayLength() is 0 or > MaxRelayCandidates) return null;
        var codes = new List<GuestEndpoint>();
        foreach (var item in list.EnumerateArray())
        {
            if (item.ValueKind != JsonValueKind.String) return null;
            if (GuestCodes.DecodeGuest4(StrictJson.ElementStr(item)) is { } code && accept(code) && !codes.Contains(code)) codes.Add(code);
        }
        if (!guard.Accept(json, nowMs)) return null;
        return codes;
    }
}

/// <summary>Host side: which opened guest codes go to the game (security 4 A). Each distinct code once per hosting session
/// (the game also keeps every code it was given), at most max players + 4 distinct codes in any 60 s; the rest is dropped
/// (a guest re-posts every ~20 s, so a real one is not lost to a burst). Codes wait here for the host's next hand-over
/// (one batch per command into the game's command queue; held while a move runs).</summary>
public sealed class GuestCodeIntake
{
    public const long WindowMs = 60_000;
    private readonly int _cap;
    private readonly HashSet<string> _handed = new(StringComparer.Ordinal);
    private readonly Queue<long> _window = new();
    private readonly List<GuestEndpoint> _queue = new();

    public GuestCodeIntake(int maxPlayers) => _cap = Math.Clamp(maxPlayers, 2, 8) + 4;

    public int Cap => _cap;
    public int HandedCount => _handed.Count;
    public int Waiting => _queue.Count;

    /// <summary>True when the code is new and within the cap (then it is queued for the game).</summary>
    public bool Offer(GuestEndpoint code, long nowMs)
    {
        if (code.Kind is not (CodeKind.Guest4 or CodeKind.Guest6) || _handed.Contains(code.Code)) return false;
        while (_window.Count > 0 && _window.Peek() <= nowMs - WindowMs) _window.Dequeue();
        if (_window.Count >= _cap) return false;
        _window.Enqueue(nowMs);
        _handed.Add(code.Code);
        _queue.Add(code);
        return true;
    }

    /// <summary>The queued codes for one command (at most <see cref="PartyCommandWriter.MaxCodesPerCommand"/>), removed.</summary>
    public List<GuestEndpoint> TakeBatch()
    {
        var batch = _queue.Take(PartyCommandWriter.MaxCodesPerCommand).ToList();
        _queue.RemoveRange(0, batch.Count);
        return batch;
    }

    /// <summary>A batch that could not be written goes back to the front.</summary>
    public void Return(List<GuestEndpoint> batch) => _queue.InsertRange(0, batch);
}

/// <summary>Who of the mailbox's senders is in the party (review S1): decided by the host's game, never by the sender. The
/// host's game lists the members it has connected with the address each connection comes from (party_status.json
/// members[].addr, host side); a sender is a member when one of its guest codes is at such an address (IPv4 exactly, IPv6 by
/// its /64, so a privacy address that rotated still matches). Each connected member counts once: when more senders claim
/// one address than the game has members there, the senders heard first win (a member posts its code while it joins, before
/// it is in; another code holder can learn a member's code only later, from a relay answer, so it cannot take the place).
/// A sender the game does not have gets nothing member-only: no come-along or move message, no VPN code, and it is never
/// given to other guests as a relay candidate.</summary>
public static class MemberRules
{
    /// <summary>The key a member's address is matched by: "4:a.b.c.d", or "6:" and the /64 prefix (an IPv4-mapped IPv6 address
    /// reads as IPv4). Null for none.</summary>
    public static string? Key(IPAddress? address)
    {
        if (address == null) return null;
        if (address.IsIPv4MappedToIPv6) address = address.MapToIPv4();
        if (address.AddressFamily == System.Net.Sockets.AddressFamily.InterNetwork) return "4:" + address;
        if (address.AddressFamily != System.Net.Sockets.AddressFamily.InterNetworkV6) return null;
        return "6:" + Convert.ToHexString(address.GetAddressBytes(), 0, 8);
    }

    public static string? Key(string? text) =>
        !string.IsNullOrEmpty(text) && text.Length <= 64 && IPAddress.TryParse(text, out var a) ? Key(a) : null;

    /// <summary>The address keys of the members the host's game has connected now (not itself, not a lost slot), one per
    /// member; empty for a status that is not a host's.</summary>
    public static List<string> GameKeys(SeamlessSession.Status? status)
    {
        var keys = new List<string>();
        if (status?.role != "host" || status.members == null) return keys;
        foreach (var m in status.members.Take(16))
            if (m != null && m.connected && !m.local && Key(m.addr) is { } key) keys.Add(key);
        return keys;
    }

    /// <summary>The senders (tags) that are members: in the order they were first heard, each takes one unclaimed member of
    /// the game at one of its addresses.</summary>
    public static HashSet<string> Match(IEnumerable<(string Tag, IReadOnlyList<string> Keys, long FirstSeen)> senders, IReadOnlyList<string> gameKeys)
    {
        var free = new Dictionary<string, int>(StringComparer.Ordinal);
        foreach (var key in gameKeys) free[key] = free.GetValueOrDefault(key) + 1;
        var members = new HashSet<string>(StringComparer.Ordinal);
        if (free.Count == 0) return members;
        foreach (var sender in senders.OrderBy(s => s.FirstSeen).ThenBy(s => s.Tag, StringComparer.Ordinal))
            foreach (var key in sender.Keys)
            {
                if (free.GetValueOrDefault(key) <= 0) continue;
                free[key]--;
                members.Add(sender.Tag);
                break;
            }
        return members;
    }
}

/// <summary>Host side of piece B (friends.md B, security 4 B): the latest code and join key of every sender heard, and which
/// of them a new guest gets as relay candidates. Members are decided by the game (<see cref="MemberRules"/>, fed by
/// <see cref="SetGame"/>); candidates are members only, BBG1 codes, heard within 15 minutes, newest first, never the guest
/// itself, at most 4. A guest gets an answer when its candidates differ from the last answer it got, and at most 3 answers
/// per guest per 10 minutes. At most 64 senders are kept; making room never drops a member.</summary>
public sealed class RelayPlanner
{
    public const long MemberLifeMs = 15 * 60_000, AnswerWindowMs = 10 * 60_000;
    public const int AnswersPerWindow = 3, MaxSenders = 64;

    private sealed record Entry(GuestEndpoint Code, GuestEndpoint? Code6, byte[]? JoinPub, long FirstSeen, long Seen)
    {
        public IReadOnlyList<string> Keys => new[] { MemberRules.Key(Code.Address), Code6 == null ? null : MemberRules.Key(Code6.Address) }
            .OfType<string>().Distinct().ToList();
    }
    private readonly Dictionary<string, Entry> _byTag = new(StringComparer.Ordinal);
    private readonly Dictionary<string, (List<long> Times, string Last)> _answers = new(StringComparer.Ordinal);
    private IReadOnlyList<string> _game = Array.Empty<string>();

    /// <summary>The game's party now: <see cref="MemberRules.GameKeys"/> of the host's latest party_status.json.</summary>
    public void SetGame(IReadOnlyList<string> gameKeys) => _game = gameKeys.ToList();

    private HashSet<string> MemberSet(long nowMs) =>
        MemberRules.Match(_byTag.Where(e => nowMs - e.Value.Seen <= MemberLifeMs).Select(e => (e.Key, e.Value.Keys, e.Value.FirstSeen)), _game);

    public int Members(long nowMs) => MemberSet(nowMs).Count;

    public bool IsMember(byte[] tag, long nowMs) => MemberSet(nowMs).Contains(B64u.Encode(tag));

    /// <summary>The members with their per-join key J (for host-signed messages).</summary>
    public List<(byte[] Tag, byte[] JoinPub)> MemberKeys(long nowMs) =>
        MemberSet(nowMs).Where(t => _byTag[t].JoinPub != null).Select(t => (B64u.Decode(t, 16)!, _byTag[t].JoinPub!)).ToList();

    public void Note(byte[] tag, GuestEndpoint code, GuestEndpoint? code6, byte[]? joinPub, long nowMs)
    {
        foreach (var old in _byTag.Where(e => nowMs - e.Value.Seen > MemberLifeMs).Select(e => e.Key).ToList()) _byTag.Remove(old);
        var key = B64u.Encode(tag);
        if (_byTag.Count >= MaxSenders && !_byTag.ContainsKey(key))
        {
            var members = MemberSet(nowMs);
            var oldest = _byTag.Where(e => !members.Contains(e.Key)).OrderBy(e => e.Value.Seen).Select(e => e.Key).FirstOrDefault();
            if (oldest == null) return;
            _byTag.Remove(oldest);
        }
        var first = _byTag.TryGetValue(key, out var known) ? known.FirstSeen : nowMs;
        _byTag[key] = new Entry(code, code6, joinPub ?? known?.JoinPub, first, nowMs);
    }

    /// <summary>The candidates to send a guest now, or null (a member, nothing new, no candidates, or over the cap).</summary>
    public List<GuestEndpoint>? AnswerFor(byte[] tag, long nowMs)
    {
        var key = B64u.Encode(tag);
        var members = MemberSet(nowMs);
        if (!_byTag.TryGetValue(key, out var self) || members.Contains(key)) return null;
        var candidates = _byTag.Where(e => e.Key != key && members.Contains(e.Key) && e.Value.Code.Kind == CodeKind.Guest4 &&
                                           e.Value.Code.Code != self.Code.Code)
            .OrderByDescending(e => e.Value.Seen).Select(e => e.Value.Code).DistinctBy(c => c.Code)
            .Take(MailboxCrypto.MaxRelayCandidates).ToList();
        if (candidates.Count == 0) return null;
        var text = string.Join(",", candidates.Select(c => c.Code).Order(StringComparer.Ordinal));
        if (_answers.TryGetValue(key, out var past))
        {
            past.Times.RemoveAll(t => t <= nowMs - AnswerWindowMs);
            if (past.Last == text || past.Times.Count >= AnswersPerWindow) return null;
        }
        return candidates;
    }

    /// <summary>The answer reached the Worker: it counts toward the cap.</summary>
    public void Answered(byte[] tag, IReadOnlyList<GuestEndpoint> codes, long nowMs)
    {
        var key = B64u.Encode(tag);
        var text = string.Join(",", codes.Select(c => c.Code).Order(StringComparer.Ordinal));
        if (!_answers.TryGetValue(key, out var past)) _answers[key] = past = (new List<long>(), "");
        past.Times.Add(nowMs);
        _answers[key] = (past.Times, text);
        if (_answers.Count > 256) _answers.Remove(_answers.First().Key);
    }
}

/// <summary>The game's party_status.json states (party/party_status.h StateName) as the online pieces read them; compared
/// against fixed names, never parsed from detail text.</summary>
public static class PartyStates
{
    /// <summary>A host that is serving its party (the mailbox is held in these states).</summary>
    public static bool Hosting(string? role, string? state) =>
        role == "host" && state is "hosting" or "joined" or "ringing_bell" or "travelling" or "waiting_for_world" or "reconnecting";

    /// <summary>A guest whose link is not up yet (it posts its code).</summary>
    public static bool Joining(string? role, string? state) => role == "guest" && state is "starting" or "connecting" or "reconnecting";

    /// <summary>A guest in the party (link up; the world may still be loading).</summary>
    public static bool InParty(string? role, string? state) =>
        role == "guest" && state is "waiting_for_world" or "joined" or "ringing_bell" or "travelling";
}

/// <summary>Guest side: when to post the sealed guest code again. While joining: whenever the game's code changes and every
/// ~20 s; on entering the party once more as a member (the host then knows it as a relay candidate, piece B), and as a
/// member on a change and every 5 minutes.</summary>
public static class GuestPostRules
{
    public const long JoiningEveryMs = 20_000, MemberEveryMs = 5 * 60_000;

    public static bool Due(string code, string? lastCode, bool lastMember, long lastMs, bool member, long nowMs) =>
        code != lastCode || member != lastMember || nowMs - lastMs >= (member ? MemberEveryMs : JoiningEveryMs);
}

/// <summary>How a join attempt ended, for the anonymous join statistics (PROTOCOL.md 2.3 stats/join).</summary>
public enum JoinOutcome { Direct, Ipv6, MemberRelay, Vpn, Failed, Refused }

/// <summary>Watches one join attempt through party_status.json and names its outcome once, conservatively: a link that came
/// up is classified only from the game's own "Connected over ..." network line (party_runtime.cpp / party_netroute.cpp
/// GuestPathText); anything else is unknown and not reported. Refused = the state "error" before the link came up. Failed =
/// at least 30 s of connecting / reconnecting, then the attempt ended (game closed, role changed) without the link up.
/// A LAN join is never reported.</summary>
public sealed class JoinWatch
{
    public const long FailedAfterMs = 30_000, NetworkWaitMs = 10_000;

    private readonly bool _vpn;
    private long _trying = -1, _inAt = -1;
    private bool _done;

    /// <param name="vpn">The join's address is a Nightwatch VPN tunnel address.</param>
    public JoinWatch(bool vpn) => _vpn = vpn;

    public bool Done => _done;

    public static string Name(JoinOutcome outcome) => outcome switch
    {
        JoinOutcome.Direct => "direct",
        JoinOutcome.Ipv6 => "ipv6",
        JoinOutcome.MemberRelay => "member_relay",
        JoinOutcome.Vpn => "vpn",
        JoinOutcome.Failed => "failed",
        _ => "refused",
    };

    /// <summary>The path of a "Connected over ..." line; null for any other text.</summary>
    public static JoinOutcome? FromNetwork(string? network, bool vpn)
    {
        if (network == null || !network.StartsWith("Connected over ", StringComparison.Ordinal)) return null;
        var path = network["Connected over ".Length..];
        if (path.StartsWith("UDP through ", StringComparison.Ordinal) && path.Contains("'s relay (", StringComparison.Ordinal))
            return JoinOutcome.MemberRelay;
        if (path.StartsWith("UDP via IPv6 ", StringComparison.Ordinal)) return JoinOutcome.Ipv6;
        if (path.StartsWith("UDP (", StringComparison.Ordinal) || path.StartsWith("TCP (", StringComparison.Ordinal))
            return vpn ? JoinOutcome.Vpn : JoinOutcome.Direct;
        return null;
    }

    /// <summary>Feeds one reading (null status = no fresh party_status.json); returns the outcome the moment it is known,
    /// once per watch.</summary>
    public JoinOutcome? Observe(string? role, string? state, string? network, long nowMs)
    {
        if (_done) return null;
        if (PartyStates.InParty(role, state))
        {
            if (_inAt < 0) _inAt = nowMs;
            if (FromNetwork(network, _vpn) is { } path) return Finish(path);
            if (nowMs - _inAt >= NetworkWaitMs) _done = true;  // in, but the path is not one we can name: skip
            return null;
        }
        if (_inAt >= 0) return null;
        if (role == "guest" && state == "error") return Finish(JoinOutcome.Refused);
        if (PartyStates.Joining(role, state))
        {
            if (_trying < 0) _trying = nowMs;
            return null;
        }
        return null;
    }

    /// <summary>The attempt ended (the game closed, or the launcher stops watching).</summary>
    public JoinOutcome? End(long nowMs)
    {
        if (_done) return null;
        if (_inAt < 0 && _trying >= 0 && nowMs - _trying >= FailedAfterMs) return Finish(JoinOutcome.Failed);
        _done = true;
        return null;
    }

    private JoinOutcome? Finish(JoinOutcome outcome)
    {
        _done = true;
        return outcome;
    }
}

/// <summary>Which host identity answered a pasted party code before (friends-security.md 3: a pasted code trusts the first
/// hello and warns when it changes). online-pins.json in the launcher's config dir: a hash of the mailbox id (never the id
/// or the code) to the host's key id, at most 64 entries, the oldest dropped.</summary>
public sealed class HostPins
{
    public const int MaxEntries = 64;
    private readonly string? _file;
    private readonly object _lock = new();

    public HostPins(string? file) => _file = file;

    private static string Slot(byte[] mbox) => B64u.Encode(SHA256.HashData(OnlineCrypto.Concat(Encoding.ASCII.GetBytes("nw-pin-v1"), mbox))[..16]);

    /// <summary>The pinned key id for this mailbox, or null.</summary>
    public byte[]? Get(byte[] mbox)
    {
        lock (_lock) return Load().TryGetValue(Slot(mbox), out var v) ? B64u.Decode(v.Key, 16) : null;
    }

    public void Set(byte[] mbox, byte[] keyId)
    {
        lock (_lock)
        {
            var all = Load();
            all[Slot(mbox)] = (B64u.Encode(keyId), OnlineEnvelope.NowMs());
            while (all.Count > MaxEntries) all.Remove(all.MinBy(e => e.Value.At).Key);
            Save(all);
        }
    }

    private Dictionary<string, (string Key, long At)> Load()
    {
        var all = new Dictionary<string, (string, long)>(StringComparer.Ordinal);
        try
        {
            if (_file == null || !File.Exists(_file) || new FileInfo(_file).Length > 64 * 1024) return all;
            using var doc = JsonDocument.Parse(File.ReadAllBytes(_file));
            if (doc.RootElement.ValueKind != JsonValueKind.Object) return all;
            foreach (var p in doc.RootElement.EnumerateObject())
                if (p.Value.ValueKind == JsonValueKind.Array && p.Value.GetArrayLength() == 2 &&
                    StrictJson.ElementStr(p.Value[0]) is { } key && B64u.Decode(key, 16) != null && p.Value[1].TryGetInt64(out var at))
                    all[p.Name] = (key, at);
        }
        catch (Exception) { }  // a damaged pin file reads as no pins, never a throw
        return all;
    }

    private void Save(Dictionary<string, (string Key, long At)> all)
    {
        if (_file == null) return;
        var o = new JsonObject();
        foreach (var (slot, (key, at)) in all) o[slot] = new JsonArray(key, at);
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(_file)!);
            File.WriteAllText(_file + ".tmp", o.ToJsonString());
            File.Move(_file + ".tmp", _file, true);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }
}

/// <summary>Which guest and relay codes the launcher may hand to its game: the Internet rules of <see cref="EndpointRules"/>;
/// in a local test (a loopback test server and BB_ONLINE_TEST_LOOPBACK=1) also 127.0.0.1, for headless co-op rows on one PC.</summary>
public static class CodePolicy
{
    public static Func<GuestEndpoint, bool> Internet(bool allowLoopback) => code =>
        EndpointRules.Allowed(EndpointScope.Internet, code.Address, code.Port) ||
        (allowLoopback && IPAddress.IsLoopback(code.Address) && EndpointRules.PortAllowed(code.Port));

    /// <summary>A party code the mailbox serves: a BBP3 code with a full address that is not a LAN code or a VPN tunnel
    /// address (the mailbox is for Internet joins only, friends.md A).</summary>
    public static bool InternetParty(PartyCodeInfo? code, bool allowLoopback) =>
        code != null && !code.Lan && !EndpointRules.IsTunnel(code.Address4) &&
        (EndpointRules.IsPublicUnicast(code.Address4) || (code.Address6 is { } v6 && EndpointRules.IsPublicUnicast(v6)) ||
         (allowLoopback && IPAddress.IsLoopback(code.Address4)));
}
