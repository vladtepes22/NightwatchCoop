using System.Text.Json;
using System.Text.Json.Nodes;

namespace BloodborneLauncher.Core.Online.Lobby;

/// <summary>A public lobby row as the Worker serves it (PROTOCOL.md 3.4), every field checked by <see cref="LobbyRows"/>.
/// It carries no address and no code: those come only with a release from the host (<see cref="LobbyGuest"/>).
/// <see cref="Name"/> is the host's party name (ASCII letters, digits, '_' and '-'), null when the host sent none.</summary>
public sealed record LobbyRow(
    byte[] RowId, bool Password, byte[]? Salt, int Players, int Max, string Build, string Mods, string? Name,
    bool Randomized, IReadOnlyList<int> Rules, uint Area, int Phase, int Ng, byte[] SessPub, byte[] SessSig,
    byte[] Host, byte[] SignPub, string Tail, long Since)
{
    public string Key => B64u.Encode(RowId);
    public bool Full => Players >= Max;
    public bool StandardGame => !Randomized && Mods == LobbyHostRules.StandardLabel;
    /// <summary>The name to show: the party name, else "Party".</summary>
    public string Title => Name ?? L.T("Party");
}

/// <summary>What a hosting launcher answers an invade request with while its party allows invasions (null in the offer:
/// it does not): the party's public address ("a.b.c.d:port", from its code) and whether its invader seats are taken now.</summary>
public sealed record LobbyInvadeOffer(string Address, bool Full);

/// <summary>What a hosting launcher offers in its row and releases to a guest who asks (<see cref="LobbyHost"/>). Code is
/// the full party code a guest joins with (BBP3, a public address); Password the party's password ("" none); World the host's world label of a randomized party
/// (null otherwise), which travels only in the release, never in the row.</summary>
public sealed record LobbyOffer(string Code, string Password, string? World, int Players, int Max, string Build,
    string Mods, string? Name, IReadOnlyList<int> Rules, uint Area, int Phase, int Ng, LobbyInvadeOffer? Invade = null)
{
    public bool Randomized => World != null;
}

/// <summary>The row formats of PROTOCOL.md 3.4: strict reading of the Worker's list (each row on its own: one bad row is dropped,
/// the rest are kept) and the host's own <c>lobby_set.row</c>. Strict means the exact key set, the exact types, b64u of the
/// exact length, enums and ranges as the protocol names them, curve points that are on the curve, the host's key id and
/// friend-code tail derived from its sign_pub, and the session signature <c>"nw-lobby-v1" || row_id || sess_pub</c>.</summary>
public static class LobbyRows
{
    public const int MaxRows = 500, MaxListBytes = 1 << 20, MaxRowBytes = 2048;
    public const int MaxBuild = 64, MaxModsRaw = 256, MaxRules = 32, MaxPlayers = 8, MaxNg = 99, MaxPhase = 255;
    public const int RowIdLength = 16, SaltLength = 16, TailMin = 4, TailMax = 16;
    private const string FriendAlphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

    private static readonly string[] OwnRequired =
        { "row_id", "route", "pw", "players", "max", "build", "mods", "rand", "rules", "area", "phase", "ng", "sess_pub", "sess_sig" };
    private static readonly string[] OwnOptional = { "salt", "name" };
    private static readonly string[] PublicExtra = { "host", "sign_pub", "tail", "since" };

    // A row's session signature is checked once per (row, key, signature): the list comes back every 15 s.
    private static readonly Dictionary<string, bool> Verified = new(StringComparer.Ordinal);
    private static readonly object VerifiedLock = new();

