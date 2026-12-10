using System.IO;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Core.Online.Lobby;
using BloodborneLauncher.Core.Online.Move;

/// <summary>Review T4: hostile input never throws out of a parser. Every parser entry point under Core/Online (and the game
/// files the online pieces read) gets random bytes, malformed JSON and mutations of a valid message of its own kind: lone
/// surrogate escapes in values and names, a key twice (at the top and nested), wrong types, deep nesting, big numbers,
/// truncation, byte flips, a BOM, invalid UTF-8. Sealed formats get the hostile plaintext sealed with the right keys, so the
/// JSON layer behind the crypto is reached. Pass = no entry point throws; the named hostile cases are refused. A fixed seed:
/// a failure repeats.</summary>
internal static class OnlineFuzzTests
{
    private static readonly List<string> Failures = new();
    private static readonly Dictionary<string, int> Runs = new(StringComparer.Ordinal);
    private static readonly Random R = new(0x5eed);

    private static void Check(bool ok, string what)
    {
        if (!ok) Failures.Add(what);
    }

    /// <summary>Runs one input through one entry point; a throw is a failure (named by entry point and type only).</summary>
    private static void Try(string entry, Action run)
    {
        Runs[entry] = Runs.GetValueOrDefault(entry) + 1;
        try { run(); }
        catch (Exception e)
        {
            if (Failures.Count(f => f.StartsWith(entry + ":", StringComparison.Ordinal)) < 3) Failures.Add(entry + ": " + e.GetType().Name + " " + e.Message);
        }
    }

    // ---------------------------------------------------------------- hostile inputs

