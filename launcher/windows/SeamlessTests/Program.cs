using BloodborneLauncher.Core;
using System.IO;

// --render-ui <folder> [language]: the pages as they lay out, in a language of Localization.Languages
// (no language: English, as the renderer has always drawn them).
if ((args.Length == 2 || args.Length == 3) && args[0] == "--render-ui")
{
    if (args.Length == 3) Localization.Initialize(args[2]);
    UiRender.Check(args[1]);
    return;
}
// --render-online-ui <folder>: the Host tab's lobby line and the connection check's router tip, off-screen.
if (args.Length == 2 && args[0] == "--render-online-ui")
{
    UiRenderOnline.Run(args[1]);
    return;
}
// --lobby: the public lobby's tests alone (LobbyTests), for quick runs while working on it.
if (args.Length == 1 && args[0] == "--lobby")
{
    LobbyTests.Run();
    return;
}
// --commands: the launcher -> game command channel's tests alone (CommandQueueTests).
if (args.Length == 1 && args[0] == "--commands")
{
    CommandQueueTests.Run();
    return;
}
// --online-vectors <file>: writes the launcher's shared crypto vectors (tools/online-worker/test/vectors/cs.json).
if (args.Length == 2 && args[0] == "--online-vectors")
{
    File.WriteAllText(args[1], OnlineVectors.Generate());
    Console.WriteLine("wrote " + Path.GetFileName(args[1]));
    return;
}
// --work-bench [bits] [runs] [threads]: how long this PC takes over the registration work (PROTOCOL.md 1.13): hashes a
// second, then the median and the worst of the runs. Defaults: 18 bits (the server's floor), 50 runs, the launcher's threads.
if (args.Length is >= 1 and <= 4 && args[0] == "--work-bench")
{
    RegisterWorkTests.Bench(args.Length > 1 ? int.Parse(args[1]) : 18, args.Length > 2 ? int.Parse(args[2]) : 50, args.Length > 3 ? int.Parse(args[3]) : 0);
    return;
}
// --online-e2e <http://127.0.0.1:port>: the online client (step 3) end to end against a local Worker (npm run dev), no game.
if (args.Length == 2 && args[0] == "--online-e2e")
{
    Environment.Exit(await OnlineE2E.Run(args[1]));
    return;
}
// --friends-e2e <http://127.0.0.1:port>: friends (step 5) and the public lobby end to end against a local Worker, no game.
if (args.Length == 2 && args[0] == "--friends-e2e")
{
    Environment.Exit(FriendsE2E.Run(args[1]));
    return;
}
// --friends-pair <url> <config A> <name A> <config B> <name B> [<config C> <name C>]: two launcher identities made friends (looks).
if (args.Length is 6 or 8 && args[0] == "--friends-pair")
{
    Environment.Exit(FriendsE2E.Pair(args));
    return;
}
// --move-e2e <http://127.0.0.1:port>: piece F (a failed join moves the party to the Nightwatch VPN) end to end against a
// local Worker with three launcher identities, fake game folders, and a faked VPN and game start.
if (args.Length == 2 && args[0] == "--move-e2e")
{
    Environment.Exit(await MoveE2E.Run(args[1]));
    return;
}
// --online-watch <http://127.0.0.1:port> host|join <user> <config> <code file> <seconds>: the online service beside a headless
// game (tools/smoke-coop.py rows with "online": true).
if (args.Length == 7 && args[0] == "--online-watch")
{
    Environment.Exit(await OnlineWatch.Run(args));
    return;
}
// --vpn enroll|renew|ready|connect|disconnect|lobby <host:port> <pin> <folder>: the launcher's VPN client against a service
// and OpenVPN GUI; prints only the outcome, never the host, an address or a key.
if (args.Length == 5 && args[0] == "--vpn")
{
    var parts = args[2].Split(':');
    var endpoint = new VpnEndpoint(parts[0], int.Parse(parts[1]), args[3].ToLowerInvariant());
    try
    {
        if (args[1] == "connect")
        {
            NightwatchVpn.Connect(NightwatchVpn.Load(args[4])!, NightwatchVpn.GuiExe()!);
            Console.WriteLine("asked OpenVPN GUI to connect");
            return;
        }
        if (args[1] == "disconnect")
        {
            NightwatchVpn.Disconnect(NightwatchVpn.GuiExe()!);
            Console.WriteLine("asked OpenVPN GUI to disconnect; profile gone: " + !File.Exists(NightwatchVpn.ProfilePath));
            return;
        }
        if (args[1] == "lobby")
        {
            var test = VpnLobby.TestTarget();
            var tunnel = VpnLobby.TunnelIp(NetworkRoute.Enumerate());
            Console.WriteLine("tunnel address: " + (tunnel != null));
            if (test == null && tunnel == null) return;
            var games = VpnLobby.Fetch(test ?? new System.Net.IPEndPoint(System.Net.IPAddress.Parse(VpnLobby.Address), VpnLobby.Port), test != null ? null : tunnel);
            Console.WriteLine(games == null ? "lobby: no answer" : "lobby games: " + games.Count + ", rows: " + string.Join(", ", VpnLobby.Rows(games, test != null).Select(g =>
                $"{g.Name} {g.Players}/{g.Max} {VpnLobby.VersionOf(g.Build)} match={PartyDiscovery.BuildMatches(g.Build, "nightwatch-coop-0.2.6-")}")));
            return;
        }
        var install = args[1] switch
        {
            "enroll" => await NightwatchVpn.EnrollAsync(endpoint, args[4]),
            "renew" => await NightwatchVpn.RenewAsync(endpoint, args[4], NightwatchVpn.Load(args[4])!),
            _ => await NightwatchVpn.ReadyAsync(endpoint, args[4]),
        };
        Console.WriteLine($"ok: id {install.InstallId[..6]}..., expires in {(install.Expires - NightwatchVpn.Now) / 3600} h");
    }
    catch (VpnException e) { Console.WriteLine("failed: " + e.Failure); Environment.Exit(1); }
    return;
}
// --map-prep <package> <game> <user folder>: the launcher's map preparation (MapPrep) end to end
// with a package's generator and baker, as on a tester's first start; no window, no game.
if (args.Length == 4 && args[0] == "--map-prep")
{
    Paths.PortDir = args[1];
    var prep = new LauncherSettings();
    prep.Set("game_dir", args[2]);
    prep.Set("user_dir", args[3]);
    if (!MapPrep.Supported) throw new InvalidOperationException("No map generator in " + args[1]);
    var mapEnv = new Dictionary<string, string>();
    MapPrep.AddEnvironment(prep, mapEnv);
    // Off by default: no map for the game, nothing made.
    if (mapEnv.Count != 0) throw new InvalidOperationException("The map is on without the player turning it on");
    prep.Set("map_enabled", true);
    MapPrep.AddEnvironment(prep, mapEnv);
    Console.WriteLine($"BB_MAP_DIR={mapEnv["BB_MAP_DIR"]} (exists: {Directory.Exists(mapEnv["BB_MAP_DIR"])})");
    var last = "";
    MapPrep.Changed += () =>
    {
        var line = $"{MapPrep.State} {MapPrep.Percent}% {MapPrep.Step}";
        if (line != last) Console.WriteLine($"{DateTime.Now:HH:mm:ss} {line}");
        last = line;
    };
    var watch = System.Diagnostics.Stopwatch.StartNew();
    MapPrep.Start(prep);
    while (MapPrep.State == MapPrep.Phase.Preparing) Thread.Sleep(200);
    Console.WriteLine($"{MapPrep.State} after {watch.Elapsed.TotalSeconds:0} s {MapPrep.Error}");
    Console.WriteLine($"ready: {MapPrep.IsReady(prep)}, index: {File.Exists(Path.Combine(mapEnv["BB_MAP_DIR"], "atlas2-index.json"))}");
    MapPrep.Start(prep);  // already made: nothing runs again
    Console.WriteLine($"second start: {MapPrep.State}");
    Environment.Exit(MapPrep.IsReady(prep) ? 0 : 1);
}

// --world-generate <package> <game> <mods folder> [mod folder name...]: a world made by the package's own generator
// through the launcher (Randomizer.Generate) on those mods of the folder, then found again as the pages find it. Fails
// when the launcher does not know the generator's folder (v0.3.2: "The generator ended without writing a world").
// Give it a scratch mods folder; the game's files are only read and no game runs.
if (args.Length >= 4 && args[0] == "--world-generate")
{
    Paths.PortDir = args[1];
    var made = new LauncherSettings();
    made.Set("game_dir", args[2]);
    made.Set("mods_dir", args[3]);
    if (!Randomizer.Supported) throw new InvalidOperationException("No generator in " + args[1]);
    var worldCode = Randomizer.ToCode(Randomizer.Standard(20261117)) ?? throw new InvalidOperationException("No code for the standard options");
    var watch = System.Diagnostics.Stopwatch.StartNew();
    var folder = await Randomizer.Generate(made, worldCode, args[4..]);
    Console.WriteLine($"generated '{folder}' in {watch.Elapsed.TotalSeconds:0} s, generator {(await Randomizer.BuildIdAsync())?[..8]}");
    var failures = new List<string>();
    var world = Randomizer.Load(args[3], folder);
    if (world == null) failures.Add("the folder does not load as a world");
    else if (world.Code != worldCode) failures.Add($"the world's code is {world.Code}, asked for {worldCode}");
    if (world != null && folder != Randomizer.FolderName(worldCode, world.Hash))
        failures.Add($"a guest would look for '{Randomizer.FolderName(worldCode, world.Hash)}'");
    if (Randomizer.ReadManifest(Path.Combine(args[3], folder)) is not { } manifest) failures.Add("no manifest");
    else if (manifest.Generator != Randomizer.GeneratorMajor) failures.Add($"generator {manifest.Generator}, the launcher's is {Randomizer.GeneratorMajor}");
    // Every world folder already there (one a player made before this launcher) is a world too, never a plain mod.
    foreach (var other in Directory.GetDirectories(args[3], "Randomizer *").Select(Path.GetFileName))
        if (!other!.EndsWith(".tmp") && Randomizer.Load(args[3], other) == null) failures.Add($"'{other}' is listed as a plain mod");
    foreach (var failure in failures) Console.WriteLine("FAIL: " + failure);
    Console.WriteLine(failures.Count == 0 ? "world-generate ok" : "world-generate failed");
    Environment.Exit(failures.Count == 0 ? 0 : 1);
}

// --connection-check <port>: what the troubleshooter reads on this PC, for a host (read-only).
if (args.Length == 2 && args[0] == "--connection-check")
{
    var checkedFacts = await ConnectionCheck.Gather(new CheckFacts { Hosting = true }, int.Parse(args[1]), "", false);
    Console.WriteLine($"block={checkedFacts.FirewallBlock} allowMissing={checkedFacts.FirewallAllowMissing} busy={checkedFacts.PortBusy} internet={checkedFacts.Internet} nat={checkedFacts.Nat.Kind}");
    return;
}
// --host-check <port> [upnp]: the Host connection check on this PC (real STUN requests; with "upnp" a temporary UPnP mapping,
// removed again). Prints only kinds and counts, never an address, MAC or network key.
if ((args.Length == 2 || args.Length == 3 && args[2] == "upnp") && args[0] == "--host-check")
{
    var checkPort = int.Parse(args[1]);
    var natTask = NatCheck.RunAsync(checkPort, "", tryPartyPort: true);
    var upnpReport = args.Length == 3
        ? await UpnpCheck.RunAsync(checkPort, NetworkRoute.SelectLan(NetworkRoute.Enumerate())?.IpText ?? "", TimeSpan.FromSeconds(8)) : null;
    var nat = await natTask;
    var outside = NatCheck.ClassifyOutside(upnpReport?.ExternalIp ?? "", nat.Public?.Address.ToString() ?? "");
    Console.WriteLine($"nat={nat.Kind} answered={nat.Answered}/{nat.Asked} partyPort={nat.PartyPort} portChanged={nat.PortChanged} upnp={upnpReport?.State} outside={outside}");
    Console.WriteLine($"gateway identified={NetworkMemory.GatewayMac() != null}");
    Console.WriteLine("question: " + (HostCheck.Question(nat.Kind, false, false)?.Text ?? "none (host directly)"));
    await UpnpCheck.WaitIdleAsync(TimeSpan.FromSeconds(10));
    return;
}
// --upnp-live <port>: the UPnP check against this network's real router (maps the port for a few seconds, removes it again).
if (args.Length == 2 && args[0] == "--upnp-live")
{
    Environment.Exit(await UpnpTests.Live(int.Parse(args[1])));
    return;
}
// --firewall-script <port> <exe>: prints FirewallFix's script for that exe (tools/firewall-block-check.ps1 runs it).
if (args.Length == 3 && args[0] == "--firewall-script")
{
    Console.Write(FirewallFix.Script(int.Parse(args[1]), args[2]));
    return;
}