    /// <summary>The rows of a <c>GET /v1/lobby</c> answer (<c>{"rows":[...],"server_ms":n}</c>) and how many were dropped (bad
    /// rows, a repeated row id or host, past <see cref="MaxRows"/>). Null when the body is not such an answer at all.</summary>
    public static (List<LobbyRow> Rows, int Dropped)? ParseList(string? body)
    {
        if (body == null || body.Length > MaxListBytes) return null;
        try
        {
            using var document = JsonDocument.Parse(body, new JsonDocumentOptions { MaxDepth = 4 });
            var root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object) return null;
            JsonElement? rows = null;
            var names = new HashSet<string>(StringComparer.Ordinal);
            foreach (var property in root.EnumerateObject())
            {
                if (!names.Add(property.Name)) return null;
                if (property.Name == "rows") rows = property.Value;
                else if (property.Name == "server_ms") { if (property.Value.ValueKind != JsonValueKind.Number) return null; }
                // later fields of v1 answers are additive (PROTOCOL 6): ignored
            }
            if (rows is not { ValueKind: JsonValueKind.Array } list) return null;
            var result = new List<LobbyRow>();
            var dropped = 0;
            var ids = new HashSet<string>(StringComparer.Ordinal);
            var hosts = new HashSet<string>(StringComparer.Ordinal);
            foreach (var element in list.EnumerateArray())
            {
                LobbyRow? row;
                try
                {
                    row = element.ValueKind == JsonValueKind.Object && StrictJson.Parse(element.GetRawText(), MaxRowBytes) is { } json
                        ? ParsePublic(json) : null;
                }
                catch (Exception) { row = null; }  // one bad row is dropped, never the list (review T4)
                if (row == null || result.Count >= MaxRows || !ids.Add(row.Key) || !hosts.Add(B64u.Encode(row.Host))) { dropped++; continue; }
                result.Add(row);
            }
            return (result, dropped);
        }
        catch (Exception) { return null; }  // any input: null, never a throw
    }

    /// <summary>One public row, or null for anything outside the protocol.</summary>
    public static LobbyRow? ParsePublic(StrictJson json)
    {
        if (!KeysAre(json, OwnRequired.Concat(PublicExtra), OwnOptional)) return null;
        if (json.Bytes("host", OnlineCrypto.KeyIdLength) is not { } host || json.Bytes("sign_pub", P256.PublicLength) is not { } signPub ||
            json.Str("tail") is not { Length: >= TailMin and <= TailMax } tail || json.Int("since") is not { } since || since is < 0 or > 1L << 53) return null;
        if (!tail.All(c => FriendAlphabet.Contains(c)) || !P256.IsValidPublic(signPub) || !OnlineCrypto.Same(OnlineCrypto.KeyId(signPub), host)) return null;
        // The Worker's tail ends the friend code ("NWF-XXXX-XXXX-XXXX-XXXX"); it is only checked. The tag shown is the code's
        // last 8 symbols, derived from sign_pub, never taken on trust.
        var code = OnlineCrypto.FriendCode(signPub);
        if (!code.Replace("-", "").EndsWith(tail, StringComparison.Ordinal)) return null;
        var row = ParseFields(json, host, signPub, Friends.FriendRows.Tail(code), since);
        return row != null && SessionValid(row) ? row : null;
    }

    /// <summary>sess_sig = Sign(sign_priv, "nw-lobby-v1" || row_id || sess_pub), made once per hosting session.</summary>
    public static byte[] SignSession(OnlineIdentity identity, byte[] rowId, byte[] sessPub) =>
        identity.Sign(OnlineCrypto.LobbySessionSignedBytes(rowId, sessPub));

    /// <summary>The host's own row as sent in <c>lobby_set</c>, or null when the offer cannot be listed (a field out of range:
    /// nothing is sent then).</summary>
    public static JsonObject? BuildOwn(LobbyOffer offer, byte[] rowId, byte[]? salt, byte[] sessPub, byte[] sessSig, OnlineIdentity identity)
    {
        var row = new JsonObject
        {
            ["row_id"] = B64u.Encode(rowId),
            ["route"] = "internet",  // the Worker's row format keeps the key (PROTOCOL.md 3.4)
            ["pw"] = offer.Password.Length > 0,
            ["players"] = offer.Players,
            ["max"] = offer.Max,
            ["build"] = offer.Build,
            ["mods"] = offer.Mods,
            ["rand"] = offer.Randomized,
            ["rules"] = new JsonArray(offer.Rules.Select(r => (JsonNode)r).ToArray()),
            ["area"] = offer.Area,
            ["phase"] = offer.Phase,
            ["ng"] = offer.Ng,
            ["sess_pub"] = B64u.Encode(sessPub),
            ["sess_sig"] = B64u.Encode(sessSig),
        };
        if (offer.Password.Length > 0 && salt != null) row["salt"] = B64u.Encode(salt);
        if (offer.Name != null) row["name"] = offer.Name;
        return StrictJson.Parse(row.ToJsonString(), MaxRowBytes) is { } json && KeysAre(json, OwnRequired, OwnOptional) &&
               ParseFields(json, identity.KeyId, identity.SignPub, "", 0) != null ? row : null;
    }

    /// <summary>Checks <c>sess_sig</c> against the row's sign_pub (cached per row, key and signature).</summary>
    public static bool SessionValid(LobbyRow row)
    {
        var key = B64u.Encode(row.RowId) + "." + B64u.Encode(row.SessPub) + "." + B64u.Encode(row.SignPub) + "." + B64u.Encode(row.SessSig);
        lock (VerifiedLock)
            if (Verified.TryGetValue(key, out var known)) return known;
        var ok = P256.Current.Verify(row.SignPub, OnlineCrypto.LobbySessionSignedBytes(row.RowId, row.SessPub), row.SessSig);
        lock (VerifiedLock)
        {
            if (Verified.Count >= 4096) Verified.Clear();
            Verified[key] = ok;
        }
        return ok;
    }

    /// <summary>A party name as the protocol allows it: 1-16 of A-Z, a-z, 0-9, '_' and '-'.</summary>
    public static bool ValidName(string? name) =>
        name is { Length: >= 1 and <= 16 } && name.All(c => c is >= 'A' and <= 'Z' or >= 'a' and <= 'z' or >= '0' and <= '9' or '_' or '-');

    private static bool KeysAre(StrictJson json, IEnumerable<string> required, IEnumerable<string> optional)
    {
        var need = required.ToList();
        var may = optional.ToHashSet(StringComparer.Ordinal);
        return need.All(json.Has) && json.Names.All(n => need.Contains(n) || may.Contains(n));
    }

    private static LobbyRow? ParseFields(StrictJson json, byte[] host, byte[] signPub, string tail, long since)
    {
        if (json.Bytes("row_id", RowIdLength) is not { } rowId) return null;
        // only Internet rows can be joined (an older launcher's row on another route is dropped)
        if (json.Str("route") != "internet") return null;
        if (json.Bool("pw") is not { } pw || json.Bool("rand") is not { } rand) return null;
        byte[]? salt = null;
        if (pw)
        {
            if (json.Bytes("salt", SaltLength) is not { } s) return null;
            salt = s;
        }
        else if (json.Has("salt")) return null;
        if (json.Int("players") is not { } players || json.Int("max") is not { } max || players is < 1 or > MaxPlayers ||
            max is < 2 or > MaxPlayers || players > max) return null;
        if (json.Str("build") is not { Length: >= 1 and <= MaxBuild } build || build.Any(c => c is < '!' or > '~')) return null;
        if (json.Str("mods") is not { Length: <= MaxModsRaw } rawMods) return null;
        string? name = null;
        if (json.Has("name"))
        {
            name = json.Str("name");
            if (!ValidName(name)) return null;
        }
        if (json.Raw("rules") is not { ValueKind: JsonValueKind.Array } rulesArray || rulesArray.GetArrayLength() > MaxRules) return null;
        var rules = new List<int>();
        foreach (var item in rulesArray.EnumerateArray())
        {
            if (item.ValueKind != JsonValueKind.Number || item.GetRawText().Any(c => c is '.' or 'e' or 'E' or '-') ||
                !item.TryGetInt32(out var id) || id is < 0 or > 255) return null;
            rules.Add(id);
        }
        if (json.Int("area") is not { } area || area is < 0 or > uint.MaxValue) return null;
        if (json.Int("phase") is not { } phase || phase is < 0 or > MaxPhase) return null;
        if (json.Int("ng") is not { } ng || ng is < 0 or > MaxNg) return null;
        if (json.Bytes("sess_pub", P256.PublicLength) is not { } sessPub || !P256.IsValidPublic(sessPub)) return null;
        if (json.Bytes("sess_sig", P256.SignatureLength) is not { } sessSig) return null;
        return new LobbyRow(rowId, pw, salt, (int)players, (int)max, build, NameRules.CleanLabel(rawMods), name, rand, rules,
            (uint)area, (int)phase, (int)ng, sessPub, sessSig, host, signPub, tail, since);
    }

    /// <summary>The start-up rule ids of a row (PROTOCOL 3.4 "rules"): 1 Guests use lamps, 2 Guests can use the Mark, 3 Full
    /// rewards for guests, 4 Party starts right away, 5 Key items for every player (the bits 0-4 of discovery's 'R'), 6 Insight full, 7 Insight none (the insight byte 1 / 2). Unknown ids are ignored by readers.</summary>
    public static List<int> RuleIds(int flags, int insight)
    {
        var ids = new List<int>();
        for (var bit = 0; bit < 5; bit++)
            if ((flags & 1 << bit) != 0) ids.Add(bit + 1);
        if (insight == 1) ids.Add(6);
        else if (insight == 2) ids.Add(7);
        return ids;
    }

    /// <summary>A row's rule ids as a guest's launch variables (<see cref="PartyDiscovery.RulesEnv"/>).</summary>
    public static Dictionary<string, string> RulesEnv(IEnumerable<int> ids)
    {
        int flags = 0, insight = 0;
        foreach (var id in ids)
        {
            if (id is >= 1 and <= 5) flags |= 1 << (id - 1);
            else if (id == 6) insight = 1;
            else if (id == 7) insight = 2;
        }
        return PartyDiscovery.RulesEnv(flags, insight);
    }

    /// <summary>Rule id 8 (11 Dec): the host allows invasions (bbport.ini party_invaders). Not a start-up rule: no launch
    /// variable; a row with it gets an Invade button (<see cref="Invadable"/>; the game starts with BB_PARTY_INVADE=1 and no
    /// password). Older launchers ignore it.</summary>
    public const int RuleInvasions = 8;

    /// <summary>The row's host takes invaders. Without a password the party's code is released as for Join; with one the
    /// invader's launcher sends an invade request (<see cref="LobbyGuest.InvadeAsync"/>): the code stays behind the gate.</summary>
    public static bool Invadable(LobbyRow row) => row.Rules.Contains(RuleInvasions);

    /// <summary>The host's answer to invade requests for the party as it runs: null while invasions are off or its code has
    /// no public address; Full while as many invaders are in as it takes (bbport.ini party_max_invaders, 1 or 2).</summary>
    public static LobbyInvadeOffer? InvadeOfferOf(string code, bool allowInvaders, int invadersIn, string maxInvaders)
    {
        if (!allowInvaders || EndpointRules.AcceptPartyCode(code) is not { } info) return null;
        var address = info.Address4 + ":" + info.Port.ToString(System.Globalization.CultureInfo.InvariantCulture);
        if (LobbyPayloads.PublicEndpoint(address) == null) return null;
        return new LobbyInvadeOffer(address, invadersIn >= (maxInvaders == "2" ? 2 : 1));
    }

    /// <summary>The host's start-up rules as row ids, from the values <see cref="SeamlessSettings.StartupRules"/> name (read
    /// through <paramref name="value"/>: settings.json for party_start, bbport.ini for the rest), and <see cref="RuleInvasions"/>.</summary>
    public static List<int> RuleIdsOf(Func<string, string> value)
    {
        string V(string key) => SeamlessSettings.StartupValue(key, value(key));
        var flags = (V("party_guest_lamps") == "1" ? 1 : 0) | (V("party_guest_mark") == "1" ? 2 : 0) |
                    (V("party_full_rewards") == "1" ? 4 : 0) | (V("party_start") == "immediate" ? 8 : 0) | (V("party_items") == "1" ? 16 : 0);
        var insight = V("party_guest_insight") switch { "full" => 1, "0" => 2, _ => 0 };
        var ids = RuleIds(flags, insight);
        if (value("party_invaders") == "1") ids.Add(RuleInvasions);
        return ids;
    }
}
