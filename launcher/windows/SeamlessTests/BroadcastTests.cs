using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json.Nodes;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Views;
using Org.BouncyCastle.Crypto.Parameters;
using Org.BouncyCastle.Crypto.Signers;

/// <summary>Owner broadcasts (PROTOCOL.md 12): the signature and text rules, the "broadcast" frame through the live transport
/// with a test key, and the board's rules (expired, replay of an older one, dismissed, newer, clear, off).</summary>
internal static class BroadcastTests
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException("broadcast: " + message);
    }

    /// <summary>The test-only seed SHA-256("nw-vector-key/BC_sign"), the Worker's test key too (vitest.config.js).</summary>
    internal static readonly byte[] Seed = SHA256.HashData(Encoding.ASCII.GetBytes("nw-vector-key/BC_sign"));
    internal static byte[] PublicOf(byte[] seed) => new Ed25519PrivateKeyParameters(seed, 0).GeneratePublicKey().GetEncoded();

    internal static byte[] Sign(byte[] seed, byte[] message)
    {
        var signer = new Ed25519Signer();
        signer.Init(true, new Ed25519PrivateKeyParameters(seed, 0));
        signer.BlockUpdate(message, 0, message.Length);
        return signer.GenerateSignature();
    }

    private static long Now => DateTimeOffset.UtcNow.ToUnixTimeMilliseconds();

    /// <summary>A "msg" object signed over exactly these fields (no rule applied).</summary>
    private static JsonObject Msg(string text, long issued, long expires, string level = "info", byte[]? seed = null, byte[]? id = null)
    {
        id ??= RandomNumberGenerator.GetBytes(16);
        var lvl = level == "warning" ? BroadcastLevel.Warning : BroadcastLevel.Info;
        var sig = Sign(seed ?? Seed, Broadcasts.SignedBytes(id, text, issued, expires, lvl));
        return new JsonObject
        {
            ["id"] = B64u.Encode(id), ["text"] = text, ["issued_ms"] = issued, ["expires_ms"] = expires, ["level"] = level, ["sig"] = B64u.Encode(sig),
        };
    }

    private static ServerFrame Frame(JsonObject? msg) =>
        ServerFrames.Parse(new JsonObject { ["type"] = "broadcast", ["msg"] = msg }.ToJsonString()) ?? throw new InvalidOperationException("bad test frame");

    internal static void Run()
    {
        var pub = PublicOf(Seed);
        Check(Broadcasts.PinnedKey == null || Broadcasts.PinnedKey.Length == 32, "the pinned key is 32 bytes or none");
        Rules(pub);
        Transport(pub);
        Board();
        Console.WriteLine("PASS: broadcasts: signature, text rules, frame through the transport (test key), board (expired, replay, dismissed, newer, clear, off)");
    }

    private static void Rules(byte[] pub)
    {
        var t = Now;
        var good = Frame(Msg("Worker maintenance at 20:00 UTC", t, t + 3_600_000, "warning"));
        Check(good.Known, "the frame is known");
        var (ok, b) = Broadcasts.FromFrame(good, pub);
        Check(ok && b is { Level: BroadcastLevel.Warning, Text: "Worker maintenance at 20:00 UTC" }, "a good broadcast verifies");
        Check(Broadcasts.FromFrame(good, null) == (false, null), "without a key (the placeholder) nothing is shown");
        Check(Broadcasts.FromFrame(good, PublicOf(SHA256.HashData("other"u8))) == (false, null), "another key is refused");
        Check(Broadcasts.FromFrame(Frame(null), pub) == (true, null), "msg null is a clear");

        var changed = Msg("Beta 4 is out", t, t + 3_600_000);
        changed["text"] = "Beta 5 is out";
        Check(!Broadcasts.FromFrame(Frame(changed), pub).Ok, "a changed text breaks the signature");
        var flipped = Msg("Beta 4 is out", t, t + 3_600_000);
        var sig = B64u.Decode((string)flipped["sig"]!, 64)!;
        sig[5] ^= 1;
        flipped["sig"] = B64u.Encode(sig);
        Check(!Broadcasts.FromFrame(Frame(flipped), pub).Ok, "a flipped bit is refused");
        var level = Msg("Beta 4 is out", t, t + 3_600_000);
        level["level"] = "warning";
        Check(!Broadcasts.FromFrame(Frame(level), pub).Ok, "the level is signed");
        Check(!Broadcasts.FromFrame(Frame(Msg(new string('x', 281), t, t + 1000)), pub).Ok, "281 characters are refused even when signed");
        Check(!Broadcasts.FromFrame(Frame(Msg("a\nb\nc\nd", t, t + 1000)), pub).Ok, "4 lines are refused");
        Check(!Broadcasts.FromFrame(Frame(Msg("x", t, t + Broadcasts.MaxLifeMs + 1)), pub).Ok, "a life over 14 days is refused");
        Check(!Broadcasts.FromFrame(Frame(Msg("x", t, t)), pub).Ok, "expires_ms must be after issued_ms");
        Check(Broadcasts.FromFrame(Frame(Msg(string.Concat(Enumerable.Repeat("\U0001F56F", 280)), t, t + 1000)), pub).Ok, "280 emoji are fine");
        Check(ServerFrames.Parse("{\"type\":\"broadcast\",\"msg\":\"text\"}") == null && ServerFrames.Parse("{\"type\":\"broadcast\"}") == null,
            "a broadcast frame without an object or null is malformed");
        // a launcher from before this frame: an unknown type, ignored (PROTOCOL 3.1)
        Check(ServerFrames.Parse(new JsonObject { ["type"] = "broadcast_later", ["msg"] = Msg("x", t, t + 1000) }.ToJsonString()) is { Known: false },
            "an unknown frame type with a nested object parses and is ignored");
    }

    /// <summary>A presence socket with no network: frames are pushed by the test.</summary>
    private sealed class Link : IFriendsLink
    {
        private readonly OnlineIdentity _identity = OnlineIdentity.New();
        public event Action<int>? Ready;
        public event Action<ServerFrame>? Frame;
        public event Action? Down;
        public Task<OnlineIdentity?> ReadyAsync(CancellationToken ct) => Task.FromResult<OnlineIdentity?>(_identity);
        public Task<bool> RegisterAsync(CancellationToken ct) => Task.FromResult(true);
        public Task<OnlineAnswer> SignedAsync(string path, JsonObject body, int maxAnswer, CancellationToken ct) => Task.FromResult(OnlineAnswer.Failed("network"));
        public void OpenPresence() => Ready?.Invoke(1);
        public void ClosePresence() { }
        public Task<bool> SendAsync(JsonObject frame) => Task.FromResult(true);
        public void Push(ServerFrame frame) => Frame?.Invoke(frame);
        public void RaiseDown() => Down?.Invoke();
    }

    private static void Transport(byte[] pub)
    {
        var link = new Link();
        var t = new LiveFriendsTransport(link);
        var got = new List<Broadcast?>();
        t.BroadcastReceived += got.Add;
        t.Start();
        var now = Now;
        var saved = Broadcasts.KeyOverride;
        try
        {
            link.Push(Frame(Msg("signed by the owner", now, now + 60_000)));
            Check(got.Count == 0, "under the pinned key a message signed by another key is not raised");
            Broadcasts.KeyOverride = pub;
            link.Push(Frame(Msg("signed by the owner", now, now + 60_000)));
            Check(got.Count == 1 && got[0]?.Text == "signed by the owner", "a verified broadcast is raised");
            link.Push(Frame(Msg("signed by someone else", now, now + 60_000, seed: SHA256.HashData("x"u8))));
            Check(got.Count == 1, "a bad signature is dropped without a word");
            link.Push(Frame(null));
            Check(got.Count == 2 && got[1] == null, "a clear is raised as null");
        }
        finally
        {
            Broadcasts.KeyOverride = saved;
            t.Dispose();
        }
    }

    private static Broadcast Make(string text, long issued, long expires, byte[]? id = null) =>
        new(id ?? RandomNumberGenerator.GetBytes(16), text, issued, expires, BroadcastLevel.Info);

    private static void Board()
    {
        var settings = new LauncherSettings();
        var saves = 0;
        long now = 1_800_000_000_000;
        var board = new BroadcastBoard(settings, () => saves++, () => now);
        var changes = 0;
        board.Changed += () => changes++;

        Check(!board.Offer(Make("old news", now - 7_200_000, now - 1)), "an expired one is dropped");
        Check(!board.Offer(Make("from the future", now + BroadcastBoard.MaxAheadMs + 1, now + BroadcastBoard.MaxAheadMs + 2)),
            "one signed more than a day ahead is dropped (it would hold back later ones)");
        Check(board.Shown == null && changes == 0, "nothing shown yet");

        var first = Make("first", now - 1000, now + 3_600_000);
        Check(board.Offer(first) && board.Shown == first && changes == 1, "a verified, live one is shown");
        Check(settings.Str(BroadcastBoard.SeenKey) == (now - 1000).ToString(), "its time is remembered");
        Check(board.Offer(first) && changes == 1, "the same one again (a reconnect) changes nothing");

        var older = Make("older, replayed", now - 5000, now + 3_600_000);
        Check(!board.Offer(older) && board.Shown == first, "an older one is not shown (replay)");
        var again = new BroadcastBoard(settings, () => saves++, () => now);
        Check(!again.Offer(older), "also after a restart (settings)");

        board.Dismiss();
        Check(board.Shown == null && settings.Str(BroadcastBoard.DismissedKey) == first.IdText, "closed: hidden, its id kept");
        Check(!board.Offer(first) && board.Shown == null, "the closed one stays hidden");
        Check(!new BroadcastBoard(settings, () => { }, () => now).Offer(first), "also after a restart");

        var newer = Make("newer", now, now + 3_600_000);
        Check(board.Offer(newer) && board.Shown == newer, "a newer one shows again");
        board.Offer(null);
        Check(board.Shown == null, "a clear hides it");
        Check(board.Offer(newer) && board.Shown == newer, "offered again after a clear (still live, not closed)");
        board.Off();
        Check(board.Shown == null, "online features off: hidden");
        Check(board.Offer(newer), "back on: shown");
        now += 3_600_000;
        board.Tick();
        Check(board.Shown == null, "it goes when it expires");
        Check(saves >= 3, "the settings were saved");
    }

    /// <summary>The banner as the main window shows it, above a page, in the default and Eldritch themes, info and warning
    /// (called from the online UI render, on its STA thread with the application loaded).</summary>
    internal static void Render(string directory)
    {
        var settings = Workspace.Current.Settings;
        var now = Now;
        var info = new Broadcast(new byte[16], "Beta 4 is out: update from the Launcher tab. Details on https://example.invalid/notes", now, now + 3_600_000,
            BroadcastLevel.Info);
        var warning = new Broadcast(new byte[16], "The relay server is down for an hour.\nPlayers who cannot reach a host directly cannot join meanwhile.",
            now, now + 3_600_000, BroadcastLevel.Warning);
        Application.Current.Resources.MergedDictionaries.Add(new ResourceDictionary
        {
            Source = new Uri("pack://application:,,,/Nightwatch Co-op;component/Themes/Glass.xaml", UriKind.Absolute),
        });
        foreach (var theme in new[] { "default", "eldritch" })
        {
            settings.Set("ui_theme", theme);
            LauncherTheme.Apply(settings, glass: true);
            foreach (var (name, b) in new[] { ("info", info), ("warning", warning) })
            {
                var art = new EldritchArt();
                art.Show(LauncherTheme.Eldritch(settings));
                var banner = new BroadcastBanner();
                banner.Show(b);
                var page = new PlayPage();
                page.RaiseEvent(new RoutedEventArgs(FrameworkElement.LoadedEvent));
                var content = (UIElement)page.Content;
                page.Content = null;
                var column = new Grid();
                column.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
                column.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
                column.RowDefinitions.Add(new RowDefinition());
                var tabs = new Border { Height = 44, Margin = new Thickness(0, 12, 0, 4), Width = 560, CornerRadius = new CornerRadius(20), BorderThickness = new Thickness(1) };
                tabs.SetResourceReference(Border.BackgroundProperty, "PillTrackBrush");
                tabs.SetResourceReference(Border.BorderBrushProperty, "GlassPaneStrokeBrush");
                column.Children.Add(tabs);
                Grid.SetRow(banner, 1);
                column.Children.Add(banner);
                var body = new Border { Child = content };
                Grid.SetRow(body, 2);
                column.Children.Add(body);
                var surface = new Grid();
                surface.SetResourceReference(Panel.BackgroundProperty, "WindowBaseBrush");
                surface.SetResourceReference(System.Windows.Documents.TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
                surface.SetResourceReference(System.Windows.Documents.TextElement.FontFamilyProperty, "UiFont");
                surface.Children.Add(art);
                surface.Children.Add(column);
                surface.Measure(new Size(1280, 800));
                surface.Arrange(new Rect(0, 0, 1280, 800));
                surface.UpdateLayout();
                Check(banner.ActualHeight > 20 && banner.ActualWidth <= 760, "the banner lays out (" + theme + ", " + name + ")");
                var image = new RenderTargetBitmap(1280, 800, 96, 96, PixelFormats.Pbgra32);
                image.Render(surface);
                var encoder = new PngBitmapEncoder();
                encoder.Frames.Add(BitmapFrame.Create(image));
                using var output = File.Create(Path.Combine(directory, $"broadcast-{theme}-{name}.png"));
                encoder.Save(output);
                art.Show(false);
            }
        }
        settings.Set("ui_theme", "default");
    }
}