var socketGuard = new SocketGuard();

static void Check(bool condition, string message)
{
    if (!condition) throw new InvalidOperationException(message);
}

{
    // Pending rows are additions only; their wire payload keeps copies and newly made gems separate.
    var pendingAdds = new List<BloodborneLauncher.Views.SaveEditorAddDialog.Pick>
    {
        new(4, 100, "Goods", 7), new(0, 200, "Weapon", 1), new(1, 300, "Armor", 1),
        new(8, 400, "Rune", 1), new(2, 0, "Gem", 1, 2, [new(500, "Effect"), new(501, "Effect")])
    };
    var pendingGem = new BloodborneLauncher.Views.ItemRow(new SaveEditor.Item
        { Kind = "gem", Count = 1, Gem = new(0xf0000001L, 1, 1, 0, false, []) }, () => { }, removePending: () => { });
    var pendingCopies = new List<BloodborneLauncher.Views.ItemRow> { pendingGem, pendingGem };
    System.Text.Json.JsonElement PendingJson() => System.Text.Json.JsonSerializer.SerializeToElement(
        BloodborneLauncher.Views.SaveEditorWindow.BuildPendingPayload(pendingAdds, pendingCopies), SaveEditor.Json);
    var pendingJson = PendingJson();
    var addParts = pendingJson.GetProperty("add");
    var gemParts = pendingJson.GetProperty("add_gems");
    Check(addParts.GetArrayLength() == 3 && addParts[0].GetProperty("count").GetInt32() == 7 &&
          addParts[1].GetProperty("count").ValueKind == System.Text.Json.JsonValueKind.Null &&
          addParts[2].GetProperty("category").GetInt32() == 1 &&
          pendingJson.GetProperty("copy_gems").EnumerateArray().All(v => v.GetInt64() == 0xf0000001L) &&
          pendingJson.GetProperty("copy_gems").GetArrayLength() == 2 &&
          gemParts.GetArrayLength() == 2 && gemParts[0].EnumerateObject().Count() == 2 &&
          gemParts[0].GetProperty("type").GetInt32() == 2 && gemParts[0].GetProperty("effect").GetInt32() == 400 &&
          gemParts[1].EnumerateObject().Count() == 3 && gemParts[1].GetProperty("type").GetInt32() == 1 &&
          gemParts[1].GetProperty("shape").GetInt32() == 2 &&
          gemParts[1].GetProperty("effects").EnumerateArray().Select(v => v.GetInt32()).SequenceEqual(new[] { 500, 501 }),
          "Pending adds, copies and new gems payload");
    Check(pendingGem.IsPending && pendingGem.Changed && !pendingGem.GemChanged && !pendingGem.CountChanged &&
          !pendingGem.LevelChanged && !pendingGem.CanEditGem && !pendingGem.CopyGemCommand.CanExecute(null),
          "Pending rows cannot edit existing instances");
    pendingAdds.RemoveAt(0); pendingAdds.RemoveAt(2); pendingCopies.RemoveAt(0);
    pendingJson = PendingJson();
    Check(pendingJson.GetProperty("add").GetArrayLength() == 2 &&
          pendingJson.GetProperty("copy_gems").GetArrayLength() == 1 &&
          pendingJson.GetProperty("add_gems").GetArrayLength() == 1,
          "Removed pending entries stay out of the payload");

    Console.WriteLine("PASS: pending add/copy/gem payload and removal");
}

var settings = new LauncherSettings();
settings.Set("party_mode", "host");
settings.Set("party_name", "Host_Test");
settings.Set("party_port", "47890");
settings.Set("party_max", "4");
settings.PartyPassword = "test secret";
var env = new Dictionary<string, string> { ["BB_UPSCALER"] = "dlss", ["BB_HDR"] = "1", ["BB_DRAW_AHEAD"] = "2", ["BB_ONLINE"] = "1", ["BB_PARTY_RESTARTED"] = "1", ["BB_PARTY_AUTOCONTINUE"] = "1" };
SeamlessSettings.Apply(settings, env);
Check(SeamlessSettings.Validate(settings) == null, "Valid host rejected");
settings.PartyPassword = "";
Check(SeamlessSettings.Validate(settings) == null, "Host without a password rejected");
settings.PartyPassword = " \t ";
Check(SeamlessSettings.Validate(settings) != null, "Host with a whitespace password accepted");
settings.PartyPassword = "test secret";
Check(env["BB_PARTY"] == "host" && env["BB_PARTY_MAX"] == "4", "Host setup missing");
Check(env["BB_PARTY_PASSWORD"] == "test secret", "Password did not reach runtime");
Check(env["BB_ONLINE"] == "0" && env["BB_PARTY_SAVE"] == "separate", "Network ownership or save isolation missing");
Check(env["BB_UPSCALER"] == "dlss" && env["BB_HDR"] == "1" && env["BB_DRAW_AHEAD"] == "2", "Base renderer options changed");
// The game's co-op switches come from bbport.ini (where the in-game menu changes them): a launcher
// variable would undo an in-game change at the next start. Only the launcher's own switches go out.
Check(!env.ContainsKey("BB_PARTY_ITEMS") && !env.ContainsKey("BB_PARTY_PROGRESS") && !env.ContainsKey("BB_PARTY_GUEST_INSIGHT") && !env.ContainsKey("BB_PARTY_RENDEZVOUS")
      && env["BB_PARTY_RESTART"] == "1", "The game's co-op switches were passed as variables, or the restart switch is missing");
var debugSettings = new LauncherSettings();
var debugEnv = GameEnvironment.Build(debugSettings);
Check(debugEnv["BB_BOSS_LOG"] == "0" && debugEnv["BB_PARTY_PERF"] == "0", "New diagnostic logs must default off");
debugSettings.Set("boss_log", true);
debugSettings.Set("party_perf", true);
debugEnv = GameEnvironment.Build(debugSettings);
Check(debugEnv["BB_BOSS_LOG"] == "1" && debugEnv["BB_PARTY_PERF"] == "1", "Enabled diagnostic logs missing");
Check(!debugEnv.ContainsKey("BB_PARTY_GLYPH_LIST") && !debugEnv.ContainsKey("BB_SAVE_COMMIT_ASYNC"),
    "INI switches must not be overridden by launcher variables");
// 0.8.3 switches: the loading log is an environment switch (unset when off); cheat watch and Absolution are bbport.ini
// keys the engine reads (default off), never passed as variables and neither a host rule nor a start-up rule.
Check(!debugEnv.ContainsKey("BB_LOAD_TRACE"), "The loading log must default off (variable unset)");
debugSettings.Set("load_trace", true);
Check(GameEnvironment.Build(debugSettings)["BB_LOAD_TRACE"] == "1", "The loading log switch did not reach the environment");
debugSettings.Set("load_trace", false);
Check(!GameEnvironment.Build(debugSettings).ContainsKey("BB_LOAD_TRACE"), "The loading log stayed on in the environment after switching it off");
Check(!debugEnv.ContainsKey("BB_PARTY_CHEAT_WATCH") && !debugEnv.ContainsKey("BB_ABSOLUTION"), "Cheat watch and Absolution must come from bbport.ini, not variables");
Check(!SeamlessSettings.GameSwitches.Any(o => o.Key is "party_cheat_watch" or "absolution") &&
    !SeamlessSettings.OwnSwitches.Any(o => o is "party_cheat_watch" or "absolution") &&
    !SeamlessSettings.StartupRules.Any(o => o.Key is "party_cheat_watch" or "absolution"), "Cheat watch and Absolution are neither host rules nor start-up rules");
Check(!SeamlessSettings.OwnSwitches.Contains("party_glyph_list") &&
    !SeamlessSettings.StartupRules.Any(o => o.Key == "party_glyph_list"), "Glyph list must stay outside save and host start-up rules");
var moveSettings = new LauncherSettings();
moveSettings.Set("party_items", false);
moveSettings.Set("party_story", true);
moveSettings.Set("party_guest_insight", "full");
moveSettings.Set("party_rendezvous", true);
var moveIni = new IniFile();
moveIni.Set("party_story", "0");  // changed in the game already: kept
Check(SeamlessSettings.MoveToIni(moveSettings, moveIni) && moveIni.Raw("party_items") == "0" && moveIni.Raw("party_story") == "0"
      && moveIni.Raw("party_guest_insight") == "full" && moveIni.Raw("party_rendezvous") == "1" && moveIni.Raw("party_progress") == null,
      "An older launcher's co-op switches did not move to bbport.ini as they were");
Check(!SeamlessSettings.MoveToIni(moveSettings, moveIni), "The co-op switches moved to bbport.ini a second time");
Check(env["BB_PARTY_AUTOCONTINUE"] == "0" && env["BB_PARTY_RESTARTED"] == "0", "Manual launch inherited automated Continue");
// The map button shares Options / Start on purpose (held: the map): moving either never swaps the
// other, and Restore puts the map back on Start.
var padIni = new IniFile();
Check(PadMap.First(padIni, "map") == "start" && PadMap.MapButtonShared(padIni), "The map is not on a held Options / Start by default");
PadMap.Assign(padIni, "map", "paddle1");
Check(PadMap.First(padIni, "options") == "start" && !PadMap.MapButtonShared(padIni), "Moving the map changed Options, or a button of its own reads as shared");
PadMap.Assign(padIni, "map", "back");
Check(PadMap.Get(padIni, "touchpad").SequenceEqual(new[] { "touchpad" }) && PadMap.Get(padIni, "ping").Contains("back") && !PadMap.MapButtonShared(padIni), "The map on Back changed the touchpad or Ping, or reads as shared with a game input");
PadMap.Assign(padIni, "options", "y");
Check(PadMap.First(padIni, "map") == "back" && PadMap.First(padIni, "triangle") == "start", "Moving Options moved the map");
PadMap.Reset(padIni, "map");
Check(padIni.Raw("pad.map") == null && PadMap.First(padIni, "map") == "start", "Restoring the map button left it off Start");
Check(InputMap.Controls.Single(c => c.Name == "map").Default == "M", "The map's key is not M by default");
var menuNames = new[] { "confirm", "back", "menu_l1", "menu_r1", "menu_l2", "menu_r2" };
Check(InputMap.Controls.Where(InputMap.MenuOnly).Select(c => c.Name).Order().SequenceEqual(menuNames.Order()), "Menu-only actions changed");
Check(new[] { "menu_l1", "menu_r1", "menu_l2", "menu_r2" }.All(n => InputMap.Controls.Any(c => c.Name == n)), "A menu shoulder action is missing");
var emptyDefault = InputMap.Controls.Single(c => c.Name == "menu_l1");
var emptyIni = new IniFile();
Check(Bindings.Get(emptyIni, emptyDefault).Count == 0 && Bindings.IsDefault(emptyIni, emptyDefault), "An empty default did not read as unbound");
Bindings.ResetAll(emptyIni);
Check(emptyIni.Raw(Bindings.IniKey(emptyDefault)) == "none" && Bindings.Get(emptyIni, emptyDefault).Count == 0, "Reset did not store an empty default as none");
// The optional lighting rows write the keys the engine reads (bbport_settings.h Effects[10..19]), all off; ray tracing is the last.
var lightingKeys = new[] { "effect_gtao", "effect_modern_ssr", "effect_pom_cavity", "effect_contact_shadows", "effect_pcss",
    "effect_gi", "effect_volumetric_light", "effect_point_fog", "effect_point_shadows", "effect_ray_tracing" };
Check(Choices.Effects.Skip(Choices.FirstLightingEffect).Select(e => e.Key).SequenceEqual(lightingKeys), "The lighting rows are not the engine's, in order");
Check(Choices.Effects.Skip(Choices.FirstLightingEffect).All(e => !e.Default && !string.IsNullOrWhiteSpace(e.Hint)), "A lighting row is on by default or has no hint");
Check(Choices.Effects[^1].Key == "effect_ray_tracing" && Choices.Effects.Count(e => e.Key == "effect_ray_tracing") == 1,
    "The ray tracing row is not the last lighting row, or is there twice");
