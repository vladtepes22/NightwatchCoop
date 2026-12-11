using System.Text.Json.Nodes;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;

/// <summary>The live friends transport (LiveFriendsTransport) against a fake presence socket and fake signed calls: frames in
/// and out (status, status_more above 100 friends, hidden, invite, resync, offline, friends_changed), statuses from a key not
/// listed yet, the (seq, t) rule, the Worker's error codes; and the own-status builder (OwnStateReader + OwnStatus) as a
/// table: which fields go out in which state.</summary>
internal static class FriendsLiveTests
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException("friends live: " + message);
    }

    internal static void Run()
    {
        Transport().GetAwaiter().GetResult();
        Pacing();
        StatusBuilder();
        Console.WriteLine("PASS: friends live transport: frames in / out, status_more, resync, hidden, invites, errors; own status table");
    }

    /// <summary>A presence socket and signed calls with no network: frames sent are recorded, frames are pushed by the test.</summary>
    private sealed class FakeLink : IFriendsLink
    {
        public readonly OnlineIdentity Identity = OnlineIdentity.New();
        public readonly List<JsonObject> Sent = new();
        public Func<string, JsonObject, OnlineAnswer> Answer = (_, _) => OnlineAnswer.Failed("network");
        public Action<JsonObject>? OnSend;
        public bool Up = true;

        public event Action<int>? Ready;
        public event Action<ServerFrame>? Frame;
        public event Action? Down;

        public Task<OnlineIdentity?> ReadyAsync(CancellationToken ct) => Task.FromResult<OnlineIdentity?>(Identity);
        public Task<bool> RegisterAsync(CancellationToken ct) => Task.FromResult(true);
        public Task<OnlineAnswer> SignedAsync(string path, JsonObject body, int maxAnswer, CancellationToken ct) => Task.FromResult(Answer(path, body));
        public void OpenPresence() { }
        public void ClosePresence() { }

        public Task<bool> SendAsync(JsonObject frame)
        {
            if (!Up) return Task.FromResult(false);
            lock (Sent) Sent.Add(frame);
            OnSend?.Invoke(frame);
            return Task.FromResult(true);
        }

        public void RaiseReady(int sockets) => Ready?.Invoke(sockets);
        public void RaiseDown() => Down?.Invoke();
        public void Push(JsonObject frame) => Frame?.Invoke(ServerFrames.Parse(frame.ToJsonString()) ?? throw new InvalidOperationException("bad test frame"));
    }

    private static OnlineAnswer Ok(JsonObject body) => new(200, StrictJson.Parse(body.ToJsonString(), 1 << 20), null);
    private static OnlineAnswer Error(int status, string code) => new(status, StrictJson.Parse("{\"error\":\"" + code + "\"}", 1024), code);

    /// <summary>The keys of <paramref name="other"/> as <paramref name="self"/> holds them (as after a checked list entry).</summary>
    private static FriendKeys KeysOf(OnlineIdentity self, OnlineIdentity other) =>
        FriendCrypto.Check(self, B64u.Encode(other.KeyId), B64u.Encode(other.SignPub), B64u.Encode(other.DhPub), B64u.Encode(other.DhSig))!;

    private static JsonObject Entry(OnlineIdentity me, OnlineIdentity who, string? name)
    {
        var o = new JsonObject
        {
            ["key_id"] = B64u.Encode(who.KeyId), ["sign_pub"] = B64u.Encode(who.SignPub), ["dh_pub"] = B64u.Encode(who.DhPub),
            ["dh_sig"] = B64u.Encode(who.DhSig), ["since"] = 0,
        };
        o["note"] = name == null ? null : B64u.Encode(FriendCrypto.SealNote(who, KeysOf(who, me), name, OnlineEnvelope.NowMs()));
        return o;
    }

    /// <summary>A server "status" frame from <paramref name="from"/> to <paramref name="to"/>.</summary>
    private static JsonObject StatusFrom(OnlineIdentity from, OnlineIdentity to, FriendStatus status)
    {
        var frame = FriendCrypto.SealStatus(from, status, new[] { KeysOf(from, to) });
        return new JsonObject
        {
            ["type"] = "status", ["from"] = B64u.Encode(from.KeyId), ["body"] = B64u.Encode(frame.Body), ["wrap"] = B64u.Encode(frame.Wraps[B64u.Encode(to.KeyId)]),
        };
    }

    /// <summary>The wrap entries of a client status / status_more frame: (key id b64u, wrap).</summary>
    private static List<(string KeyId, byte[] Wrap)> Unpack(JsonObject frame)
    {
        var bytes = B64u.Decode((string?)frame["wraps"]) ?? Array.Empty<byte>();
        var list = new List<(string, byte[])>();
        for (var i = 0; i + 76 <= bytes.Length; i += 76) list.Add((B64u.Encode(bytes.AsSpan(i, 16)), bytes[(i + 16)..(i + 76)]));
        return list;
    }

    private static async Task<bool> Until(Func<bool> condition, int ms = 3000)
    {
        for (var waited = 0; waited < ms && !condition(); waited += 20) await Task.Delay(20);
        return condition();
    }

    private static async Task Transport()
    {
        LiveFriendsTransport.ReplayDelay = TimeSpan.FromMilliseconds(30);
        LiveFriendsTransport.InviteErrorWait = TimeSpan.FromMilliseconds(300);
        var link = new FakeLink();
        var me = link.Identity;
        var ash = OnlineIdentity.New();
        var bree = OnlineIdentity.New();
        var t = new LiveFriendsTransport(link);
        var statuses = new List<(string From, FriendStatus Status)>();
        var invites = new List<(string From, Invite Invite)>();
        var offline = new List<string>();
        var connection = new List<bool>();
        int changed = 0, sockets = 0;
        t.StatusReceived += (f, s) => { lock (statuses) statuses.Add((f, s)); };
        t.InviteReceived += (f, i) => { lock (invites) invites.Add((f, i)); };
        t.FriendOffline += f => offline.Add(f);
        t.FriendsChanged += () => changed++;
        t.ConnectionChanged += up => connection.Add(up);
        t.SocketsChanged += n => sockets = n;
        t.Start();
        Check(await Until(() => t.OwnCode.Length > 0), "the identity is taken once the link is ready");
        Check(t.OwnCode == me.FriendCode && t.OwnKeyId == FriendCrypto.Hex(me.KeyId), "own code and key id");
        link.RaiseReady(2);
        Check(t.Connected && connection.SequenceEqual(new[] { true }) && sockets == 2, "ready: connected, sockets reported");

        // A status from a key not listed yet (the Worker's cached copy right after "ready") waits for the list.
        var ashHex = FriendCrypto.Hex(ash.KeyId);
        var hosting = new FriendStatus
        {
            T = 1_800_000_000_000, Seq = 5, State = FriendState.Hosting, Name = "Ash", Area = "Old Town", Players = 2, Max = 4,
            Route = PartyRoute.Direct, Code = DemoFriendsTransport.DemoCode(1, true), Password = "hunter",
        };
        link.Push(StatusFrom(ash, me, hosting));
        await Task.Delay(100);
        Check(statuses.Count == 0, "a status from a key not listed is not raised");

        var strangerHex = FriendCrypto.Hex(OnlineIdentity.New().KeyId);
        var blockedId = OnlineIdentity.New().KeyId;
        link.Answer = (path, body) => path switch
        {
            "/v1/friends/list" => Ok(new JsonObject
            {
                ["friends"] = new JsonArray(Entry(me, ash, "Ash")),
                ["incoming"] = new JsonArray(Entry(me, bree, "Bree")),
                ["outgoing"] = new JsonArray(new JsonObject { ["key_id"] = B64u.Encode(Convert.FromHexString(strangerHex)), ["t"] = 1 }),
                ["blocked"] = new JsonArray(B64u.Encode(blockedId)),
            }),
            _ => Error(404, "not_found"),
        };
        var list = await t.ListAsync();
        Check(list.Friends.Count == 1 && list.Friends[0].KeyId == ashHex && list.Friends[0].Name == "Ash" && list.Friends[0].Code == ash.FriendCode,
            "list: the friend with the name from its note and its recomputed code");
        Check(list.Incoming.Count == 1 && list.Incoming[0].Name == "Bree" && list.Outgoing.Count == 1 && list.Outgoing[0].KeyId == strangerHex &&
              list.Blocked.SequenceEqual(new[] { FriendCrypto.Hex(blockedId) }), "list: requests and blocks as hex key ids");
        Check(await Until(() => statuses.Count >= 1), "the waiting status is raised after the list");
        var got = statuses[0].Status;
        Check(statuses[0].From == ashHex && got.Code == hosting.Code && got.Password == "hunter" && got.Players == 2 && got.Name == "Ash",
            "the status arrives decrypted (code, password, players)");

        // Freshness: an older (seq, t) is not raised; a newer one is.
        statuses.Clear();
        link.Push(StatusFrom(ash, me, hosting with { Seq = 4, T = hosting.T + 50_000 }));
        link.Push(StatusFrom(ash, me, hosting with { T = hosting.T - 1 }));
        Check(statuses.Count == 0, "older (seq, t) dropped");
        link.Push(StatusFrom(ash, me, hosting with { Seq = 6, Area = "Chapel" }));
        Check(statuses.Count == 1 && statuses[0].Status.Area == "Chapel", "newer (seq, t) raised");
        // A status that does not open under the friend's key (meant for someone else) is dropped.
        link.Push(StatusFrom(ash, bree, hosting with { Seq = 9 }));
        Check(statuses.Count == 1, "a status sealed to another key is dropped");

        // My status: body + wraps; the friend opens its wrap.
        var mine = new FriendStatus { T = 1_800_000_000_100, Seq = 7, State = FriendState.Hosting, Name = "Me", Players = 1, Max = 4, Code = DemoFriendsTransport.DemoCode(3, true), Password = "pw" };
        await t.PublishStatusAsync(mine);
        var frame = link.Sent[^1];
        var wraps = Unpack(frame);
        Check((string?)frame["type"] == "status" && frame["hidden"] == null && wraps.Count == 1 && wraps[0].KeyId == B64u.Encode(ash.KeyId), "status frame: body and one wrap");
        var opened = FriendCrypto.OpenStatus(ash, KeysOf(ash, me), wraps[0].Wrap, B64u.Decode((string?)frame["body"])!);
        Check(opened is { State: FriendState.Hosting } && opened.Code == mine.Code && opened.Password == "pw", "the friend opens my status");

        // resync: the same frames again.
        var sentBefore = link.Sent.Count;
        link.Push(new JsonObject { ["type"] = "resync" });
        Check(await Until(() => link.Sent.Count == sentBefore + 1) && link.Sent[^1].ToJsonString() == frame.ToJsonString(), "resync sends the last status again");

        // Appear offline.
        await t.PublishHiddenAsync();
        Check(link.Sent[^1].ToJsonString() == "{\"type\":\"status\",\"hidden\":true}", "hidden frame");
        sentBefore = link.Sent.Count;
        link.Push(new JsonObject { ["type"] = "resync" });
        Check(await Until(() => link.Sent.Count == sentBefore + 1) && link.Sent[^1].ToJsonString() == "{\"type\":\"status\",\"hidden\":true}", "resync after hidden sends hidden");

        // Invites in and out.
        var invite = Invite.Create(hosting, OnlineEnvelope.NowMs());
        link.Push(new JsonObject { ["type"] = "invite", ["from"] = B64u.Encode(ash.KeyId), ["blob"] = B64u.Encode(FriendCrypto.SealInvite(ash, KeysOf(ash, me), invite)) });
        Check(invites.Count == 1 && invites[0].From == ashHex && invites[0].Invite.Party.Code == hosting.Code && invites[0].Invite.Id == invite.Id, "invite in, opened");
        link.Push(new JsonObject { ["type"] = "invite", ["from"] = B64u.Encode(bree.KeyId), ["blob"] = B64u.Encode(FriendCrypto.SealInvite(bree, KeysOf(bree, me), invite)) });
        Check(invites.Count == 1, "an invite from a key that is not a friend is dropped");
        var outInvite = Invite.Create(mine, OnlineEnvelope.NowMs());
        await t.SendInviteAsync(ashHex, outInvite);
        var sentInvite = link.Sent[^1];
        Check((string?)sentInvite["type"] == "invite" && (string?)sentInvite["to"] == B64u.Encode(ash.KeyId) &&
              FriendCrypto.OpenInvite(ash, KeysOf(ash, me), B64u.Decode((string?)sentInvite["blob"])!) is { } back && back.Party.Code == mine.Code,
            "invite out: to the friend, opens under our channel key");
        link.OnSend = f => { if ((string?)f["type"] == "invite") link.Push(new JsonObject { ["type"] = "error", ["code"] = "invite_limit", ["ref"] = "invite" }); };
        var code = "";
        try { await t.SendInviteAsync(ashHex, outInvite); }
        catch (FriendsException e) { code = e.Code; }
        Check(code == "invite_limit", "the Worker's invite_limit error frame becomes FriendsException(invite_limit)");
        link.OnSend = null;

        // offline, friends_changed.
        link.Push(new JsonObject { ["type"] = "offline", ["from"] = B64u.Encode(ash.KeyId) });
        link.Push(new JsonObject { ["type"] = "friends_changed" });
        Check(offline.SequenceEqual(new[] { ashHex }) && changed == 1, "offline and friends_changed");

        // Errors of the friend calls (PROTOCOL 5).
        async Task<string> Fails(Func<Task> call)
        {
            try { await call(); return "none"; }
            catch (FriendsException e) { return e.Code; }
        }
        var breeId = new FriendIdentity(FriendCrypto.Hex(bree.KeyId), bree.FriendCode, "Bree");
        link.Answer = (_, _) => Error(409, "friend_cap");
        Check(await Fails(() => t.AcceptAsync(breeId, "Me")) == "friend_cap", "409 friend_cap");
        link.Answer = (_, _) => OnlineAnswer.Failed("timeout");
        Check(await Fails(() => t.RemoveAsync(ashHex)) == "offline", "no answer = offline");
        link.Answer = (_, _) => new OnlineAnswer(500, null, "bad_answer");
        Check(await Fails(() => t.BlockAsync(ashHex)) == "internal", "an answer without a code = internal");
        link.Answer = (_, _) => Error(429, "request_limit");
        Check(await Fails(() => t.RequestAsync(breeId, "Me")) == "request_limit", "429 request_limit");
        Check(await Fails(() => t.LookupAsync("not a code")) == "bad_code", "a malformed code never reaches the Worker");
        // lookup: the Worker answers keys that are not the pasted code's: refused.
        link.Answer = (path, _) => path == "/v1/id/lookup"
            ? Ok(new JsonObject { ["key_id"] = B64u.Encode(bree.KeyId), ["sign_pub"] = B64u.Encode(bree.SignPub), ["dh_pub"] = B64u.Encode(bree.DhPub), ["dh_sig"] = B64u.Encode(bree.DhSig) })
            : Error(404, "not_found");
        Check(await Fails(() => t.LookupAsync(ash.FriendCode)) == "bad_code", "lookup: keys that do not recompute to the code are refused");
        var looked = await t.LookupAsync(bree.FriendCode);
        Check(looked.KeyId == breeId.KeyId && looked.Code == bree.FriendCode, "lookup: checked keys");
        JsonObject? requestBody = null;
        link.Answer = (path, body) => { requestBody = body; return Ok(new JsonObject { ["state"] = "pending" }); };
        Check(await t.RequestAsync(looked, "Me") == false && (string?)requestBody?["to"] == B64u.Encode(bree.KeyId) &&
              FriendCrypto.OpenNote(bree, KeysOf(bree, me), B64u.Decode((string?)requestBody?["note"])!) == "Me", "request: the note carries my name to that key");
        Check(LiveFriendsTransport.ErrorCode(Error(403, "not_registered")) == "not_registered", "error codes pass through");

        // Over 100 friends: status + status_more.
        var many = Enumerable.Range(0, 150).Select(_ => OnlineIdentity.New()).ToList();
        link.Answer = (path, _) => Ok(new JsonObject
        {
            ["friends"] = new JsonArray(many.Select(f => (JsonNode)Entry(me, f, null)).ToArray()),
            ["incoming"] = new JsonArray(), ["outgoing"] = new JsonArray(), ["blocked"] = new JsonArray(),
        });
        var big = await t.ListAsync();
        Check(big.Friends.Count == 150, "150 friends listed");
        sentBefore = link.Sent.Count;
        await t.PublishStatusAsync(mine with { Seq = 8 });
        var frames = link.Sent.Skip(sentBefore).ToList();
        Check(frames.Count == 2 && (string?)frames[0]["type"] == "status" && (string?)frames[1]["type"] == "status_more" &&
              Unpack(frames[0]).Count == 100 && Unpack(frames[1]).Count == 50 && frames[1]["body"] == null, "150 friends: status (100) + status_more (50)");
        Check(frames.All(f => f.ToJsonString().Length <= ServerFrames.MaxFrame), "each frame under 16 KiB");
        var last = many[^1];
        var lastWrap = Unpack(frames[1]).Single(w => w.KeyId == B64u.Encode(last.KeyId)).Wrap;
        Check(FriendCrypto.OpenStatus(last, KeysOf(last, me), lastWrap, B64u.Decode((string?)frames[0]["body"])!) is { Seq: 8 }, "a friend in status_more opens the status");
        link.Push(new JsonObject { ["type"] = "error", ["code"] = "no_status", ["ref"] = "status_more" });
        Check(await Until(() => link.Sent.Count == sentBefore + 4), "no_status on status_more: the whole status again");

        // The Worker's "online" frame (PROTOCOL 3.2): the number is exposed, raised on change only, and gone with the socket.
        var counts = new List<int?>();
        t.OnlinePlayersChanged += n => counts.Add(n);
        Check(t.OnlinePlayers == null, "no number before the first online frame");
        link.Push(new JsonObject { ["type"] = "online", ["n"] = 17 });
        link.Push(new JsonObject { ["type"] = "online", ["n"] = 17 });
        Check(ServerFrames.Parse("{\"type\":\"online\",\"n\":-1}") == null && ServerFrames.Parse("{\"type\":\"online\",\"n\":\"many\"}") == null, "online: a bad number is no frame");
        link.Push(new JsonObject { ["type"] = "online_later", ["n"] = 3 });
        Check(t.OnlinePlayers == 17 && counts.SequenceEqual(new int?[] { 17 }), "online: the number, raised once; an unknown type ignored");
        link.Push(new JsonObject { ["type"] = "online", ["n"] = 18 });
        Check(t.OnlinePlayers == 18 && counts.Count == 2, "online: a new number replaces it");

        // The socket goes: disconnected, sends fail as offline.
        link.Up = false;
        link.RaiseDown();
        Check(t.OnlinePlayers == null && counts[^1] == null, "down: the number is cleared, never kept");
        Check(!t.Connected && connection.SequenceEqual(new[] { true, false }), "down: disconnected");
        Check(await Fails(() => t.PublishHiddenAsync()) == "offline", "a send on a closed socket = offline");
        t.Dispose();
    }

    /// <summary>The client's pacing never empties the Worker's bucket (10 frames, one back per whole second, the auth frame
    /// first), however fast frames are asked for.</summary>
    private static void Pacing()
    {
        long now = 0;
        var pacer = new FramePacer(() => now);
        Check(Enumerable.Range(0, FramePacer.Burst).All(_ => pacer.TryTake() == TimeSpan.Zero) && pacer.TryTake() > TimeSpan.Zero, "a burst of 8, then wait");
        // The Worker's bucket (sockets.js takeToken), fed with the auth frame and then 60 frames as fast as the pacer allows.
        long serverAt = 0;
        var serverTokens = 10;
        bool Take(long at)
        {
            var refill = (at - serverAt) / 1000;
            if (refill > 0) { serverTokens = (int)Math.Min(10, serverTokens + refill); serverAt += refill * 1000; }
            if (serverTokens < 1) return false;
            serverTokens--;
            return true;
        }
        now = 0;
        pacer.Reset();
        var ok = Take(now);  // auth
        for (var i = 0; i < 60 && ok; i++)
        {
            for (var wait = pacer.TryTake(); wait > TimeSpan.Zero; wait = pacer.TryTake()) now += (long)wait.TotalMilliseconds;
            ok = Take(now);
        }
        Check(ok, "60 paced frames after the auth never empty the Worker's bucket");
        now += 60_000;
        Check(Enumerable.Range(0, FramePacer.Burst).All(_ => pacer.TryTake() == TimeSpan.Zero) && pacer.TryTake() > TimeSpan.Zero, "the burst comes back, capped at 8");
    }

    private static SeamlessSession.Status Game(string role, string state, params SeamlessSession.Member[] members) =>
        new(role, state, "", "", "", "", "", members);

    private static void StatusBuilder()
    {
        var code = DemoFriendsTransport.DemoCode(4, true);
        var me = new SeamlessSession.Member("Me", true, true, true, 20, "m24_01_00_00");
        var guest = new SeamlessSession.Member("Ash", true, true, false, 40, "Old Town");
        var away = new SeamlessSession.Member("Cy", false, false, false, 0, "");
        var host = new SeamlessSession.Member("Bree", true, true, false, 30, "Chapel");
        OwnInputs In(bool running, SeamlessSession.Status? game, bool open = true, bool vpn = false, string? tunnel = null, string mods = "", string password = "") =>
            new(running, game, code, vpn, tunnel, 9307, password, open, 4, "nightwatch-coop-9.9.9-", mods, "Me");
        string[] Keys(OwnInputs i) => System.Text.Json.Nodes.JsonNode.Parse(OwnStatus.Build(OwnStateReader.From(i)).ToJson())!.AsObject()
            .Select(p => p.Key).Where(k => k is not ("v" or "t" or "id" or "seq")).OrderBy(k => k, StringComparer.Ordinal).ToArray();
        void Row(string what, OwnInputs i, string state, params string[] keys)
        {
            var s = OwnStatus.Build(OwnStateReader.From(i));
            var got = Keys(i);
            var want = keys.Append("state").Append("name").OrderBy(k => k, StringComparer.Ordinal).ToArray();
            Check(FriendStatus.StateName(s.State) == state && got.SequenceEqual(want), $"{what}: {FriendStatus.StateName(s.State)} [{string.Join(",", got)}]");
        }
        string[] hostKeys = { "area", "players", "max", "build", "route" };
        Row("launcher", In(false, Game("host", "hosting", me)), "launcher");
        Row("hosting, open", In(true, Game("host", "hosting", me, guest, away)), "hosting", hostKeys.Append("code").ToArray());
        Row("hosting with a password: the lock, no code or password", In(true, Game("host", "hosting", me), password: "pw"), "hosting", hostKeys.Append("lock").ToArray());
        Row("hosting, friends can't join", In(true, Game("host", "hosting", me, guest), open: false), "hosting", hostKeys);
        Row("host still starting", In(true, Game("host", "starting", me)), "alone", "area");
        Row("guest in the party", In(true, Game("guest", "joined", me, host)), "in_party", "host");
        Row("guest still connecting", In(true, Game("guest", "connecting", me)), "alone", "area");
        Row("no party", In(true, Game("off", "off", me)), "alone", "area");
        Row("VPN route, tunnel down: no code", In(true, Game("host", "hosting", me), vpn: true), "hosting", hostKeys);
        Row("VPN route, tunnel up", In(true, Game("host", "hosting", me), vpn: true, tunnel: "10.8.1.5"), "hosting", hostKeys.Append("code").ToArray());
        Row("VPN route, tunnel up, a password", In(true, Game("host", "hosting", me), vpn: true, tunnel: "10.8.1.5", password: "pw"), "hosting", hostKeys.Append("lock").ToArray());

        var hosting = OwnStatus.Build(OwnStateReader.From(In(true, Game("host", "hosting", me, guest, away))));
        Check(hosting.Players == 2 && hosting.Max == 4 && hosting.Area == "Central Yharnam" && hosting.Code == code && hosting.Password == "" && hosting.Route == PartyRoute.Direct,
            "hosting: players count the connected members and me, area is mine, the code");
        var invite = OwnStatus.BuildInvite(OwnStateReader.From(In(true, Game("host", "hosting", me), password: "pw")));
        Check(invite is { Code.Length: > 0, Password: "pw", Locked: false } && invite.Code == code, "an invite carries the code and the password (it joins without typing it)");
        Check(OwnStatus.BuildInvite(OwnStateReader.From(In(true, Game("host", "starting", me)))) == null, "no invite before the party hosts");
        var vpn = OwnStatus.Build(OwnStateReader.From(In(true, Game("host", "hosting", me), vpn: true, tunnel: "10.8.1.5")));
        Check(vpn.Route == PartyRoute.Vpn && FriendStatus.AcceptJoinCode(vpn.Code, PartyRoute.Vpn) == "10.8.1.5:9307", "VPN route: the tunnel address is the code");
        // checklist A5: the NG cycle from party_status.json ("ng"); out of range or missing = unknown
        Check(OwnStatus.Build(OwnStateReader.From(In(true, Game("host", "hosting", me) with { ng = 2 }))).Ng == 2 &&
              OwnStatus.Build(OwnStateReader.From(In(true, Game("host", "hosting", me) with { ng = 0 }))).Ng == 0 &&
              OwnStatus.Build(OwnStateReader.From(In(true, Game("host", "hosting", me) with { ng = 500 }))).Ng == -1 &&
              hosting.Ng == -1, "hosting: NG from the game");
        var inParty = OwnStatus.Build(OwnStateReader.From(In(true, Game("guest", "joined", me, host))));
        Check(inParty.Host == "Bree", "in a party: the host's name");

        // A randomized world: its code from the mods label, canonical; only while hosting.
        var world = WorldCode.Encode(424242, WorldCode.Defaults())!;
        var label = $"rando{Randomizer.GeneratorMajor}:{world.ToLowerInvariant()}+w:0123abcd";
        var randomized = OwnStatus.Build(OwnStateReader.From(In(true, Game("host", "hosting", me), mods: label)));
        Check(randomized.World == world && randomized.Mods == label, "randomized: the world code rides in the status");
        Check(FriendStatus.Parse((randomized with { T = 1_800_000_000_000, Seq = 1 }).ToJson()) is { World: var w } && w == world, "randomized: the world code survives the receiver's checks");
        Check(OwnStatus.Build(OwnStateReader.From(In(true, Game("host", "starting", me), mods: label))) is { World: "", Mods: "" }, "no world code before hosting");
        Check(OwnStatus.Build(OwnStateReader.From(In(true, Game("host", "hosting", me), mods: "-"))).Mods == "", "no label ('-') sends none");
    }
}