    private static readonly string[] Surrogates = { "\\ud800", "\\udc00", "\\udbff", "\\ud800\\u0041", "x\\udfffy", "\\ud800\\ud800" };
    private static readonly string[] Values =
    {
        "null", "true", "false", "0", "-1", "1.5", "1e400", "-0", "99999999999999999999999", "9007199254740993", "\"\"", "\"x\"",
        "[]", "{}", "[[[[[[[[[[[[1]]]]]]]]]]]]", "{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":1}}}}}}}}",
        "{\"k\":1,\"k\":2}", "[{\"k\":1,\"k\":2}]", "\"\\ud800\"", "{\"\\ud800\":1}", "[\"\\udc00\"]", "\"AAAA\"", "\"====\"",
        "\"" + new string('A', 3000) + "\"",
    };
    private static readonly Regex StringLiteral = new("\"(?:[^\"\\\\]|\\\\.)*\"", RegexOptions.Compiled);
    private static readonly Regex Member = new("\"(?:[^\"\\\\]|\\\\.)*\"\\s*:", RegexOptions.Compiled);

    private static string Pick(string[] list) => list[R.Next(list.Length)];

    /// <summary>One mutation of a JSON text.</summary>
    private static string Mutate(string json)
    {
        var strings = StringLiteral.Matches(json);
        var members = Member.Matches(json);
        switch (R.Next(11))
        {
            case 0 when strings.Count > 0:  // a lone surrogate in a string (value or name)
            {
                var m = strings[R.Next(strings.Count)];
                return json[..m.Index] + "\"" + Pick(Surrogates) + "\"" + json[(m.Index + m.Length)..];
            }
            case 1 when members.Count > 0:  // a key twice
            {
                var m = members[R.Next(members.Count)];
                var end = json.IndexOfAny(new[] { ',', '}' }, m.Index + m.Length);
                if (end < 0) return json;
                var pair = json[m.Index..end];
                return json[..m.Index] + pair + "," + json[m.Index..];
            }
            case 2 when members.Count > 0:  // a value replaced by another kind (nested duplicates and surrogates among them)
            {
                var m = members[R.Next(members.Count)];
                var start = m.Index + m.Length;
                var end = ValueEnd(json, start);
                return json[..start] + Pick(Values) + json[end..];
            }
            case 3:  // a name with a lone surrogate added
                return json.StartsWith('{') ? "{\"" + Pick(Surrogates) + "\":1," + json[1..] : json;
            case 4 when json.Length > 1:  // truncated
                return json[..R.Next(json.Length)];
            case 5 when json.Length > 0:  // a byte flipped
            {
                var c = json.ToCharArray();
                c[R.Next(c.Length)] = (char)R.Next(0x20, 0x7f);
                return new string(c);
            }
            case 6:  // an extra field
                return json.StartsWith('{') ? "{\"extra\":" + Pick(Values) + "," + json[1..] : json;
            case 7:  // deep nesting around it
                return new string('[', 40) + json + new string(']', 40);
            case 8:  // not an object at all
                return Pick(Values);
            case 9:  // two mutations
                return Mutate(Mutate(json));
            default:  // random printable garbage
                return new string(Enumerable.Range(0, R.Next(0, 80)).Select(_ => (char)R.Next(0x20, 0x7f)).ToArray());
        }
    }

    /// <summary>Where the JSON value starting at <paramref name="start"/> ends (a rough scan, good enough for mutations).</summary>
    private static int ValueEnd(string json, int start)
    {
        var depth = 0;
        var inString = false;
        for (var i = start; i < json.Length; i++)
        {
            var c = json[i];
            if (inString)
            {
                if (c == '\\') i++;
                else if (c == '"') inString = false;
                continue;
            }
            if (c == '"') inString = true;
            else if (c is '{' or '[') depth++;
            else if (c is '}' or ']')
            {
                if (depth == 0) return i;
                depth--;
            }
            else if (c == ',' && depth == 0) return i;
        }
        return json.Length;
    }

    /// <summary>Bytes of a hostile input: mostly the mutated text, sometimes with a BOM, invalid UTF-8 or random bytes.</summary>
    private static byte[] Bytes(string text)
    {
        var utf8 = Encoding.UTF8.GetBytes(text);
        return R.Next(8) switch
        {
            0 => new byte[] { 0xEF, 0xBB, 0xBF }.Concat(utf8).ToArray(),
            1 => utf8.Concat(new byte[] { 0xC3, 0x28, 0xFF }).ToArray(),
            2 => RandomNumberGenerator.GetBytes(R.Next(0, 300)),
            _ => utf8,
        };
    }

    private static IEnumerable<string> Inputs(string template, int count)
    {
        yield return template;
        foreach (var fixedCase in new[]
                 {
                     "", "{", "}", "[]", "null", "\"\\ud800\"", "{\"a\":\"\\ud800\"}", "{\"\\ud800\":1}", "{\"a\":1,\"a\":2}",
                     "{\"a\":{\"b\":1,\"b\":2}}", "{\"a\":[{\"\\udc00\":1}]}", "{\"a\":\"\\udc00\\ud800\"}",
                 })
            yield return fixedCase;
        for (var i = 0; i < count; i++) yield return Mutate(template);
    }

    // ---------------------------------------------------------------- entry points

    internal static void Run()
    {
        var started = DateTime.UtcNow;
        var now = OnlineEnvelope.NowMs();
        Named(now);
        Generic(now);
        Sealed(now);
        Friends(now);
        Lobby(now);
        Files(now);
        Codes();
        var total = Runs.Values.Sum();
        if (Failures.Count > 0) throw new InvalidOperationException("online fuzz: " + string.Join("; ", Failures.Take(12)));
        Console.WriteLine($"PASS: online fuzz: {total} hostile inputs into {Runs.Count} parser entry points, none threw " +
                          $"(lone surrogates, keys twice, wrong types, nesting, truncation, bytes; {(DateTime.UtcNow - started).TotalSeconds:0.0} s)");
    }

    /// <summary>The cases the review named are refused, not only survived.</summary>
    private static void Named(long now)
    {
        Check(StrictJson.Parse("{\"a\":\"\\ud800\"}", 100) == null, "a lone surrogate value parsed");
        Check(StrictJson.Parse("{\"\\ud800\":1}", 100) == null, "a lone surrogate name parsed");
        Check(StrictJson.Parse("{\"a\":{\"b\":1,\"b\":2}}", 100) == null, "a nested key twice parsed");
        Check(StrictJson.Parse("{\"a\":[\"\\udc00\"]}", 100) == null, "a lone surrogate in an array parsed");
        Check(StrictJson.Parse("{\"a\":\"\\ud83d\\ude00\"}", 100)?.Str("a") == "\U0001F600", "a surrogate pair refused");
        Check(StrictJson.Parse("{\"a\":\"\ud800\"}", 100) == null, "a lone surrogate in the text itself parsed");
        Check(StrictJson.ParseNode("{\"name\":\"x\",\"name\":\"y\"}"u8, 100) == null, "ParseNode took a key twice");
        Check(FriendStatus.Parse("{\"t\":1,\"seq\":1,\"state\":\"online\",\"name\":\"\\ud800\"}"u8) == null, "a status with a lone surrogate parsed");
        Check(GameBridge.ParseRequests("{\"items\":[],\"items\":[]}"u8).Count == 0, "requests with a key twice read");
        Check(LobbyRows.ParseList("{\"rows\":[{\"a\":1,\"a\":2},{\"\\ud800\":1}],\"server_ms\":1}") is { Rows.Count: 0, Dropped: 2 },
            "a lobby list with bad rows not read as rows dropped");
        var me = OnlineIdentity.New();
        var friend = OnlineIdentity.New();
        var keys = FriendCrypto.Check(me, B64u.Encode(friend.KeyId), B64u.Encode(friend.SignPub), B64u.Encode(friend.DhPub), B64u.Encode(friend.DhSig))!;
        var mine = FriendCrypto.Check(friend, B64u.Encode(me.KeyId), B64u.Encode(me.SignPub), B64u.Encode(me.DhPub), B64u.Encode(me.DhSig))!;
        var dupNote = OnlineCrypto.AeadSeal(mine.ChannelKey, AeadKind.FriendNote, friend.KeyId, me.KeyId,
            Encoding.UTF8.GetBytes($"{{\"t\":{now},\"id\":\"{B64u.Encode(new byte[16])}\",\"name\":\"a\",\"name\":\"b\"}}"));
        Check(FriendCrypto.OpenNote(me, keys, dupNote) == null, "a friend note with a key twice opened (review T4: it broke the list)");
    }

    /// <summary>The plain JSON readers.</summary>
    private static void Generic(long now)
    {
        var envelope = Encoding.UTF8.GetString(OnlineEnvelope.Wrap(new JsonObject { ["guest_code"] = "x", ["n"] = 3, ["b"] = true, ["l"] = new JsonArray(1, "a") }, now));
        foreach (var text in Inputs(envelope, 1500))
        {
            Try("StrictJson.Parse(string)", () =>
            {
                if (StrictJson.Parse(text, 16384) is not { } json) return;
                foreach (var name in json.Names.ToList())
                {
                    _ = json.Str(name);
                    _ = json.Int(name);
                    _ = json.Bool(name);
                    _ = json.Bytes(name);
                    if (json.Raw(name) is { } raw) Walk(raw);
                }
            });
            var bytes = Bytes(text);
            Try("StrictJson.Parse(bytes)", () => StrictJson.Parse(bytes, 16384));
            Try("StrictJson.ParseNode", () =>
            {
                if (StrictJson.ParseNode(bytes, 16384) is not { } o) return;
                foreach (var (_, v) in o) _ = StrictJson.NodeStr(v);
            });
            Try("OnlineEnvelope.Read", () => OnlineEnvelope.Read(bytes, new ReplayGuard(), now));
        }
        var frame = $"{{\"type\":\"blob\",\"to\":\"host\",\"blob\":\"{B64u.Encode(new byte[40])}\",\"hello\":{{\"owner_pub\":\"AA\",\"blob\":\"AA\"}},\"blobs\":[{{\"id\":\"{B64u.Encode(new byte[16])}\",\"blob\":\"{B64u.Encode(new byte[40])}\"}}]}}";
        foreach (var text in Inputs(frame, 1000))
            Try("ServerFrames.Parse", () =>
            {
                if (ServerFrames.Parse(text) is not { } f) return;
                _ = f.Str("to");
                _ = f.Bytes("blob");
                if (StrictJson.Parse(text, 16384) is { } answer) _ = ServerFrames.FetchHello(answer, out _, out _);
            });
        var box = new MailboxKeys(RandomNumberGenerator.GetBytes(16), RandomNumberGenerator.GetBytes(32));
        var host = OnlineIdentity.New();
        var (_, sessPub) = P256.Current.NewKeyPair();
        var hello = Encoding.UTF8.GetString(HostHello.Build(host, box.Id, sessPub, now));
        foreach (var text in Inputs(hello, 400))
            Try("HostHello.Read", () => HostHello.Read(Bytes(text), box.Id, new ReplayGuard(), now));
        var message = Encoding.UTF8.GetString(PartyMessages.MessageJson(new PartyMessage(PartyMessageType.ComeAlong, new byte[16], "Host", Target: "T",
            Party: new FriendStatus { T = now, Seq = 1, State = FriendState.Hosting, Code = "BBP3-AAAA", Max = 4, Players = 1 }, TargetKey: new byte[16])));
        foreach (var text in Inputs(message, 1000))
            Try("PartyMessages.ReadMessage", () => PartyMessages.ReadMessage(Bytes(text)));
    }

    private static void Walk(System.Text.Json.JsonElement e)
    {
        switch (e.ValueKind)
        {
            case System.Text.Json.JsonValueKind.Object:
                foreach (var p in e.EnumerateObject())
                {
                    _ = p.Name;
                    Walk(p.Value);
                }
                break;
            case System.Text.Json.JsonValueKind.Array:
                foreach (var item in e.EnumerateArray()) Walk(item);
                break;
            case System.Text.Json.JsonValueKind.String:
                _ = e.GetString();  // a checked element's strings read (StrictJson's promise)
                break;
        }
    }

    /// <summary>Sealed formats: the hostile plaintext sealed with the right keys, so the JSON behind the crypto is reached.</summary>
    private static void Sealed(long now)
    {
        var box = new MailboxKeys(RandomNumberGenerator.GetBytes(16), RandomNumberGenerator.GetBytes(32));
        var (sessPriv, sessPub) = P256.Current.NewKeyPair();
        var (joinPriv, joinPub) = P256.Current.NewKeyPair();
        var zeros = new byte[16];
        var accept = CodePolicy.Internet(false);
        var code = GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.4"), 40000);
        var code6 = GuestCodes.EncodeGuest6(IPAddress.Parse("2606:4700:4700::1111"), 40000);
        var guestCode = Encoding.UTF8.GetString(OnlineEnvelope.Wrap(new JsonObject
            { ["guest_code"] = code, ["guest_code6"] = code6, ["j"] = B64u.Encode(joinPub), ["member"] = true }, now));
        foreach (var text in Inputs(guestCode, 500))
        {
            var blob = MailboxCrypto.Outer(box, OnlineCrypto.Seal(sessPub, AeadKind.GuestCode, box.Id, zeros, Bytes(text)));
            Try("MailboxCrypto.OpenGuestCode", () => MailboxCrypto.OpenGuestCode(box, sessPriv, blob, new ReplayGuard(), now, accept, out _));
            Try("MailboxCrypto.OpenGuestCode(random)", () => MailboxCrypto.OpenGuestCode(box, sessPriv, RandomNumberGenerator.GetBytes(R.Next(0, 200)), new ReplayGuard(), now, accept, out _));
        }
        var relay = Encoding.UTF8.GetString(OnlineEnvelope.Wrap(new JsonObject { ["relay"] = new JsonArray(code) }, now));
        foreach (var text in Inputs(relay, 500))
        {
            var blob = MailboxCrypto.Outer(box, OnlineCrypto.Seal(joinPub, AeadKind.RelayCandidates, box.Id, OnlineCrypto.Tag(joinPub), Bytes(text)));
            Try("MailboxCrypto.OpenRelay", () => MailboxCrypto.OpenRelay(box, joinPriv, blob, new ReplayGuard(), now, accept));
        }
        var toHost = Encoding.UTF8.GetString(OnlineEnvelope.Wrap(new JsonObject
            { ["type"] = "join", ["ref"] = B64u.Encode(new byte[16]), ["name"] = "Ash", ["j"] = B64u.Encode(joinPub) }, now));
        foreach (var text in Inputs(toHost, 500))
        {
            var blob = MailboxCrypto.Outer(box, OnlineCrypto.Seal(sessPub, AeadKind.JoinRequest, box.Id, zeros, Bytes(text)));
            Try("PartyMessages.OpenToHost", () => PartyMessages.OpenToHost(box, sessPriv, blob, new ReplayGuard(), now));
        }
        var host = OnlineIdentity.New();
        var outer = Encoding.UTF8.GetString(OnlineEnvelope.Wrap(new JsonObject
            { ["msg"] = B64u.Encode("{\"type\":\"stay\",\"ref\":\"AAAAAAAAAAAAAAAAAAAAAA\"}"u8.ToArray()), ["sig"] = B64u.Encode(new byte[64]) }, now));
        var tag = OnlineCrypto.Tag(joinPub);
        foreach (var text in Inputs(outer, 400))
        {
            var blob = MailboxCrypto.Outer(box, OnlineCrypto.Seal(joinPub, AeadKind.PartyMessage, box.Id, tag, Bytes(text)));
            Try("PartyMessages.OpenParty", () => PartyMessages.OpenParty(box, joinPriv, host.SignPub, blob, new ReplayGuard(), now, out _));
        }
    }

    private static void Friends(long now)
    {
        var status = Encoding.UTF8.GetString(new FriendStatus
        {
            T = now, Seq = 3, State = FriendState.Hosting, Name = "Ash", Area = "Old Town", Code = "BBP3-AAAA", Password = "pw", Max = 4, Players = 2, Build = "nw-1",
        }.ToJson(new byte[16]));
        foreach (var text in Inputs(status, 1000))
        {
            var bytes = Bytes(text);
            Try("FriendStatus.Parse", () => FriendStatus.Parse(bytes));
            Try("Invite.Parse", () => Invite.Parse(bytes));
        }
        var me = OnlineIdentity.New();
        var friend = OnlineIdentity.New();
        var keys = FriendCrypto.Check(me, B64u.Encode(friend.KeyId), B64u.Encode(friend.SignPub), B64u.Encode(friend.DhPub), B64u.Encode(friend.DhSig))!;
        var mine = FriendCrypto.Check(friend, B64u.Encode(me.KeyId), B64u.Encode(me.SignPub), B64u.Encode(me.DhPub), B64u.Encode(me.DhSig))!;
        var note = Encoding.UTF8.GetString(OnlineEnvelope.Wrap(new JsonObject { ["name"] = "Ash" }, now));
        foreach (var text in Inputs(note, 500))
        {
            var sealedNote = OnlineCrypto.AeadSeal(mine.ChannelKey, AeadKind.FriendNote, friend.KeyId, me.KeyId, Bytes(text));
            Try("FriendCrypto.OpenNote", () => FriendCrypto.OpenNote(me, keys, sealedNote));
            Try("FriendCrypto.OpenInvite", () => FriendCrypto.OpenInvite(me, keys, RandomNumberGenerator.GetBytes(R.Next(0, 300))));
        }
        var requests = "{\"items\":[{\"id\":\"a1b2c3d4\",\"type\":\"answer\",\"kind\":\"invite\",\"answer\":\"yes\"},{\"id\":\"a1b2c3d5\",\"type\":\"invite\",\"to\":\"" +
                       new string('a', 32) + "\"},{\"id\":\"a1b2c3d6\",\"type\":\"signal\",\"kind\":\"peer_lost\"}]}";
        foreach (var text in Inputs(requests, 1000))
            Try("GameBridge.ParseRequests", () => GameBridge.ParseRequests(Bytes(text)));
    }

    private static void Lobby(long now)
    {
        var owner = OnlineIdentity.New();
        var row = $"{{\"row_id\":\"{B64u.Encode(new byte[16])}\",\"host\":\"{B64u.Encode(owner.KeyId)}\",\"sign_pub\":\"{B64u.Encode(owner.SignPub)}\",\"tail\":\"7KQ2\",\"since\":1,\"name\":\"Ash\",\"rules\":[1,2],\"players\":1,\"max\":4}}";
        var list = "{\"rows\":[" + row + "," + row + "],\"server_ms\":" + now + "}";
        foreach (var text in Inputs(list, 600))
            Try("LobbyRows.ParseList", () => LobbyRows.ParseList(text));
        foreach (var text in Inputs(row, 1000))
            Try("LobbyRows.ParsePublic", () =>
            {
                if (StrictJson.Parse(text, LobbyRows.MaxRowBytes) is { } json) _ = LobbyRows.ParsePublic(json);
            });
        var release = Encoding.UTF8.GetString(OnlineEnvelope.Wrap(new JsonObject { ["code"] = "BBP3-AAAA", ["password"] = "pw", ["world"] = "R2-x", ["gate"] = "AA" }, now));
        foreach (var text in Inputs(release, 1000))
            Try("LobbyPayloads.Read*", () =>
            {
                if (LobbyPayloads.ReadFrame(text) is not { } body) return;
                _ = LobbyPayloads.ReadRelease(body, LobbyRoute.Internet);
                _ = LobbyPayloads.ReadRefusal(body);
                _ = LobbyPayloads.ReadAsk(body);
                _ = LobbyPayloads.ReadGate(body);
                _ = LobbyPayloads.ReadAnswer(body);
            });
    }

    /// <summary>Files the online pieces read: the game's party_status.json, the pins and the identity.</summary>
    private static void Files(long now)
    {
        var dir = Path.Combine(Path.GetTempPath(), "nw-fuzz-" + Guid.NewGuid().ToString("N")[..8]);
        Directory.CreateDirectory(dir);
        try
        {
            var status = "{\"role\":\"host\",\"state\":\"hosting\",\"detail\":\"\",\"network\":\"\",\"event\":\"\",\"alert\":\"\",\"guest_code\":\"\",\"reach\":\"\",\"ng\":0," +
                         "\"members\":[{\"name\":\"Me\",\"connected\":true,\"in_world\":true,\"local\":true,\"ping_ms\":-1,\"area\":\"\",\"addr\":\"\"}," +
                         "{\"name\":\"Ash\",\"connected\":true,\"in_world\":true,\"local\":false,\"ping_ms\":30,\"area\":\"\",\"addr\":\"8.8.4.4\"}]}";
            Check(File.Exists(Path.Combine(dir, "x")) == false, "temp dir");
            var path = Path.Combine(dir, "party_status.json");
            File.WriteAllText(path, status);
            Check(MemberRules.GameKeys(SeamlessSession.Read(dir)) is [ "4:8.8.4.4" ], "the game's member address not read");
            foreach (var text in Inputs(status, 400))
            {
                File.WriteAllBytes(path, Bytes(text));
                Try("SeamlessSession.Read + MemberRules.GameKeys", () => MemberRules.GameKeys(SeamlessSession.Read(dir)));
            }
            var pins = Path.Combine(dir, "online-pins.json");
            var pinText = "{\"" + B64u.Encode(new byte[16]) + "\":[\"" + B64u.Encode(new byte[16]) + "\"," + now + "]}";
            foreach (var text in Inputs(pinText, 400))
            {
                File.WriteAllBytes(pins, Bytes(text));
                Try("HostPins.Get", () => new HostPins(pins).Get(new byte[16]));
            }
            foreach (var text in Inputs("{\"v\":1,\"sign_priv\":\"AA\",\"dh_priv\":\"AA\"}", 600))
                Try("OnlineIdentity.Parse", () => OnlineIdentity.Parse(text));
        }
        finally
        {
            try { Directory.Delete(dir, true); } catch (IOException) { }
        }
    }

    private static void Codes()
    {
        var samples = new[]
        {
            GuestCodes.EncodeGuest4(IPAddress.Parse("8.8.4.4"), 40000), GuestCodes.EncodeGuest6(IPAddress.Parse("2606:4700:4700::1111"), 40000),
            "BBP3-AAAA-BBBB", "NWF-AAAA-BBBB-CCCC-7KQ2", "8.8.4.4", "2001:db8::1",
        };
        foreach (var sample in samples)
            foreach (var text in Inputs(sample, 300))
            {
                Try("GuestCodes.Decode*", () => { _ = GuestCodes.DecodeGuest(text); _ = GuestCodes.DecodeParty(text); });
                Try("OnlineCrypto.ParseFriendCode", () => OnlineCrypto.ParseFriendCode(text));
                Try("MemberRules.Key", () => MemberRules.Key(text));
                Try("MailboxCrypto.OwnCodes", () => MailboxCrypto.OwnCodes(text + ", " + text, CodePolicy.Internet(false)));
            }
    }
}