Check(Choices.Effects[Choices.FirstLightingEffect - 1].Key == "debug_menu", "The first lighting index moved");
var lightingIni = new IniFile();
foreach (var key in lightingKeys) lightingIni.Set(key, "1");
lightingIni.Set("graphics_ao_quality", "1");
lightingIni.Set("graphics_point_fog_falloff", "1");
Check(!lightingIni.Flag("graphics_smooth_normals") && !string.IsNullOrWhiteSpace(Choices.SmoothNormalsHint), "Smooth normals is on without its key, or has no hint");
lightingIni.Set("graphics_smooth_normals", "1");
Check(lightingIni.Flag("graphics_smooth_normals") && lightingIni.Raw("graphics_smooth_normals") == "1", "The smooth normals key was not written");
Check(lightingKeys.All(k => lightingIni.Raw(k) == "1") && lightingIni.Raw("graphics_ao_quality") == "1" && lightingIni.Get("graphics_point_fog_falloff") == "1",
    "The lighting keys were not written");
Check(Choices.AoQualities.Select(c => c.Value).SequenceEqual(new[] { "0", "1" }) && Choices.PointFogFalloff.Select(c => c.Value).SequenceEqual(new[] { "0", "1" }),
    "The lighting choices' values changed");
Check(EngineSwitches.All.Any(s => s.Env == "BB_VOLUMETRIC_STEADY" && s.Default == "1") && EngineSwitches.All.Any(s => s.Env == "BB_POINT_FOG_STEADY" && s.Default == "1"),
    "The steady lighting switches are missing or off by default");
var commands = System.IO.Path.Combine(System.IO.Path.GetTempPath(), "seamless-stop-" + Guid.NewGuid());
System.IO.Directory.CreateDirectory(commands);
try
{
    SeamlessSession.PostCommand(commands, "quit");
    var stop = new GameCommandFake(commands).Poll();
    Check(stop.Count == 1 && (string?)stop[0]["action"] == "quit", "Graceful stop command missing");
    Check(!System.IO.File.Exists(System.IO.Path.Combine(commands, "party_command.json.tmp")), "Stop command was not committed");
}
finally { System.IO.Directory.Delete(commands, true); }
settings.Set("party_restart", false);
SeamlessSettings.Apply(settings, env);
Check(env["BB_PARTY_RESTART"] == "0", "Disabled launcher switch ignored");
settings.Set("party_mode", "join");
Check(SeamlessSettings.Validate(settings) != null, "Empty join target accepted");
settings.Set("party_code", "127.0.0.1:47890");
// A guest's password is the one remembered for the host it joins, never the hosting password.
Check(settings.JoinPassword("127.0.0.1:47890") == "", "Join took the hosting password");
settings.SetJoinPassword(" 127.0.0.1:47890 ", "join secret");
Check(SeamlessSettings.Validate(settings) == null, "Valid join target rejected");
SeamlessSettings.Apply(settings, env);
Check(env["BB_PARTY_PASSWORD"] == "join secret" && settings.PartyPassword == "test secret", "Join used the hosting password, or changed it");
settings.Set("party_code", "10.0.0.2:9307");
Check(settings.JoinPassword("10.0.0.2:9307") == "", "Another host's password was reused");
settings.Set("party_code", "127.0.0.1:47890");
settings.SetJoinPassword("127.0.0.1:47890", "");
Check(SeamlessSettings.Validate(settings) == null, "Join without a password (open party) rejected");
settings.SetJoinPassword("127.0.0.1:47890", "join secret");
settings.Set("party_port", "65536");
Check(SeamlessSettings.Validate(settings) != null, "Invalid port accepted");
settings.Set("party_port", "47890");
settings.Set("party_name", "bad name");
Check(SeamlessSettings.Validate(settings) == null && settings.Str("party_name") == "bad_name", "Stored name was not repaired");
Check(SeamlessSettings.SanitizeName("a b!é中_-9") == "a_b____-9", "Name sanitizer allowed invalid characters");
Check(SeamlessSettings.SanitizeName("abcdefghijklmnopq") == "abcdefghijklmnop"
    && SeamlessSettings.SanitizeName("") == "", "Name sanitizer length bounds failed");
settings.Set("party_name", "你好世界");
var hunter = SeamlessSettings.Name(settings);
Check(System.Text.RegularExpressions.Regex.IsMatch(hunter, "^hunter_[0-9]{4}$") && settings.Str("party_name") == hunter && SeamlessSettings.Validate(settings) == null,
    "A name without Latin letters did not become hunter_NNNN");
Check(SeamlessSettings.HasLatin("a__") && SeamlessSettings.HasLatin("_9") && !SeamlessSettings.HasLatin("___-") && !SeamlessSettings.HasLatin(""), "HasLatin is wrong");
settings.Set("party_name", "");
Check(SeamlessSettings.Name(settings).Length is > 0 and <= 16, "Empty name did not get a default");
Check(System.Text.RegularExpressions.Regex.IsMatch(settings.Str("party_name"), "^Hunter-[0-9a-f]{4}$"), "The default name is not Hunter-xxxx");
Check(SeamlessSettings.IsUserDerivedName("Some_User-0a1f", "Some User") && SeamlessSettings.IsUserDerivedName("averyverylo-ffff", "averyverylongname") &&
      !SeamlessSettings.IsUserDerivedName("Some_User", "Some User") && !SeamlessSettings.IsUserDerivedName("Hunter-0a1f", "Hunter") &&
      !SeamlessSettings.IsUserDerivedName("Other-0a1f", "Some User"), "Names made from the Windows user name are not recognised");
var userStem = SeamlessSettings.SanitizeName(Environment.UserName);
userStem = userStem[..Math.Min(11, userStem.Length)];
if (userStem != "Hunter")
{
    settings.Set("party_name", userStem + "-12ab");
    Check(SeamlessSettings.NameIsUnset(settings) && !SeamlessSettings.Name(settings).StartsWith(userStem + "-") && !SeamlessSettings.NameIsUnset(settings),
        "A stored name made from the Windows user name was kept");
}
{
    LobbyGame Lobby(string name, int players = 1, bool password = false, string build = "test-hash") =>
        new() { Name = name, Players = players, Max = 2, Password = password, Build = build, Own = false, Ip = 0, Port = 9307 };
    var games = new[] { Lobby("full", 2), Lobby("open1"), Lobby("locked", password: true), Lobby("wrong", build: "other"), Lobby("open2") };
    var all = LobbyListRules.Apply(games, "test-", false, false, false);
    Check(string.Join(",", all.Games.Select(g => g.Name)) == "open1,open2,full,locked,wrong"
        && all.Total == 5 && all.Hidden == 0, "Lobby ordering was not stable");
    var defaults = LobbyListRules.Apply(games, "test-", true, true, false);
    Check(defaults.Games.Count == 3 && defaults.Hidden == 2 && defaults.Total == 5, "Default lobby filters/count failed");
    var unlocked = LobbyListRules.Apply(games, "test-", true, true, true);
    Check(unlocked.Games.Count == 2 && unlocked.Hidden == 3, "Password filter failed");
    Check(LobbyListRules.Apply(Array.Empty<LobbyGame>(), "test-", true, true, true).Total == 0, "Empty lobby count failed");
    Check(LobbyListRules.Apply(games.Take(1), "test-", true, false, false).Hidden == 1, "All-hidden count failed");
}
Check(NightwatchVpn.SignUpRetrySeconds(null, "minutes left 901") == 54060
    && NightwatchVpn.SignUpRetrySeconds(null, "retry in 12 minutes") == 720
    && NightwatchVpn.SignUpRetrySeconds(61.1, "minutes left 901") == 62
    && NightwatchVpn.SignUpRetrySeconds(null, "invalid") == 3600, "VPN retry time parsing failed");
Check(NightwatchVpn.FormatSignUpLimit(54060) == "Sign-up limit reached, try again in about 16 hours. Ask in the Nightwatch Discord if this keeps happening."
    && NightwatchVpn.FormatSignUpLimit(61).Contains("2 minutes.")
    && NightwatchVpn.FormatSignUpLimit(3600).Contains("1 hours.")
    && NightwatchVpn.FormatSignUpLimit(0).Contains("1 minutes."), "VPN rate limit rounding failed");
Console.WriteLine("PASS: lobby filters/order/counts, player name sanitizer, VPN sign-up limit formatting");
settings.Set("party_mode", "");
settings.PartyPassword = "";
Check(SeamlessSettings.Validate(settings) == null, "Single player without a password rejected");
settings.PartyPassword = "test secret";
SeamlessSettings.Apply(settings, env);
Check(env["BB_PARTY"] == "off", "Single-player mode still enables party code");
// Updater: a package file it cannot replace stops the update before the launcher and
// package.json (the installed engine ID) are touched, so a half-copied engine is never called current.
// Session logs: each start archives the last one to logs\sessions (newest 10 kept); a crash's log
// no longer disappears after two more starts.
var logsDir = System.IO.Path.Combine(System.IO.Path.GetTempPath(), "seamless-logs-" + Guid.NewGuid());
System.IO.Directory.CreateDirectory(logsDir);
var lastLog = System.IO.Path.Combine(logsDir, "last_session.log");
var firstEnd = new DateTime(2026, 10, 23, 2, 0, 0);
for (var i = 0; i < 12; i++)
{
    System.IO.File.WriteAllText(lastLog, "session " + i);
    System.IO.File.SetLastWriteTime(lastLog, firstEnd.AddMinutes(i));
    GameRunner.ArchiveSessionLog(lastLog, GameRunner.KeptSessionLogs);
}
System.IO.File.WriteAllText(lastLog, "same second");
System.IO.File.SetLastWriteTime(lastLog, firstEnd.AddMinutes(11));
GameRunner.ArchiveSessionLog(lastLog, 20);
var archived = System.IO.Directory.GetFiles(System.IO.Path.Combine(logsDir, "sessions")).Select(System.IO.Path.GetFileName).OrderBy(n => n, StringComparer.Ordinal).ToArray();
Check(archived.Length == 11 && archived[0] == "session-20261023-020200.log", "Session log archive kept the wrong logs: " + string.Join(", ", archived));
Check(archived.Contains("session-20261023-021100-2.log") && System.IO.File.ReadAllText(System.IO.Path.Combine(logsDir, "sessions", "session-20261023-021100.log")) == "session 11",
    "Two sessions ending in the same second overwrote each other");
System.IO.Directory.Delete(logsDir, true);
var copyPackage =typeof(Updater).GetMethod("CopyPackage", System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Static)!;
var update = System.IO.Path.Combine(System.IO.Path.GetTempPath(), "seamless-update-" + Guid.NewGuid());
var newPackage = System.IO.Path.Combine(update, "new");
var installed = System.IO.Path.Combine(update, "installed");
foreach (var (folder, text) in new[] { (newPackage, "new"), (installed, "old") })
{
    System.IO.Directory.CreateDirectory(System.IO.Path.Combine(folder, "engine", "out"));
    foreach (var name in new[] { "Nightwatch Co-op.exe", "package.json", @"engine\out\libiconv-2.dll", @"engine\out\bb-probe.exe" })
        System.IO.File.WriteAllText(System.IO.Path.Combine(folder, name), text);
}
var installedExe = System.IO.Path.Combine(installed, "Nightwatch Co-op.exe");
string Read(string name) => System.IO.File.ReadAllText(System.IO.Path.Combine(installed, name));
try
{
    using (new System.IO.FileStream(System.IO.Path.Combine(installed, @"engine\out\libiconv-2.dll"), System.IO.FileMode.Open, System.IO.FileAccess.Read, System.IO.FileShare.Read))
    {
        var failed = false;
        try { copyPackage.Invoke(null, new object[] { newPackage, installed, installedExe, new List<string>() }); }
        catch (System.Reflection.TargetInvocationException) { failed = true; }
        Check(failed, "A locked engine file did not stop the update");
        Check(Read("Nightwatch Co-op.exe") == "old" && Read("package.json") == "old", "A failed update replaced the launcher or package.json");
    }
    copyPackage.Invoke(null, new object[] { newPackage, installed, installedExe, new List<string>() });
    Check(Read(@"engine\out\libiconv-2.dll") == "new" && Read("package.json") == "new" && Read("Nightwatch Co-op.exe") == "new", "A clean update did not replace everything");
}
finally { System.IO.Directory.Delete(update, true); }