/// <summary>The broadcast entries of the shared vectors (OnlineVectors; the Worker's scripts/vectors.mjs writes the same
/// cases into js.json): Ed25519 is deterministic, so both files carry the same signatures.</summary>
internal static class BroadcastVectors
{
    private static string X(ReadOnlySpan<byte> b) => Convert.ToHexString(b).ToLowerInvariant();
    private static byte[] Filler(string label, int n) => SHA256.HashData(Encoding.UTF8.GetBytes("nw-vector-bytes/" + label))[..n];

    internal static readonly (string Name, string Text, bool Ok)[] Texts =
    {
        ("plain", "Beta 4 is out", true),
        ("280 characters", new string('x', 280), true),
        ("281 characters", new string('x', 281), false),
        ("280 emoji (560 UTF-16 units)", string.Concat(Enumerable.Repeat("\U0001F56F", 280)), true),
        ("3 lines", "a\nb\nc", true),
        ("4 lines", "a\nb\nc\nd", false),
        ("empty middle line", "a\n\nc", true),
        ("tab", "a\tb", false),
        ("CR LF", "a\r\nb", false),
        ("NUL", "a\u0000b", false),
        ("DEL", "a\u007fb", false),
        ("C1 NEL", "a\u0085b", false),
        ("bidi override", "a\u202eb", false),
        ("zero width space", "a\u200bb", false),
        ("byte order mark", "\ufeffa", false),
        ("line separator", "a\u2028b", false),
        ("private use", "a\ue000b", false),
        ("no-break space", "a b", true),
        ("combining mark", "é", true),
        ("spaces and line feeds only", " \n ", false),
        ("empty", "", false),
        ("a URL is text", "See https://example.invalid/x?a=1 <b>not bold</b>", true),
    };