// SDL3.dll (the Controls tab's) keeps out\libiconv-2.dll open while loaded: after SDL_Quit and
// FreeLibrary, as SdlPad.Unload does, the file can be replaced again. Needs MSYS2's copies.
var msysSdl = @"C:\msys64\clang64\bin";
if (System.IO.File.Exists(System.IO.Path.Combine(msysSdl, "SDL3.dll")) && System.IO.File.Exists(System.IO.Path.Combine(msysSdl, "libiconv-2.dll")))
{
    var sdlDir = System.IO.Path.Combine(System.IO.Path.GetTempPath(), "seamless-sdl-" + Guid.NewGuid());
    System.IO.Directory.CreateDirectory(sdlDir);
    foreach (var name in new[] { "SDL3.dll", "libiconv-2.dll" })
        System.IO.File.Copy(System.IO.Path.Combine(msysSdl, name), System.IO.Path.Combine(sdlDir, name));
    var iconv = System.IO.Path.Combine(sdlDir, "libiconv-2.dll");
    var lib = System.Runtime.InteropServices.NativeLibrary.Load(System.IO.Path.Combine(sdlDir, "SDL3.dll"));
    var init = System.Runtime.InteropServices.Marshal.GetDelegateForFunctionPointer<SdlInit>(System.Runtime.InteropServices.NativeLibrary.GetExport(lib, "SDL_InitSubSystem"));
    var quit = System.Runtime.InteropServices.Marshal.GetDelegateForFunctionPointer<SdlQuit>(System.Runtime.InteropServices.NativeLibrary.GetExport(lib, "SDL_Quit"));
    init(0x2000);
    var locked = false;
    try { System.IO.File.Copy(System.IO.Path.Combine(msysSdl, "libiconv-2.dll"), iconv, true); } catch (System.IO.IOException) { locked = true; } catch (UnauthorizedAccessException) { locked = true; }
    Check(locked, "Loaded SDL3.dll did not lock libiconv-2.dll (the test no longer shows the update failure)");
    quit();
    System.Runtime.InteropServices.NativeLibrary.Free(lib);
    System.IO.File.Copy(System.IO.Path.Combine(msysSdl, "libiconv-2.dll"), iconv, true);
    System.IO.Directory.Delete(sdlDir, true);
}

// The map's input with the 1.09 update beside a 1.0 game: the update's eboot and sce_sys, the game's
// dvdroot through a junction, and the game folder left as it was. A path with a space on purpose.
{
    var maps = System.IO.Path.Combine(System.IO.Path.GetTempPath(), "seamless map " + Guid.NewGuid());
    var game = System.IO.Path.Combine(maps, "CUSA03173");
    var upd = System.IO.Path.Combine(maps, "CUSA03173-patch");
    var root = System.IO.Path.Combine(maps, "root");
    System.IO.Directory.CreateDirectory(System.IO.Path.Combine(game, "dvdroot_ps4", "event"));
    System.IO.Directory.CreateDirectory(System.IO.Path.Combine(game, "sce_sys"));
    System.IO.Directory.CreateDirectory(System.IO.Path.Combine(upd, "sce_sys"));
    System.IO.Directory.CreateDirectory(root);
    System.IO.File.WriteAllText(System.IO.Path.Combine(game, "eboot.bin"), "1.00");
    System.IO.File.WriteAllText(System.IO.Path.Combine(game, "sce_sys", "param.sfo"), "1.00");
    System.IO.File.WriteAllText(System.IO.Path.Combine(game, "dvdroot_ps4", "event", "m.dcx"), "map");
    System.IO.File.WriteAllText(System.IO.Path.Combine(upd, "eboot.bin"), "1.09");
    System.IO.File.WriteAllText(System.IO.Path.Combine(upd, "sce_sys", "param.sfo"), "1.09");
    var input = MapPrep.PrepareInput(game, root, out _);
    Check(input != game, "Map did not use the update beside the 1.0 game");
    Check(System.IO.File.ReadAllText(System.IO.Path.Combine(input, "eboot.bin")) == "1.09", "Map input has the 1.0 eboot");
    Check(System.IO.File.ReadAllText(System.IO.Path.Combine(input, "sce_sys", "param.sfo")) == "1.09", "Map input has the 1.0 param.sfo");
    Check(System.IO.File.Exists(System.IO.Path.Combine(input, "dvdroot_ps4", "event", "m.dcx")), "Map input lost the game's dvdroot");
    MapPrep.RemoveInput(input);
    Check(!System.IO.Directory.Exists(input), "Map input was not removed");
    Check(System.IO.File.Exists(System.IO.Path.Combine(game, "dvdroot_ps4", "event", "m.dcx")), "Removing the map input deleted the game's dvdroot");
    Check(System.IO.File.ReadAllText(System.IO.Path.Combine(game, "eboot.bin")) == "1.00", "The game folder's eboot was changed");
    MapPrep.RemoveInput(game);
    Check(System.IO.File.Exists(System.IO.Path.Combine(game, "dvdroot_ps4", "event", "m.dcx")), "Removing a map input deleted a game folder");
    System.IO.Directory.Delete(maps, true);
    var plain = System.IO.Path.Combine(System.IO.Path.GetTempPath(), "seamless map plain " + Guid.NewGuid());
    System.IO.Directory.CreateDirectory(plain);
    Check(MapPrep.PrepareInput(plain, root, out _) == plain, "Without an update the map reads the game folder itself");
    System.IO.Directory.Delete(plain, true);
}

// Start-up rules (0.7.5): the host refuses a guest whose values differ from its own and names its values; the
// launcher reads them back from the refusal (exact engine strings, JoinRulesTag) and takes them.
{
    Check(SeamlessSettings.StartupValue("party_guest_insight", "0") == "0" && SeamlessSettings.StartupValue("party_full_rewards", "bogus") == "1",
          "Start-up rule values not as the host compares them");
    var refusal = SeamlessSettings.StartupRulesFromRefusal("host refused: set \"Guests use lamps\" like the host (host: off, yours: on), " +
        "set \"Guests can use Hunter's Mark\" like the host (host: off, yours: on), set \"Full rewards for guests\" like the host (host: off, yours: on), " +
        "set \"Insight for bosses\" like the host (host: Full bonus, yours: Same as the host), set \"Party starts\" like the host (host: Right away, yours: After the prologue)");
    Check(refusal.Count == 5 && refusal["party_guest_lamps"] == "0" && refusal["party_guest_mark"] == "0" && refusal["party_full_rewards"] == "0"
          && refusal["party_guest_insight"] == "full" && refusal["party_start"] == "immediate", "Host refusal start-up rules not parsed");
    var example = SeamlessSettings.StartupRulesFromRefusal("host refused: version mismatch with the host (...): set \"Guests use lamps\" like the host (host: off, yours: on), " +
        "set \"Insight for bosses\" like the host (host: Full bonus, yours: Same as the host): the launcher's Party Rules tab or System > Party rules in the game, then restart the game");
    Check(example.Count == 2 && example["party_guest_lamps"] == "0" && example["party_guest_insight"] == "full", "Host refusal example not parsed");
    var defaults = SeamlessSettings.StartupRulesFromRefusal("set \"Guests use lamps\" like the host (host: on, yours: off), " +
        "set \"Guests can use Hunter's Mark\" like the host (host: on, yours: off), set \"Full rewards for guests\" like the host (host: on, yours: off), " +
        "set \"Insight for bosses\" like the host (host: Same as the host, yours: Full bonus), set \"Party starts\" like the host (host: After the prologue, yours: Right away), " +
        "set \"Key items for every player\" like the host (host: on, yours: off)");
    Check(defaults.Count == 6 && SeamlessSettings.StartupRules.All(r => defaults[r.Key] == r.Default), "Default host rule values not parsed");
    var insight = SeamlessSettings.StartupRulesFromRefusal("set \"Insight for bosses\" like the host (host: Game's own (+1), yours: Full bonus)");
    Check(insight.Count == 1 && insight["party_guest_insight"] == "0", "Game's own Insight not parsed");
    Check(SeamlessSettings.StartupRulesFromRefusal("set \"Unknown rule\" like the host (host: on, yours: off), " +
        "set \"Guests use lamps\" like the host (host: unknown, yours: on)").Count == 0, "Unknown host rule or value accepted");
    Check(SeamlessSettings.StartupRulesFromRefusal(null).Count == 0 && SeamlessSettings.StartupRulesFromRefusal("").Count == 0
          && SeamlessSettings.StartupRulesFromRefusal("host refused: different version").Count == 0, "Rules found without refusal clauses");
    Check(refusal.Concat(example).Concat(defaults).Concat(insight).All(r => SeamlessSettings.StartupValue(r.Key, r.Value) == r.Value),
        "Parsed host rules do not round-trip through StartupValue");

    var guest = new LauncherSettings();
    guest.Set("party_mode", "join");
    var guestIni = new IniFile();
    var refused = new SeamlessSession.Status("guest", "error", "host refused: version mismatch with the host (yours 1): " +
        "set \"Guests use lamps\" like the host (host: off, yours: on), set \"Party starts\" like the host (host: Right away, yours: After the prologue)" +
        ": the launcher's Party Rules tab or System > Party rules in the game, then restart the game", "", "", "", "", Array.Empty<SeamlessSession.Member>());
    Check(SeamlessSettings.TakeHostStartupRules(guest, guestIni, refused).SequenceEqual(new[] { "party_guest_lamps", "party_start" }) && guestIni.Raw("party_guest_lamps") == "0" && guest.Str("party_start") == "immediate",
          "The host's start-up rules were not taken from its refusal");
    Check(SeamlessSettings.TakeHostStartupRules(guest, guestIni, refused).Count == 0, "Taking the host's start-up rules again counted as a change");
    Check(SeamlessSettings.TakeHostStartupRules(guest, guestIni, refused with { role = "host" }).Count == 0 &&
          SeamlessSettings.TakeHostStartupRules(guest, guestIni, null).Count == 0, "Start-up rules taken outside a refused guest");
    guest.Set("party_mode", "host");
    Check(SeamlessSettings.TakeHostStartupRules(guest, new IniFile(), refused).Count == 0, "Start-up rules taken in Host mode");
}

// Host over a VPN (0.7.5 party_vpn) and the discovery adapter rule: the launcher repeats the game's adapter choice.
{
    NetAdapter Nic(string name, string ip, string mask = "255.255.255.0", bool gateway = false, bool physical = false) =>
        new(name, NetworkRoute.Parse(ip), NetworkRoute.Parse(mask), Gateway: gateway, Physical: physical);
    var lan = Nic("Ethernet / Realtek PCIe GbE", "192.168.1.20", gateway: true, physical: true);
    var radmin = Nic("Radmin VPN / Radmin VPN Ethernet Adapter", "26.10.20.30", "255.0.0.0");
    var hamachi = Nic("Hamachi / LogMeIn Hamachi Virtual Ethernet Adapter", "25.4.5.6", "255.0.0.0");
    var tailscale = Nic("Tailscale / Tailscale Tunnel", "100.101.102.103", "255.192.0.0");
    var zerotier = Nic("ZeroTier One / ZeroTier Virtual Port", "10.147.17.5", "255.255.255.0");
    var nord = Nic("NordLynx / NordLynx Tunnel", "10.5.0.2", "255.255.0.0");
    var hyperv = Nic("vEthernet (Default Switch) / Hyper-V Virtual Ethernet Adapter", "172.20.0.1", "255.255.240.0");
    var pub = Nic("Ethernet / Realtek PCIe GbE", "84.20.5.9", gateway: true, physical: true);
    Check(NetworkRoute.KindOf(radmin) == VpnKind.Radmin && NetworkRoute.KindOf(tailscale) == VpnKind.Tailscale && NetworkRoute.KindOf(nord) == VpnKind.Other && NetworkRoute.KindOf(lan) == VpnKind.None, "VPN kinds");
    // A virtual adapter whose name says nothing is told by its address range.
    Check(NetworkRoute.KindOf(Nic("Local Area Connection 3 / TAP-Windows Adapter V9", "26.1.1.1", "255.0.0.0")) == VpnKind.Radmin, "A TAP adapter in 26/8 is Radmin");
    var all = new[] { lan, zerotier, hamachi, nord, tailscale, radmin, hyperv };
    Check(NetworkRoute.SelectVpn(all, "auto") == radmin && NetworkRoute.SelectVpn(all, "") == radmin, "Auto should take Radmin first");
    Check(NetworkRoute.SelectVpn(new[] { lan, nord, hamachi, tailscale }, "auto") == hamachi, "Hamachi comes before Tailscale");
    Check(NetworkRoute.SelectVpn(new[] { lan, tailscale, zerotier }, "auto") == tailscale, "Tailscale comes before ZeroTier");
    Check(NetworkRoute.SelectVpn(new[] { lan, nord }, "auto") == null, "A commercial VPN was taken without being asked");
    Check(NetworkRoute.SelectVpn(all, "off") == null && NetworkRoute.SelectVpn(all, " Off ") == null, "Off still chose a VPN");
    Check(NetworkRoute.SelectVpn(all, "zerotier") == zerotier && NetworkRoute.SelectVpn(all, "nordlynx") == nord, "A named adapter was not taken");
    Check(NetworkRoute.SelectVpn(all, "nothing like it") == null, "An unknown name chose an adapter");
    Check(NetworkRoute.HostOverOf("auto") == HostOver.Automatic && NetworkRoute.HostOverOf("") == HostOver.Automatic
          && NetworkRoute.HostOverOf(null) == HostOver.Automatic && NetworkRoute.HostOverOf("off") == HostOver.Internet
          && NetworkRoute.HostOverOf(" Off ") == HostOver.Internet && NetworkRoute.HostOverOf("Radmin VPN") == HostOver.Vpn, "Host-over segments");
    Check(NetworkRoute.VpnLabels(all).SequenceEqual(new[] { "Radmin VPN", "Hamachi", "Tailscale", "ZeroTier" }), "VPN labels order or exclusions");
    Check(NetworkRoute.VpnLabels(all.Concat(new[] { radmin, hamachi })).Count == 4, "Duplicate VPN labels");
    Check(NetworkRoute.VpnLabels(new[] { radmin with { Ip = 0 }, hamachi with { Loopback = true }, tailscale with { Tunnel = true },
        zerotier with { Ip = NetworkRoute.Parse("169.254.1.2") } }).Count == 0, "Unusable VPN labels accepted");
    Check(NetworkRoute.PrefFor(HostOver.Automatic, all, "ZeroTier") == "auto" && NetworkRoute.PrefFor(HostOver.Internet, all, "ZeroTier") == "off",
        "Automatic or Internet segment preference");
    Check(NetworkRoute.PrefFor(HostOver.Vpn, all, "ZeroTier") == "ZeroTier" && NetworkRoute.PrefFor(HostOver.Vpn, all, "auto") == "Radmin VPN"
          && NetworkRoute.PrefFor(HostOver.Vpn, new[] { lan, tailscale }, "off") == "Tailscale", "VPN segment did not keep the preference or choose the best VPN");
    Check(NetworkRoute.PrefFor(HostOver.Vpn, new[] { lan }, null) == "Radmin VPN", "VPN segment fallback without an up VPN");
    var route = NetworkRoute.Choose(all, "auto", 47890);
    Check(route is { Label: "Radmin VPN", Connected: true, Address: "26.10.20.30:47890", Vpn: true }, "VPN route: " + route);
    Check(NetworkRoute.Choose(all, "auto", 0).Address == "26.10.20.30:9307", "A missing port should be the default port");
    route = NetworkRoute.Choose(all, "off", 9307);
    Check(route is { Label: "LAN", Address: "192.168.1.20:9307", Vpn: false }, "LAN route (VPN off): " + route);
    route = NetworkRoute.Choose(new[] { hyperv, pub }, "auto", 9307);
    Check(route is { Label: "Internet", Connected: true, Address: "" }, "A public address is the Internet route, no address to share: " + route);
    Check(!NetworkRoute.Choose(Array.Empty<NetAdapter>(), "auto", 9307).Connected, "No adapter is connected");

    // 0.7.6 vpnstate: an Up adapter with an address may still belong to an offline VPN app.
    var log = "2026.10.23 19:58:26.453\tINFO\tConnected to server (17)\n" +
        "2026.10.23 19:59:19.382\tINFO\tConnected to 154680149/'x' via TcpRelay/outgoing\n" +
        "2026.10.23 21:37:57.218\tINFO\tSwitched Off\n" +
        "2026.10.23 21:37:57.219\tINFO\tDisconnected from server(code:4)\n";
    Check(NetworkRoute.VpnStateFromRadminLog(log) == "offline", "Radmin disconnect was not offline");
    Check(NetworkRoute.VpnStateFromRadminLog(log + "t\tINFO\tConnected to server (3)\n") == "online", "Last Radmin server event must win");
    Check(NetworkRoute.VpnStateFromRadminLog("t\tINFO\tConnected to 1/'x' via TcpRelay\n") == "" &&
        NetworkRoute.VpnStateFromRadminLog("") == "", "A peer event or empty Radmin log is not server status");
    Check(NetworkRoute.VpnStateFromRadminLog("Connected to server\nSwitched Off\n") == "offline" &&
        NetworkRoute.VpnStateFromRadminLog("Connected to server\nService starting\n") == "offline", "Radmin off/start events must clear online status");
    Check(NetworkRoute.VpnStateFromTailscaleJson("{\"BackendState\": \"Running\"}") == "online", "Tailscale Running");
    foreach (var state in new[] { "Stopped", "NeedsLogin", "NeedsMachineAuth", "NoState" })
        Check(NetworkRoute.VpnStateFromTailscaleJson("{\"BackendState\":\"" + state + "\"}") == "offline", "Tailscale " + state);
    Check(NetworkRoute.VpnStateFromTailscaleJson("{\"BackendState\":\"Starting\"}") == "" &&
        NetworkRoute.VpnStateFromTailscaleJson("not json") == "", "Unknown Tailscale output must give no evidence");
    Check(NetworkRoute.VpnStateFromZerotierInfo("200 info 8056c2e21c 1.12.2 ONLINE") == "online" &&
        NetworkRoute.VpnStateFromZerotierInfo("200 info 8056c2e21c 1.12.2 TUNNELED") == "online", "ZeroTier online/tunneled");
    Check(NetworkRoute.VpnStateFromZerotierInfo("200 info 8056c2e21c 1.12.2 OFFLINE") == "offline", "ZeroTier offline");
    Check(NetworkRoute.VpnStateFromZerotierInfo("missing authtoken") == "" &&
        NetworkRoute.VpnStateFromZerotierInfo("ONLINE") == "" &&
        NetworkRoute.VpnStateFromZerotierInfo("200 info unknown") == "", "Unknown ZeroTier output must give no evidence");
    long[] still = { 1380, 23, 0 };
    Check(NetworkRoute.VpnDecideOnline("online", still, still), "Vendor online must beat quiet counters");
    Check(!NetworkRoute.VpnDecideOnline("offline", still, new long[] { 1500, 24, 1 }), "Vendor offline must beat rising counters");
    Check(!NetworkRoute.VpnDecideOnline("", still, still), "Quiet counters should be offline in Automatic");
    Check(!NetworkRoute.VpnDecideOnline("", still, new long[] { 1, 1, 0 }), "Counters that decrease did not rise");
    foreach (var rising in new[] { new long[] { 1500, 23, 0 }, new long[] { 1380, 24, 0 }, new long[] { 1380, 23, 1 } })
        Check(NetworkRoute.VpnDecideOnline("", still, rising), "Each receive counter can prove online");
    Check(NetworkRoute.VpnDecideOnline("", null, null) && NetworkRoute.VpnDecideOnline("", still, null) &&
        NetworkRoute.VpnDecideOnline("", null, still), "Missing counters must be trusted");
    Check(NetworkRoute.VpnDecideOnline("", still, still, countersTrusted: false), "Named adapters trust quiet counters");
    var offRadmin = radmin with { Vendor = "offline", Rx1 = still, Rx2 = still };
    var onRadmin = radmin with { Vendor = "online" };
    var quiet = hamachi with { Rx1 = still, Rx2 = still };
    var busy = hamachi with { Rx1 = still, Rx2 = new long[] { 1500, 24, 0 } };
    Check(NetworkRoute.SelectVpn(new[] { lan, offRadmin }, "auto") == null &&
        NetworkRoute.SelectVpn(new[] { lan, offRadmin }, "radmin") == null, "Offline Radmin was selected");
    Check(NetworkRoute.SelectVpn(new[] { lan, onRadmin }, "auto") == onRadmin, "Online Radmin was skipped");
    Check(NetworkRoute.SelectVpn(new[] { lan, quiet }, "auto") == null &&
        NetworkRoute.SelectVpn(new[] { lan, busy }, "auto") == busy, "Counter evidence did not select Hamachi");
    Check(NetworkRoute.SelectVpn(new[] { lan, quiet }, "hamachi") == quiet &&
        NetworkRoute.SelectVpn(new[] { lan, hamachi }, "auto") == hamachi, "Quiet named adapter or unknown status was skipped");
    Check(!NetworkRoute.AdapterOffline(lan) && NetworkRoute.AdapterOffline(offRadmin) &&
        !NetworkRoute.AdapterOffline(nord with { Vendor = "offline", Rx1 = still, Rx2 = still }), "Offline evidence applies only to overlay VPNs");
    foreach (var pref in new[] { "auto", "radmin" })
    {
        Check(NetworkRoute.Choose(new[] { lan, offRadmin }, pref, 9307) is
            { Label: "LAN", Address: "192.168.1.20:9307", Vpn: false }, "Offline VPN must fall back to LAN");
        Check(NetworkRoute.Choose(new[] { pub, offRadmin }, pref, 9307) is
            { Label: "Internet", Address: "", Vpn: false }, "Offline VPN must fall back to Internet");
    }
    Check(NetworkRoute.OfflineVpnLabels(new[] { lan, offRadmin }, "auto").SequenceEqual(new[] { "Radmin VPN" }) &&
        NetworkRoute.OfflineVpnLabels(new[] { offRadmin }, " RADMIN ").SequenceEqual(new[] { "Radmin VPN" }), "Offline notice labels");
    Check(NetworkRoute.OfflineVpnLabels(new[] { offRadmin }, "off").Count == 0 &&
        NetworkRoute.OfflineVpnLabels(new[] { offRadmin }, "hamachi").Count == 0 &&
        NetworkRoute.OfflineVpnLabels(new[] { offRadmin with { Ip = 0 } }, "auto").Count == 0 &&
        NetworkRoute.OfflineVpnLabels(new[] { quiet }, "hamachi").Count == 0, "Offline notice must match a usable, skipped adapter and preference");

    // Discovery (party_discovery.h adapter_discovery_ok): private LAN on a real adapter, Radmin, Hamachi, ZeroTier.
    Check(NetworkRoute.DiscoveryOk(lan) && NetworkRoute.DiscoveryOk(radmin) && NetworkRoute.DiscoveryOk(hamachi) && NetworkRoute.DiscoveryOk(zerotier), "Allowed adapters refused");
    Check(!NetworkRoute.DiscoveryOk(tailscale) && !NetworkRoute.DiscoveryOk(nord) && !NetworkRoute.DiscoveryOk(hyperv) && !NetworkRoute.DiscoveryOk(pub), "Tailscale, a commercial VPN, a virtual switch or a public address was allowed");
    Check(!NetworkRoute.DiscoveryOk(lan with { Loopback = true }) && !NetworkRoute.DiscoveryOk(lan with { Tunnel = true }) && !NetworkRoute.DiscoveryOk(lan with { Ip = 0 }), "Loopback, tunnel or no address allowed");
    Check(NetworkRoute.DiscoveryOk(Nic("Radmin VPN / Radmin VPN Ethernet Adapter", "192.168.9.9")), "Radmin with a private address");
    Check(!NetworkRoute.DiscoveryOk(Nic("Radmin VPN / Radmin VPN Ethernet Adapter", "84.1.1.1")), "Radmin with a public address");
    var allowed = new[] { lan, radmin, tailscale, pub };
    Check(NetworkRoute.SourceAllowed(NetworkRoute.Parse("192.168.1.77"), allowed) && NetworkRoute.SourceAllowed(NetworkRoute.Parse("26.200.1.1"), allowed), "A host on an allowed subnet was dropped");
    Check(!NetworkRoute.SourceAllowed(NetworkRoute.Parse("192.168.2.77"), allowed) && !NetworkRoute.SourceAllowed(NetworkRoute.Parse("100.101.5.5"), allowed) &&
          !NetworkRoute.SourceAllowed(NetworkRoute.Parse("84.20.5.77"), allowed) && !NetworkRoute.SourceAllowed(NetworkRoute.Parse("8.8.8.8"), allowed), "A source outside the allowed subnets was taken");
    Check(NetworkRoute.Normalize(null) == "auto" && NetworkRoute.Normalize(" 0 ") == "off" && NetworkRoute.Normalize("Radmin") == "Radmin", "party_vpn normalisation");
    var heard = PartyDiscovery.Networks(new[] { lan, radmin, tailscale, lan with { Name = "Wi-Fi / Intel", Ip = NetworkRoute.Parse("192.168.5.2") } });
    Check(heard.Networks.SequenceEqual(new[] { "LAN", "Radmin VPN" }) && heard.Tailscale, "Join list networks or the Tailscale note");
    Check(PartyDiscovery.Networks(new[] { lan }) is { Tailscale: false, Networks: ["LAN"] }, "A LAN-only PC's join list networks");
    // A Radmin adapter stays Up with its address while the app is disconnected: the Join list's line does not name it.
    Check(PartyDiscovery.Networks(new[] { lan, offRadmin }) is { Networks: ["LAN"] } &&
        PartyDiscovery.Networks(new[] { lan, radmin with { Rx1 = still, Rx2 = still } }) is { Networks: ["LAN"] },
        "A disconnected Radmin (its log, or quiet counters) was named in the join list's line");
    Check(PartyDiscovery.Networks(new[] { lan, onRadmin with { Rx1 = still, Rx2 = still } }).Networks.SequenceEqual(new[] { "LAN", "Radmin VPN" }) &&
        PartyDiscovery.Networks(new[] { lan, busy }).Networks.SequenceEqual(new[] { "LAN", "Hamachi" }), "A connected VPN was left out of the join list's line");
    Check(!PartyDiscovery.Networks(new[] { lan, tailscale with { Vendor = "offline" } }).Tailscale, "The Tailscale note for a stopped Tailscale");
    Check(NetworkRoute.Enumerate() != null, "Enumerate failed");
}