    internal static void Generate(Action<string, string, JsonObject, JsonObject> add)
    {
        var seed = BroadcastTests.Seed;
        var pub = BroadcastTests.PublicOf(seed);
        void Sig(string name, byte[] id, string text, long issued, long expires, string level)
        {
            var message = Broadcasts.SignedBytes(id, text, issued, expires, level == "warning" ? BroadcastLevel.Warning : BroadcastLevel.Info);
            var sig = BroadcastTests.Sign(seed, message);
            JsonObject In(byte[] s) => new()
            {
                ["pub"] = X(pub), ["id"] = X(id), ["text"] = text, ["issued_ms"] = issued, ["expires_ms"] = expires, ["level"] = level, ["sig"] = X(s),
            };
            add("broadcast_sig", name, In(sig), new JsonObject { ["message"] = X(message), ["valid"] = true });
            var bad = sig.ToArray();
            bad[5] ^= 0x01;
            add("broadcast_sig", name + " (flipped bit)", In(bad), new JsonObject { ["message"] = X(message), ["valid"] = false });
        }
        const long t0 = 1797000000000;
        Sig("info", Filler("bc-id-1", 16), "Beta 4 is out", t0, t0 + 86_400_000, "info");
        Sig("warning, 3 lines, non-ASCII", Filler("bc-id-2", 16), "Relay down – one hour.\nCafé \U0001F56F\nThanks", t0, t0 + 14 * 86_400_000L, "warning");
        foreach (var (name, text, ok) in Texts) add("broadcast_text", name, new JsonObject { ["text"] = text }, new JsonObject { ["ok"] = ok });
    }

    /// <summary>Null when the entry holds, else what differs.</summary>
    internal static string? Check(string op, JsonObject i, JsonObject o)
    {
        string S(string n) => i[n]!.GetValue<string>();
        byte[] H(string n) => Convert.FromHexString(S(n));
        if (op == "broadcast_text") return Broadcasts.TextOk(S("text")) == o["ok"]!.GetValue<bool>() ? null : "ok differs";
        var level = S("level") == "warning" ? BroadcastLevel.Warning : BroadcastLevel.Info;
        var message = Broadcasts.SignedBytes(H("id"), S("text"), i["issued_ms"]!.GetValue<long>(), i["expires_ms"]!.GetValue<long>(), level);
        if (X(message) != o["message"]!.GetValue<string>()) return "message differs";
        return Broadcasts.Verify(H("pub"), message, H("sig")) == o["valid"]!.GetValue<bool>() ? null : "valid differs";
    }
}