// Party discovery (party_discovery.h): the launcher's parser rejects what the game's parse() rejects.
{
    byte[] Packet(string build = "nightwatch-coop-0.2.4-0123456789abcdef", string name = "Hunter-1a2b", string area = "Central City",
        int players = 1, int max = 3, int port = 9307, int level = 42, int flags = 1, uint id = 0xdeadbeef, int version = 1)
    {
        var bytes = new List<byte> { 0xfa, (byte)'A', (byte)version, (byte)flags, (byte)(id >> 24), (byte)(id >> 16), (byte)(id >> 8), (byte)id,
            (byte)(port >> 8), (byte)port, (byte)(level >> 8), (byte)level, (byte)players, (byte)max };
        foreach (var s in new[] { build, name, area }) { bytes.Add((byte)s.Length); bytes.AddRange(System.Text.Encoding.Latin1.GetBytes(s)); }
        return bytes.ToArray();
    }
    var good = PartyDiscovery.Parse(Packet());
    // Host-owned options (flags bit 6 + bits 2-5): option bits alone or bit 7 are junk; the row tells a guest's launch the host's values.
    Check(PartyDiscovery.Parse(Packet(flags: 4)) == null && PartyDiscovery.Parse(Packet(flags: 0x80)) == null, "Junk option flags were accepted");
    var told = PartyDiscovery.AdoptEnv(PartyDiscovery.Parse(Packet(flags: 0x40 | 4 | 32, max: 4))!);
    Check(told["BB_PARTY_MAX"] == "4" && told["BB_PARTY_GUEST_LAMPS"] == "1" && told["BB_PARTY_HEADSTONES"] == "0" &&
          told["BB_PARTY_GUEST_TALK"] == "0" && told["BB_PARTY_SHARED_DROP_ROLL"] == "1", "The host's announced options were not read");
    byte[] Rules(uint id, byte flags, byte insight) =>
        new byte[] { 0xfa, (byte)'R', 1, (byte)(id >> 24), (byte)(id >> 16), (byte)(id >> 8), (byte)id, flags, insight };
    var rules = PartyDiscovery.ParseRules(Rules(0xdeadbeef, 2 | 8 | 16, 2));
    Check(rules is { Id: 0xdeadbeef } r && r.Env["BB_PARTY_GUEST_LAMPS"] == "0" && r.Env["BB_PARTY_GUEST_MARK"] == "1" &&
          r.Env["BB_PARTY_FULL_REWARDS"] == "0" && r.Env["BB_PARTY_START"] == "immediate" && r.Env["BB_PARTY_ITEMS"] == "1" &&
          r.Env["BB_PARTY_GUEST_INSIGHT"] == "0", "The host's start-up rules datagram was not read");
    Check(PartyDiscovery.ParseRules(Rules(1, 32, 0)) == null && PartyDiscovery.ParseRules(Rules(1, 0, 3)) == null &&
          PartyDiscovery.ParseRules(Rules(1, 0, 0)[..8]) == null && PartyDiscovery.ParseRules(Rules(1, 0, 0).Append((byte)0).ToArray()) == null &&
          PartyDiscovery.Parse(Rules(1, 0, 0)) == null && PartyDiscovery.ParseMods(Rules(1, 0, 0)) == null, "A junk rules datagram was accepted");
    var withRules = PartyDiscovery.AdoptEnv(PartyDiscovery.Parse(Packet(flags: 1))!, rules!.Value.Env);
    Check(withRules["BB_PARTY_START"] == "immediate" && withRules["BB_PARTY_ITEMS"] == "1" && withRules.ContainsKey("BB_PARTY_MAX"),
          "The host's start-up rules were not told to the launch");
    var ruleBook = new PartyDiscovery.Book();
    Check(ruleBook.Feed(Rules(0xdeadbeef, 16, 1), "192.168.1.9", 100) && ruleBook.Feed(Packet(), "192.168.1.9", 100) &&
          ruleBook.Snapshot(100) is [{ Rules: { } heardRules }] && heardRules["BB_PARTY_GUEST_INSIGHT"] == "full" &&
          ruleBook.Feed(Packet(), "192.168.1.10", 100) && ruleBook.Snapshot(100).Count(p => p.Rules == null) == 1,
          "Start-up rules were not kept with their host's announcement (same address and id only)");
    Check(PartyDiscovery.AdoptEnv(PartyDiscovery.Parse(Packet(flags: 1))!).Keys.Single() == "BB_PARTY_MAX", "An announcement without options told some");
    var adopt = PartyDiscovery.ParseAdopt("# note\nBB_PARTY_MAX=4\r\nBB_PARTY_HEADSTONES=1\nBB_PARTY_MAX2=9\nBB_PARTY_GUEST_TALK=2\nPATH=x\n");
    Check(adopt.Count == 2 && adopt["BB_PARTY_MAX"] == "4" && adopt["BB_PARTY_HEADSTONES"] == "1", "party_adopt.txt accepted something unknown");
    Check(good is { Id: 0xdeadbeef, Port: 9307, Level: 42, Players: 1, Max: 3, Password: true, Name: "Hunter-1a2b", Area: "Central City" } &&
          good.Build == "nightwatch-coop-0.2.4-0123456789abcdef", "A valid announcement was not parsed");
    Check(PartyDiscovery.Parse(Packet(flags: 0))?.Password == false && PartyDiscovery.Parse(Packet(area: ""))?.Area == "", "No password flag or an empty area");
    Check(PartyDiscovery.Parse(Packet(flags: 2))?.Open == true && PartyDiscovery.Parse(Packet(flags: 0))?.Open == false && PartyDiscovery.Parse(Packet(flags: 4)) == null, "The open party flag");
    Check(PartyDiscovery.Parse(Packet(build: new string('b', 64))) != null && PartyDiscovery.Parse(Packet(name: new string('n', 16), area: new string('a', 32))) != null, "The longest strings were refused");
    Check(PartyDiscovery.Parse(Packet(players: 3, max: 3)) != null && PartyDiscovery.Parse(Packet(max: 8)) != null, "A full party or 8 slots was refused");
    var bad = new Dictionary<string, byte[]>
    {
        ["empty"] = Array.Empty<byte>(), ["short"] = Packet()[..16], ["long"] = Packet(area: new string('a', 32)).Concat(new byte[100]).ToArray(),
        ["magic"] = new byte[] { 0xfb }.Concat(Packet().Skip(1)).ToArray(), ["version"] = Packet(version: 2), ["flags"] = Packet(flags: 4),
        ["port 0"] = Packet(port: 0), ["max 0"] = Packet(players: 0, max: 0), ["max 9"] = Packet(players: 1, max: 9), ["players > max"] = Packet(players: 4, max: 3),
        ["empty name"] = Packet(name: ""), ["build 65"] = Packet(build: new string('b', 65)), ["name 17"] = Packet(name: new string('n', 17)),
        ["area 33"] = Packet(area: new string('a', 33)), ["control"] = Packet(name: "Hunter"), ["del"] = Packet(name: "Hunter"),
        ["high byte"] = Packet(name: "Hunéter"), ["trailing"] = Packet().Concat(new byte[] { 0 }).ToArray(),
        ["overrun"] = Packet()[..^3], ["no area"] = Packet()[..^(1 + "Central City".Length)],
    };
    foreach (var (why, data) in bad)
        Check(PartyDiscovery.Parse(data) == null, "A bad announcement was taken: " + why);
    var overrun = Packet(); overrun[14 + 1 + "nightwatch-coop-0.2.4-0123456789abcdef".Length] = 200;   // the name's length byte runs past the end
    Check(PartyDiscovery.Parse(overrun) == null, "A length that overruns was taken");

    Check(PartyDiscovery.BuildMatches("nightwatch-coop-0.2.4-0123456789abcdef", PartyDiscovery.BuildPrefix("0.2.4")) &&
          !PartyDiscovery.BuildMatches("nightwatch-coop-0.2.3-0123456789abcdef", PartyDiscovery.BuildPrefix("0.2.4")) &&
          !PartyDiscovery.BuildMatches("nightwatch-coop-0.2.40-abc", PartyDiscovery.BuildPrefix("0.2.4")) &&
          !PartyDiscovery.BuildMatches("0.7.5 (abc)", PartyDiscovery.BuildPrefix("0.2.4")), "Build match");
    // Betas of one version are different builds: each sees the others as another version, and the list names the beta.
    Check(PartyDiscovery.BuildMatches("nightwatch-coop-0.2.6-beta.3-0123", PartyDiscovery.BuildPrefix("0.2.6-beta.3")) &&
          PartyDiscovery.BuildMatches("nightwatch-coop-0.2.6-beta.3-", PartyDiscovery.BuildPrefix("0.2.6-beta.3")) &&
          !PartyDiscovery.BuildMatches("nightwatch-coop-0.2.6-beta.2-0123", PartyDiscovery.BuildPrefix("0.2.6-beta.3")) &&
          !PartyDiscovery.BuildMatches("nightwatch-coop-0.2.6-0123", PartyDiscovery.BuildPrefix("0.2.6-beta.3")) &&
          !PartyDiscovery.BuildMatches("nightwatch-coop-0.2.6-beta.3-0123", PartyDiscovery.BuildPrefix("0.2.6")) &&
          PartyDiscovery.BuildMatches("nightwatch-coop-0.2.6-0123", PartyDiscovery.BuildPrefix("0.2.6")), "Betas are separate builds");
    Check(VpnLobby.VersionOf("nightwatch-coop-0.2.6-beta.3-012345") == "0.2.6 beta 3" && VpnLobby.VersionOf("nightwatch-coop-0.2.6-beta.12-") == "0.2.6 beta 12" &&
          VpnLobby.VersionOf("nightwatch-coop-0.2.6-0123456789abcdef") == "0.2.6" && VpnLobby.VersionOf("nightwatch-coop-0.2.6") == "0.2.6" &&
          VpnLobby.VersionOf("0.7.5 (abc)") == "0.7.5 (abc)", "Version in the party list");
    // The longest build the VPN lobby carries (32 characters) still names the beta.
    Check("nightwatch-coop-0.2.6-beta.3-012".Length == 32 && VpnLobby.VersionOf("nightwatch-coop-0.2.6-beta.3-012") == "0.2.6 beta 3", "Beta inside the lobby's limit");
    LobbyGame Game(bool password, bool own = false) => new() { Name = "h", Players = 1, Max = 2, Password = password, Build = "b", Own = own, Ip = NetworkRoute.Parse("10.8.0.5"), Port = 9307 };
    Check(VpnLobby.Rows(new[] { Game(true), Game(false), Game(false, own: true) }).Count == 2, "A passwordless game is listed in the VPN lobby, your own is not");
    // visy 0.7.8 extended list (nwlobby type 9): flags bit 2 = the host allows invaders, then area u32, phase u8, ng u8.
    static byte[] Reply(byte type, byte flags, byte players, bool extended, byte phase = 3, byte ng = 1)
    {
        var row = new List<byte> { 10, 8, 0, 5, 0x24, 0x5b, flags, players, 2 };
        if (extended) row.AddRange(new byte[] { 0x18, 0x01, 0x00, 0x00, phase, ng });
        row.Add(1); row.Add((byte)'h'); row.Add(1); row.Add((byte)'b');
        return new byte[] { 0xfa, (byte)'L', 1, type, 0, 1, 0, 0, 1 }.Concat(row).ToArray();
    }
    var ext = VpnLobby.ParseReply(Reply(9, 1 | 4, 1, true));
    Check(ext is { } e1 && e1.Games.Count == 1 && e1.Games[0].Invaders && e1.Games[0].Password && e1.Games[0].Invadable && e1.Games[0].Port == 9307,
        "The extended lobby reply carries Allow invaders");
    Check(VpnLobby.ParseReply(Reply(9, 1 | 4, 2, true)) is { } e2 && !e2.Games[0].Invadable, "A full host is not invadable");
    Check(VpnLobby.ParseReply(Reply(9, 1, 1, true)) is { } e3 && !e3.Games[0].Invaders, "A host without Allow invaders is not invadable");
    Check(VpnLobby.ParseReply(Reply(3, 4, 1, false)) == null && VpnLobby.ParseReply(Reply(9, 1, 1, true, phase: 5)) == null &&
          VpnLobby.ParseReply(Reply(9, 1, 1, true, ng: 9)) == null, "An invaders bit in a plain reply, or a bad phase / NG, is refused");
    Check(VpnLobby.ParseReply(Reply(3, 1, 1, false)) is { } p1 && !p1.Games[0].Invaders, "The plain reply still parses (an older lobby)");
    Check(VpnLobby.ListRequest(0, 3)[3] == 11 && VpnLobby.ListRequest(0, 2)[3] == 8 && VpnLobby.ListRequest(0)[3] == 2, "The extended list is asked with type 8");
    // The labelled list (nwlobby type 12): type 9 plus the host's mods label after each build; strict charset, 255 at most (one length byte).
    static byte[] Labelled(string label) => Reply(12, 1, 1, true).Concat(new[] { (byte)label.Length }).Concat(System.Text.Encoding.ASCII.GetBytes(label)).ToArray();
    Check(VpnLobby.ParseReply(Labelled("nocturne@1.0")) is { } l1 && l1.Games[0].Mods == "nocturne@1.0" && l1.Games[0].Password, "The labelled reply carries the mods label");
    Check(VpnLobby.ParseReply(Labelled("")) is { } l2 && l2.Games[0].Mods == "", "A host without mods has no label");
    Check(VpnLobby.ParseReply(Labelled("../x")) == null && VpnLobby.ParseReply(Labelled("Nocturne@1.0")) == null &&
          VpnLobby.ParseReply(Reply(12, 1, 1, true)) == null,
        "A label outside a-z 0-9 @ . _ : + - or missing refuses the page");
    Check(VpnLobby.ParseReply(Labelled(new string('a', 255))) is { } l4 && l4.Games[0].Mods.Length == 255, "A 255-character label (a world code) parses");
    Check(VpnLobby.ParseReply(Reply(9, 1, 1, true)) is { } l3 && l3.Games[0].Mods == "", "The type 9 reply has no label");
    // Type 15 (nwlobby types 13-15): type 12's rows plus the host's start-up rules (bit 7 known, bits 0-4, Insight 0..2).
    static byte[] WithRules(byte flags, byte insight) =>
        Reply(15, 1, 1, true).Concat(new byte[] { 4 }).Concat(System.Text.Encoding.ASCII.GetBytes("a.b1")).Concat(new[] { flags, insight }).ToArray();
    Check(VpnLobby.ListRequest(0, 4)[3] == 14, "The list with start-up rules is asked with type 14");
    Check(VpnLobby.ParseReply(WithRules(0x80 | 16 | 8, 1)) is { } r1 && r1.Games[0].Mods == "a.b1" && r1.Games[0].Rules is { } rr &&
          rr["BB_PARTY_ITEMS"] == "1" && rr["BB_PARTY_START"] == "immediate" && rr["BB_PARTY_GUEST_INSIGHT"] == "full" && rr["BB_PARTY_GUEST_LAMPS"] == "0",
          "The type 15 reply does not carry the host's start-up rules");
    Check(VpnLobby.ParseReply(WithRules(0, 0)) is { } r2 && r2.Games[0].Rules == null, "A host without start-up rules got some");
    Check(VpnLobby.ParseReply(WithRules(0x40, 0)) == null && VpnLobby.ParseReply(WithRules(0x80, 3)) == null &&
          VpnLobby.ParseReply(WithRules(0x01, 0)) == null && VpnLobby.ParseReply(WithRules(0x80, 0)[..^1]) == null &&
          VpnLobby.ParseReply(Reply(12, 1, 1, true).Concat(new byte[] { 0 }).ToArray()) is { } r3 && r3.Games[0].Rules == null,
          "A bad rules pair was accepted, or a type 12 reply got rules");
    // An Invade start: BB_PARTY_INVADE for that start only, and never the password.
    var invader = new LauncherSettings();
    invader.Set("party_mode", "join");
    invader.Set("party_name", "Invader_Test");
    var invadeEnv = new Dictionary<string, string>();
    SeamlessSettings.PendingJoin = ("10.8.0.5:9307", "");
    SeamlessSettings.PendingInvade = true;
    try { SeamlessSettings.Apply(invader, invadeEnv); }
    finally { SeamlessSettings.PendingJoin = null; SeamlessSettings.PendingInvade = false; }
    Check(invadeEnv["BB_PARTY_INVADE"] == "1" && invadeEnv["BB_PARTY_PASSWORD"] == "" && invadeEnv["BB_PARTY_CODE"] == "10.8.0.5:9307", "Invade starts as an invader without a password");
    var joinEnv = new Dictionary<string, string>();
    SeamlessSettings.PendingJoin = ("10.8.0.5:9307", "pw");
    try { SeamlessSettings.Apply(invader, joinEnv); }
    finally { SeamlessSettings.PendingJoin = null; }
    Check(!joinEnv.ContainsKey("BB_PARTY_INVADE") && joinEnv["BB_PARTY_PASSWORD"] == "pw", "A plain Join is not an invasion and keeps its password");
    Check(OpenVpnSetup.ResultOf(1605) == OpenVpnSetupResult.NotOurs && OpenVpnSetup.ResultOf(0) == OpenVpnSetupResult.Installed &&
          OpenVpnSetup.UninstallArguments("a.msi", "l.log").StartsWith("/x \"a.msi\" /qn"), "VPN uninstall");
    // A LAN party stays heard with the VPN up, and with it down again.
    var lanHost = NetworkRoute.Parse("192.168.5.9");
    var wifi = new NetAdapter("Wi-Fi / Intel", NetworkRoute.Parse("192.168.5.2"), NetworkRoute.Parse("255.255.255.0"));
    var tun = new NetAdapter("OpenVPN Data Channel Offload", NetworkRoute.Parse("10.8.0.7"), NetworkRoute.Parse("255.255.255.0"));
    Check(NetworkRoute.SourceAllowed(lanHost, new[] { wifi }) && NetworkRoute.SourceAllowed(lanHost, new[] { wifi, tun }) && NetworkRoute.SourceAllowed(lanHost, new[] { tun, wifi }), "A LAN party with the VPN up");
    // A party on this PC is kept when the list restarts (the page's Book has no own addresses).
    var ownBook = new PartyDiscovery.Book();
    Check(ownBook.Feed(Packet(), "192.168.5.2", 1000) && ownBook.Snapshot(1000).Count == 1, "A party on this PC is listed");
    // A half-written icon is no icon, never an exception (it would end the launcher from the save editor's list).
    var brokenIcon = Path.Combine(Path.GetTempPath(), "nw-broken-icon-" + Guid.NewGuid().ToString("N") + ".png");
    File.WriteAllBytes(brokenIcon, new byte[] { 0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0, 0, 0, 13, 0x49, 0x48 });
    var brokenLoaded = BloodborneLauncher.Views.ItemRow.LoadIcon(brokenIcon);
    File.Delete(brokenIcon);
    Check(brokenLoaded == null, "A damaged icon file");

    // The Join list's rows: button state, the selected party, the Party size a Join sets.
    var prefix = PartyDiscovery.BuildPrefix("0.2.4");
    Check(PartyDiscovery.StateOf(good!, prefix) == PartyDiscovery.RowState.Join &&
          PartyDiscovery.StateOf(good! with { Players = 3 }, prefix) == PartyDiscovery.RowState.Full &&
          PartyDiscovery.StateOf(good! with { Players = 3, Build = "nightwatch-coop-0.2.3-ab" }, prefix) == PartyDiscovery.RowState.OtherBuild, "Join row state");
    var listed = new FoundParty(good!, "26.1.1.1", 0);
    Check(PartyDiscovery.Selected(listed, " 26.1.1.1:9307 ") && !PartyDiscovery.Selected(listed, "26.1.1.1:9308") && !PartyDiscovery.Selected(listed, ""), "Selected party");
    Check(PartyDiscovery.PartySize(3) == "3" && PartyDiscovery.PartySize(5) == "5" && PartyDiscovery.PartySize(6) == "6" && PartyDiscovery.PartySize(7) == null && PartyDiscovery.PartySize(1) == null, "Party size from the announcement");
    Check(SeamlessSettings.LargeParty("4") == "0" && SeamlessSettings.LargeParty("5") == "1" && SeamlessSettings.LargeParty("6") == "2", "Large-party seats from the party size");

    var book = new PartyDiscovery.Book(new[] { "192.168.1.20" });
    Check(!book.Feed(Packet(), "192.168.1.20", 0), "The PC's own announcement was listed");
    Check(book.Feed(Packet(), "26.1.1.1", 0) && book.Feed(Packet(players: 2), "192.168.1.9", 100), "Valid announcements not taken");
    Check(book.Snapshot(200) is [{ Info.Players: 2, Ip: "192.168.1.9" }], "A game announcing on two adapters is listed twice or not updated");
    Check(book.Feed(Packet(id: 7, name: "Alpha"), "26.1.1.2", 300) && book.Snapshot(300).Select(p => p.Info.Name).SequenceEqual(new[] { "Alpha", "Hunter-1a2b" }), "Parties are not sorted by name");
    Check(book.Snapshot(300 + PartyDiscovery.TtlMs + 1).Count == 0, "Old announcements were kept");
    Check(!book.Feed(new byte[] { 1, 2, 3 }, "26.1.1.3", 400), "Garbage was taken");
    var flood = new PartyDiscovery.Book();
    var taken = Enumerable.Range(0, 60).Count(i => flood.Feed(Packet(id: (uint)i), "26.1.1.4", 5000 + i));
    Check(taken == PartyDiscovery.MaxPerSecond, "Rate limit per source: took " + taken);
    Check(flood.Feed(Packet(id: 1000), "26.1.1.4", 6500), "A source stayed limited in the next second");
    var many = new PartyDiscovery.Book();
    for (var i = 0; i < 100; i++) many.Feed(Packet(id: (uint)i), $"26.2.{i / 10}.{i % 10}", 10_000);
    Check(many.Snapshot(10_000).Count == PartyDiscovery.MaxEntries, "The list is not capped: " + many.Snapshot(10_000).Count);

    // The listener on a spare port: a datagram from this PC (loopback, so any source) reaches the list.
    var heard = new PartyDiscovery.Book();
    using (var listener = new PartyDiscovery.Listener(heard, () => Array.Empty<NetAdapter>(), 39308, anySource: true, bind: System.Net.IPAddress.Loopback))
    using (var sender = new System.Net.Sockets.UdpClient(new System.Net.IPEndPoint(System.Net.IPAddress.Loopback, 0)))
    {
        var deadline = DateTime.UtcNow.AddSeconds(5);
        while (DateTime.UtcNow < deadline && heard.Snapshot(PartyDiscovery.NowMs).Count == 0)
        {
            var packet = Packet(id: 99, name: "Loop");
            sender.Send(packet, packet.Length, "127.0.0.1", 39308);
            Thread.Sleep(100);
        }
        Check(listener.Error == "" && heard.Snapshot(PartyDiscovery.NowMs) is [{ Info.Name: "Loop", Ip: "127.0.0.1" }], "The listener did not hear the announcement: " + listener.Error);
    }
    // Without anySource the same datagram is dropped (127.0.0.1 is on no allowed adapter).
    var strict = new PartyDiscovery.Book();
    using (var listener = new PartyDiscovery.Listener(strict, () => new[] { new NetAdapter("Ethernet / Realtek", NetworkRoute.Parse("192.168.1.20"), NetworkRoute.Parse("255.255.255.0")) }, 39309, bind: System.Net.IPAddress.Loopback))
    using (var sender = new System.Net.Sockets.UdpClient(new System.Net.IPEndPoint(System.Net.IPAddress.Loopback, 0)))
    {
        for (var i = 0; i < 10; i++) { var packet = Packet(); sender.Send(packet, packet.Length, "127.0.0.1", 39309); Thread.Sleep(50); }
        Check(strict.Snapshot(PartyDiscovery.NowMs).Count == 0, "A datagram from outside the allowed subnets was listed");
    }
}

// The log button: newest five, previous_session.log's archive copy not twice, missing files skipped, addresses hidden.
var copyDir = System.IO.Path.Combine(System.IO.Path.GetTempPath(), "seamless-logcopy-" + Guid.NewGuid());
System.IO.Directory.CreateDirectory(System.IO.Path.Combine(copyDir, "sessions"));
try
{
    Check(LogCopy.NewestLogs(copyDir).Count == 0, "Logs listed in an empty folder");
    File.WriteAllText(System.IO.Path.Combine(copyDir, "last_session.log"), "now");
    File.WriteAllText(System.IO.Path.Combine(copyDir, "previous_session.log"), "s9");
    for (var i = 1; i <= 9; i++)
        File.WriteAllText(System.IO.Path.Combine(copyDir, "sessions", $"session-2026102{i}-120000.log"), "s" + i);
    var newest = LogCopy.NewestLogs(copyDir, 5).Select(System.IO.Path.GetFileName).ToArray();
    Check(newest.SequenceEqual(new[] { "last_session.log", "previous_session.log", "session-20261028-120000.log", "session-20261027-120000.log", "session-20261026-120000.log" }),
        "Wrong logs or order: " + string.Join(", ", newest));
    File.WriteAllText(System.IO.Path.Combine(copyDir, "previous_session.log"), "now");
    Check(LogCopy.NewestLogs(copyDir, 2, archives: false, distinct: false).Select(System.IO.Path.GetFileName)
        .SequenceEqual(new[] { "last_session.log", "previous_session.log" }), "Copy skipped identical session logs");
    File.WriteAllText(System.IO.Path.Combine(copyDir, "previous_session.log"), "s9");
    File.Delete(System.IO.Path.Combine(copyDir, "last_session.log"));
    Check(LogCopy.NewestLogs(copyDir, 2, archives: false, distinct: false).Count == 1, "Copy picked an archived session");
    Check(LogCopy.NewestLogs(copyDir, 2).Select(System.IO.Path.GetFileName).SequenceEqual(new[] { "previous_session.log", "session-20261028-120000.log" }),
        "A missing last_session.log was not skipped");
}
finally { System.IO.Directory.Delete(copyDir, true); }
var redacted = LogCopy.Redact("Net: local address 26.12.34.56 on (adapter Radmin); Party: public address 81.2.69.160:3074; LAN 192.168.1.20; " + @"C:\Users\someone\x");
Check(redacted == "Net: local address <your Radmin IP> on (adapter Radmin); Party: public address <public IP>:3074; LAN 192.x.x.x; " + @"C:\Users\<user>\x",
    "Addresses not hidden: " + redacted);
Check(!LogCopy.IsPublic("100.100.1.1") && !LogCopy.IsPublic("25.1.2.3") && LogCopy.IsPublic("8.8.8.8"), "VPN ranges read as public");

// Co-op wizard: every choice matches its own values, a fresh ini matches the shipped one, a changed rule is "keep mine".
{
    var pages = CoopPresets.Pages();
    foreach (var page in pages)
    {
        Check(page.Choices.Count(c => CoopPresets.Match(new CoopPresets.Page("", "", new[] { c }), _ => null) == 0) == 1, $"{page.Title}: exactly one choice is the shipped default");
        for (var i = 0; i < page.Choices.Length; i++)
        {
            var values = page.Choices[i].Values.ToDictionary(v => v.Key, v => v.Value);
            Check(CoopPresets.Match(page, k => values.GetValueOrDefault(k)) == i, $"{page.Title}: choice {i} must match its own values");
        }
    }
    var scaling = pages.Single(p => p.Choices.Length == 3);
    Check(scaling.Choices[1].Values.All(v => v.Key.StartsWith("party_boss") || v.Key.StartsWith("party_enemy")), "scaling presets set only scaling");
    Check(CoopPresets.Match(scaling, k => k == "party_boss_hp" ? "175" : null) == -1, "a changed scaling value must be keep mine");
}
foreach (var ip in new[] { "2001:db8::1234", "::1", "::", "fe80::abcd%12", "fe80::abcd%Ethernet", "::ffff:192.168.1.20", "2001:0db8:0000:0000:0000:ff00:0042:8329" })
    Check(LogCopy.Redact($"address [{ip}]:47890, {ip}.") == "address [<IP>]:47890, <IP>.", "IPv6 not hidden: " + ip);
Check(LogCopy.Redact(@"c:\users\Some Person\logs D:\Users\Other Person\file") == @"c:\users\<user>\logs D:\Users\<user>\file", "User folders with spaces or mixed case not hidden");
Check(LogCopy.Redact("12:34:56 frame 123 version 0.2.6") == "12:34:56 frame 123 version 0.2.6", "Scrubber damaged diagnostic text");
Check(LogCopy.Redact("Test Player CODE-26.1.2.3 secret.* TEST PLAYER", "Test Player", new[] { "CODE-26.1.2.3", "secret.*", "" })
      == "<player> <secret> <secret> <player>", "Names or literal secrets not hidden");
Check(LogCopy.Redact("", "", new[] { "" }) == "", "Empty values broke redaction");
var shortName = LogCopy.Redact(@"C:\Users\Some Person\file 2001:db8::abcd 192.168.1.20", "a");
Check(!shortName.Contains("Some Person") && !shortName.Contains("db8") && !shortName.Contains("168"), "A short player name bypassed address or folder scrubbing");
var reportSettings = new LauncherSettings();
reportSettings.Set("party_name", "PrivatePlayer");
reportSettings.PartyPassword = "PrivatePassword";
reportSettings.Set("party_code", "PrivateCode");
reportSettings.SetJoinPassword("RememberedHost", "RememberedPassword");
Check(LogCopy.Redact("PrivatePlayer PrivatePassword PrivateCode RememberedHost RememberedPassword", reportSettings)
      == "<player> <secret> <secret> <secret> <secret>", "Settings-held secrets not hidden");

// Fix firewall issues: the game's inbound block rules go first (a block rule wins over the allow rules after it).
var firewallExe = @"C:\Some Folder\it's\bb-probe.exe";
var firewallLines = FirewallFix.Script(47890, firewallExe).Split('\n');
Check(firewallLines[0] == FirewallFix.UnblockLine(firewallExe), "Firewall script does not start with the unblock line");
Check(firewallLines[0].Contains(@"'C:\Some Folder\it''s\bb-probe.exe'") && firewallLines[0].Contains("'Block'")
    && firewallLines[0].Contains("'Inbound'") && firewallLines[0].EndsWith("Remove-NetFirewallRule"), "Unblock line wrong: " + firewallLines[0]);
Check(firewallLines.Length == 4 && firewallLines.Skip(1).All(l => l.Contains("-Action Allow") && !l.Contains("Block")),
    "Firewall allow rules missing or changed");
Check(firewallLines[1].Contains("-Protocol TCP -LocalPort 47890") && firewallLines[2].Contains("-Protocol UDP -LocalPort 47890")
    && firewallLines[3].Contains($"-LocalPort {PartyDiscovery.Port}"), "Firewall rules on the wrong ports");

RandomizerTests.Run();
WorldJoinTests.Run();
WorldRejoinTests.Run();
WorldSavesTests.Run();
PartyCodeTests.Run();
MapInputTests.Run();
SaveEditorTests.Run();
CoopSetupTests.Run();
CuratedModTests.Run();
ModFeatureManifestTests.Run();
SettingsSafetyTests.Run();
Console.WriteLine("PASS: mod nightwatch.json read with the engine's rules (good, too new, beta suffix, unknown feature, bad JSON, none)");
VpnTests.Run();
ChaliceGlyphDbTests.Run();
SessionStatsTests.Run();
OnlineTests.Run();
FriendsTests.Run();
GuestInviteTests.Run();
FriendsLiveTests.Run();
OnlineClientTests.Run();
RegisterWorkTests.Run();
OnlineFuzzTests.Run();
HostCheckTests.Run();
UpnpTests.Run();
HostTypeTests.Run();
OnlineHostTests.Run();
JoinOptionsTests.Run();
ProfileNameTests.Run();
LobbyTests.Run();
AreaNamesTests.Run();
MoveTests.Run();
CommandQueueTests.Run();
RelayTests.Run();
{
    // Import saves: single player, multiplayer or both; a replaced party save is backed up (temporary user folder only).
    var tmp = Path.Combine(Path.GetTempPath(), "nw-import-" + Guid.NewGuid().ToString("N"));
    var src = Path.Combine(tmp, "from", "SPRJ0005");
    Directory.CreateDirectory(src);
    File.WriteAllText(Path.Combine(src, "userdata0000"), "new");
    File.WriteAllText(Path.Combine(src, "userdata0010"), "slots");
    var imp = new LauncherSettings();
    imp.Set("user_dir", Path.Combine(tmp, "user"));
    var solo = SaveImport.Target(imp);
    var party = SaveImport.PartyTarget(imp);
    Check(solo.Contains("savedata") && !solo.Contains("savedata_party") && party.Contains("savedata_party"), "Import targets are mixed up");
    SaveImport.Import(imp, src, SaveImport.Where.Party);
    Check(File.ReadAllText(Path.Combine(party, "userdata0000")) == "new" && !Directory.Exists(solo), "A multiplayer import touched single player or missed the party folder");
    File.WriteAllText(Path.Combine(src, "userdata0000"), "newer");
    SaveImport.Import(imp, src, SaveImport.Where.Both);
    Check(File.ReadAllText(Path.Combine(party, "userdata0000")) == "newer" && File.ReadAllText(Path.Combine(solo, "userdata0000")) == "newer", "An import to both missed a folder");
    var backups = Path.Combine(imp.Str("user_dir"), "save_backups", "savedata_party");
    Check(Directory.Exists(backups) && Directory.GetFiles(backups, "userdata0000", SearchOption.AllDirectories).Any(f => File.ReadAllText(f) == "new"),
          "A replaced party save was not backed up");
    File.Delete(Path.Combine(src, "userdata0010"));
    var refused = false;
    try { SaveImport.Import(imp, src, SaveImport.Where.Party); } catch (IOException) { refused = true; }
    Check(refused, "An incomplete save (no slot file) was imported");
    Directory.Delete(tmp, recursive: true);
}
socketGuard.Finish();
Console.WriteLine("PASS: host/join validation, party codes against the engine's, start-up rules, VPN route, party discovery, password, save isolation, rule settings, base renderer options, package updates and the map's input with an update");

[System.Runtime.InteropServices.UnmanagedFunctionPointer(System.Runtime.InteropServices.CallingConvention.Cdecl)]
[return: System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.U1)]
delegate bool SdlInit(uint flags);
[System.Runtime.InteropServices.UnmanagedFunctionPointer(System.Runtime.InteropServices.CallingConvention.Cdecl)]
delegate void SdlQuit();
