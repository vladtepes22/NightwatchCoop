using System.IO;
using System.Net;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Threading;
using BloodborneLauncher.Core;
using Wpf.Ui.Controls;
using TextBlock = System.Windows.Controls.TextBlock;
using PasswordBox = Wpf.Ui.Controls.PasswordBox;
using MessageBoxButton = System.Windows.MessageBoxButton;
using MessageBoxResult = System.Windows.MessageBoxResult;

namespace BloodborneLauncher.Views;

/// <summary>Play: the Play button with Solo / Host / Join (PlayPage.Game.cs), then the co-op tabs: Party, Rules, Progress,
/// Preferences and Saves.</summary>
public sealed partial class PlayPage : LauncherPage
{
    private readonly DispatcherTimer _timer = new() { Interval = TimeSpan.FromSeconds(1) };
    /// Rows and group headers shown only in some modes ("" single player, "host", "join").
    private readonly List<(UIElement Element, Func<string, bool> When)> _byMode = new();
    // Party (connect), Rules (host only), Progress (what reaches your save) and Preferences (in a party), Saves. The tab
    // survives a page reload.
    private readonly Segmented _tabs;
    private readonly PageTab[] _tabPages;
    private static int s_tab;
    private TextBlock _presetHint = null!;
    private static bool InParty(string mode) => mode.Length > 0;
    private static bool Hosting(string mode) => mode == "host";
    private static bool Joining(string mode) => mode == "join";

    public PlayPage() : this(null) { }

    internal PlayPage(bool? previewPublic) : base(L.T("Play"),
        L.T("Start the game alone, host a party or join one. The host shares a party code; everyone uses the same build, gameplay mods and party size."))
    {
        _previewPublic = previewPublic;
        _mode = BuildTop();
        _tabs = new Segmented(new[] { new Choice(L.T("Party"), "party"), new Choice(L.T("Rules"), "rules"),
            new Choice(L.T("Progress"), "progress"), new Choice(L.T("Preferences"), "preferences"),
            new Choice(L.T("Saves"), "saves") })
        {
            HorizontalAlignment = HorizontalAlignment.Center,
            Margin = new Thickness(0, 4, 0, 6),
        };
        _tabPages = Enumerable.Range(0, 5).Select(i => new PageTab { Open = () => ShowTab(i, scroll: true) }).ToArray();
        _tabs.Changed += i => ShowTab(i, scroll: true);
        Body.Children.Add(_tabs);
        foreach (var tab in _tabPages) Body.Children.Add(tab);
        Target = _tabPages[0];
        _byMode.Add((Group(L.T("Party")), InParty));
        var party = Rows(InParty);
        var nameBox = TextRow(SymbolRegular.Person24, L.T("Your name"),
            L.T("1–16 letters, numbers, underscores or hyphens.") + " " + L.T("The lobby browser lists your party under this name."), L.T("Hunter"),
            () => SeamlessSettings.Name(S), v => S.Set("party_name", SeamlessSettings.SanitizeName(v)), party);
        nameBox.MaxLength = 16;
        nameBox.TextChanged += (_, _) =>
        {
            var clean = SeamlessSettings.SanitizeName(nameBox.Text);
            if (clean == nameBox.Text) return;
            var caret = nameBox.CaretIndex;
            nameBox.Text = clean;
            nameBox.CaretIndex = Math.Min(caret, clean.Length);
        };
        nameBox.LostFocus += (_, _) =>
        {
            if (nameBox.Text.Length == 0 || SeamlessSettings.HasLatin(nameBox.Text)) return;
            var name = SeamlessSettings.HunterName();
            nameBox.Text = name;
            S.Set("party_name", name);
            Prompt.Tell(L.T("Your name"), L.F($"A name needs at least one letter (A–Z) or digit. It is now {name}; change it here whenever you like."));
        };
        _checkBanner = CheckBanner();
        _checkPanel.Children.Add(_checkBanner);
        var host = Rows(Hosting);
        // The party types (user, 10 Dec 2026; work/renders/host-tab): Online (direct first; the Nightwatch VPN route only after a
        // yes or Connect anyway) and VPN / LAN (the player's own VPN or a local network). HostTypes keeps the settings.
        _hostMode = (Segmented)ComboRow(SymbolRegular.People24, L.T("Party type"), null,
            new[] { new Choice(L.T("Online"), HostTypes.Online, OnlineTypeNote), new Choice(L.T("VPN / LAN"), HostTypes.Lan, LanTypeNote) },
            () => IsLan ? HostTypes.Lan : HostTypes.Online, ChangeHostMode, host, changed: ShowHostTypeNote, buttons: true);
        _hostTypeNote = (TextBlock)((SettingRow)host.Children[^1]).Tag;  // the line under the switch (ComboRow)
        ShowHostTypeNote();
        // Only while an Online party runs on the Nightwatch VPN route (no VPN controls in VPN / LAN: user, 2 Nov).
        _hostVpnBar = VpnBar(host: true);
        host.Children.Add(_hostVpnBar);  // the VPN and the connection check sit right above the password
        host.Children.Add(_hostChecks);
        _hostPassword = PasswordRow(host, () => S.PartyPassword, v => { S.PartyPassword = v; UpdateInvite(); },
            L.T("Optional. Without a password, anyone who sees the party can join."), L.T("Password (optional)"));
        var hostOptions = new Grid();
        hostOptions.ColumnDefinitions.Add(new ColumnDefinition());
        hostOptions.ColumnDefinitions.Add(new ColumnDefinition());
        host.Children.Add(hostOptions);
        var sizeRows = new StackPanel();
        var showRows = new StackPanel();
        Grid.SetColumn(showRows, 1);
        hostOptions.Children.Add(sizeRows); hostOptions.Children.Add(showRows);
        _hostSize = (System.Windows.Controls.ComboBox)ComboRow(SymbolRegular.People24, L.T("Player limit"), null,
            PartySizes(), PartySize, v => S.Set("party_max", v), sizeRows, width: 90);
        ToggleRow(SymbolRegular.People24, L.T("Show my party in the lobby browser"), null,
            () => Ini.Get("party_discovery", "1") == "1", v => { ApplyHostMode(IsPublic, v); UpdateInvite(); }, showRows);
        // Nightwatch Online with the party not shown: the host hands out its code by hand.
        _onlineCodeButton = SmallButton(L.T("Copy code"), SymbolRegular.Copy24, (_, _) => { if (_onlineCode.Length > 0) Copy(_onlineCode); });
        _onlineCodeButton.HorizontalAlignment = HorizontalAlignment.Right;
        _onlineCodeButton.Margin = new Thickness(0, 0, 14, 4);
        _onlineCodeButton.Visibility = Visibility.Collapsed;
        showRows.Children.Add(_onlineCodeButton);
        BuildLobbyHostLine(showRows);
        // visy 0.7.8 invasions (engine/docs/party/invasions.md): bbport.ini party_invaders, read live by the game; only the
        // host's value counts. The lobby lists an invadable host, and an invader needs no password.
        var invadeMods = new Grid();
        invadeMods.ColumnDefinitions.Add(new ColumnDefinition());
        invadeMods.ColumnDefinitions.Add(new ColumnDefinition());
        host.Children.Add(invadeMods);
        var invadeRows = new StackPanel();
        var modRows = new StackPanel();
        Grid.SetColumn(modRows, 1);
        invadeMods.Children.Add(invadeRows); invadeMods.Children.Add(modRows);
        System.Windows.Controls.ComboBox maxInvaders = null!;
        var invasions = ToggleRow(SymbolRegular.Shield24, L.T("Allow invasions"),
            L.T("Other players can invade your world as a hostile phantom from the lobby browser, without the password. Co-op players still need it."),
            () => Ini.Get("party_invaders", "0") == "1", v => Ini.Set("party_invaders", v ? "1" : "0"), invadeRows,
            () => maxInvaders.IsEnabled = Ini.Get("party_invaders", "0") == "1");
        // visy 0.7.9 (CL-7e748c): how many invaders at once, 1 or 2; the host's value, read live. Both count against Max players.
        // Narrow like Player limit, so the title is not cut in the half-width column; only with invasions on.
        maxInvaders = (System.Windows.Controls.ComboBox)ComboRow(SymbolRegular.PeopleTeam24, L.T("Max invaders"),
            L.T("How many invaders can be in your world at once. They count against Max players and the game's four slots."),
            new[] { new Choice("1", "1"), new Choice("2", "2") },
            () => Ini.Get("party_max_invaders", "1") == "2" ? "2" : "1", v => Ini.Set("party_max_invaders", v), invadeRows, width: 90);
        maxInvaders.IsEnabled = invasions.IsChecked == true;
        // Load mods (Workshop > Mods): which mods the game loads; read-only here.
        Add(Card(SymbolRegular.PuzzlePiece24, L.T("Mods"), null,
            SmallButton(L.T("Change"), SymbolRegular.Open24, (_, _) => OpenModsPage()), out _gameModeHint), modRows);
        ShowGameMode();
        ModsPage.SwitchChanged += ShowGameMode; // the choice while it downloads, then the result
        AddFriendsRows(host);  // friends.md D: "Friends can see and join my party", "New party code" (only with the friends features)
        _privateCodes = Rows(m => Hosting(m) && !IsPublic);
        // One code line per party type, beside its Copy button, as text that can be clicked (copies it) or selected: Online
        // the party code (the Internet code), VPN / LAN the LAN / VPN code.
        _internetCard = Add(Card(SymbolRegular.Link24, L.T("Party code"), L.T("Friends paste this code in Join, or find the party in the lobby browser."),
            CodeLine(L.T("Copy party code"), out _internetButton, out _internetBox), out _internetHint, wide: true), _privateCodes);
        _lanCard = Add(Card(SymbolRegular.Link24, L.T("Party code"), L.T("Friends on your VPN or your local network paste this code in Join."),
            CodeLine(L.T("Copy LAN / VPN code"), out _lanButton, out _lanBox), out _lanHint, wide: true), _privateCodes);
        var found = Rows(Joining);
        _searchBox = new Wpf.Ui.Controls.TextBox { PlaceholderText = L.T("Search parties"), Width = 200, Margin = new Thickness(0, 0, 12, 0), VerticalAlignment = VerticalAlignment.Center };
        _searchBox.TextChanged += (_, _) => { RefreshLobby(); RefreshParties(); };
        // The lobbies box holds the Nightwatch VPN bar above the search.
        var joinVpn = VpnBar();
        joinVpn.Margin = new Thickness(0, 4, 0, 10);
        Add(Card(SymbolRegular.People24, L.T("Lobbies available to me, through Nightwatch Online / VPN / LAN"), null,
            new StackPanel { Children = { joinVpn, WrapRow(_searchBox, LobbyFilter(L.T("Hide full parties"), "lobby_hide_full"), LobbyFilter(L.T("Hide different builds"), "lobby_hide_wrong_build"), LobbyFilter(L.T("No password"), "lobby_no_password"), SmallButton(L.T("Refresh"), SymbolRegular.ArrowClockwise24, (_, _) => RefreshLists())) } },
            out _partiesHint, wide: true), found);
        found.Children.Add(_lobbyHint);
        found.Children.Add(_lobbyCount);
        // A host's world being built for "Build world and join": outside the rows, which redraw while it builds.
        _worldBuildBar.Template = (ControlTemplate)System.Windows.Markup.XamlReader.Parse("""
            <ControlTemplate xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" TargetType="ProgressBar">
                <Grid SnapsToDevicePixels="True">
                    <Border Name="PART_Track" Background="{DynamicResource ControlFillColorSecondaryBrush}" CornerRadius="2" />
                    <Border Name="PART_Indicator" HorizontalAlignment="Left" Background="{DynamicResource AccentTextFillColorPrimaryBrush}" CornerRadius="2" />
                </Grid>
            </ControlTemplate>
            """);
        _worldBuildText.TextWrapping = TextWrapping.Wrap;
        _worldBuild.Children.Add(_worldBuildText);
        _worldBuild.Children.Add(_worldBuildBar);
        found.Children.Add(_worldBuild);
        _lobbyList = new StackPanel { Margin = new Thickness(0, 0, 14, 0) }; // room for the scroll bar, which draws over the rows
        _lobbyScroll = new ScrollViewer { Content = _lobbyList, MaxHeight = 324,
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto, HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled };
        // The wheel at the list's ends: PageScroll (the page scrolls only after a pause, not in the same swipe).
        found.Children.Add(_lobbyScroll);
        _publicScroll = BuildPublicLobby(found);  // the public lobby (PlayPage.Lobby.cs): only with online features on
        _partyList = new StackPanel(); found.Children.Add(_partyList);
        Rows(Joining).Children.Add(_joinChecks);  // right above the password in the fold below
        var byCode = Fold(L.T("Join by host code or address"), Joining);
        _codeBox = TextRow(SymbolRegular.Link24, L.T("Host code or address"), L.T("Paste the host's Internet code, LAN code or host:port."), "BBP3-…",
            () => S.Str("party_code"), v => { S.Set("party_code", v); SyncSharedRows(); }, byCode);
        _joinPassword = PasswordRow(byCode, () => S.JoinPassword(S.Str("party_code")), v => S.SetJoinPassword(S.Str("party_code"), v),
            L.T("Enter the host's party password if needed."), L.T("Password (optional)"));

        var network = Fold(L.T("Advanced networking and troubleshooting"), InParty);
        // The master switch of the online features (friends.md Principles): off = no contact with the online server at all.
        var onlineInfo = L.T("Guests' connection codes reach the host's launcher by themselves; later also friends and the lobby browser. While this is on, Cloudflare (which runs the server) sees this PC's IP address. The server stores this launcher's public keys and friend code, the day it registered and the month it was last online (unused for a year: deleted), who is friends with whom, pending friend requests (30 days) and blocks; never names. It counts players per day and week in a keyed sketch with no list of who, deleted when that day or week ends; these counts are private. A party listed in the public lobby without a password gives your IP address to anyone who presses Join. Off: no contact with the server at all; pasted codes, LAN and VPN work as before.");
        var online = SettingToggle(SymbolRegular.Globe24, L.T("Online features (friends, lobby browser, ...)"), onlineInfo,
            Core.Online.OnlineService.SettingKey, Rows(InParty, network), () => MainWindow.Instance?.SyncOnlineFeatures());
        online.ToolTip = onlineInfo;
        _vpnPick = new System.Windows.Controls.ComboBox { Width = 220, VerticalAlignment = VerticalAlignment.Center };
        _vpnPick.SelectionChanged += (_, _) => {
            if (_syncingVpn || _vpnPick.SelectedItem is not string label) return;
            Ini.Set("party_vpn", label); Ws.SaveSoon(); UpdateRoute();
        };
        _vpnPickRow = Add(Card(SymbolRegular.Router24, L.T("VPN"), L.T("More than one VPN is up: the one friends are in."), _vpnPick, out _), Rows(Hosting, network));
        Wpf.Ui.Controls.Button checkMine = null!;
        checkMine = SmallButton(L.T("Check my connection"), SymbolRegular.Globe24, (_, _) => CheckMyConnection(checkMine));
        Add(Card(SymbolRegular.Info24, L.T("Last session and firewall"), null,
            Row(SmallButton(L.T("Check"), SymbolRegular.Info24, (_, _) => CheckConnection()),
                SmallButton(L.T("Fix firewall"), SymbolRegular.Wrench24, (_, _) => FixFirewall()), checkMine), out _), network);
        // The Nightwatch VPN's own row for an Online host (it moved off the Party type): its state, Connect (after a question
        // that suggests inviting a friend first) and Uninstall. While the party runs on the VPN route, Disconnect is on the
        // bar under the Party type and this row has no Connect.
        _vpnRowConnect = SmallButton(L.T("Connect"), SymbolRegular.Globe24, async (_, _) => await VpnRowClick());
        _vpnRowUninstall = SmallButton(L.T("Uninstall"), SymbolRegular.Delete24, async (_, _) => await UninstallVpn());
        Add(Card(SymbolRegular.Globe24, L.T("Nightwatch VPN"),
            L.T("Used only when friends can't reach you directly and you say yes to it, or when you press Connect. Installed at first use; removed here."),
            Row(_vpnRowConnect, _vpnRowUninstall), out _vpnRowHint),
            Rows(m => Hosting(m) && !IsLan && (NightwatchVpn.Shipped != null || _previewPublic != null), network));
        party = Rows(InParty, network);
        TextRow(SymbolRegular.Router24, L.T("Party port"), L.T("TCP and UDP. Default: 9307."), "9307", () => S.Str("party_port"), v => S.Set("party_port", v), party, width: 120);
        // The router's port is the Online type's (VPN / LAN has no UPnP row).
        ToggleRow(SymbolRegular.Router24, L.T("UPnP"), L.T("Map the host's port automatically."), () => SeamlessSettings.Flag(S, "party_upnp"), v => S.Set("party_upnp", v), Rows(m => Hosting(m) && !IsLan, network));
        ToggleRow(SymbolRegular.Globe24, L.T("DHT rendezvous"), L.T("Optional NAT traversal through the public BitTorrent DHT. Enable on every PC to use it."),
            () => Ini.Get("party_rendezvous", "0") == "1", v => Ini.Set("party_rendezvous", v ? "1" : "0"), party);
        // Kept in bbport.ini like the game's System > Party network rows, so both show the same value.
        ToggleRow(SymbolRegular.People24, L.T("Relay for party members"), L.T("A member that cannot reach the host joins through you (party members only, capped upload)."),
            () => Ini.Get("party_member_relay", "1") == "1", v => Ini.Set("party_member_relay", v ? "1" : "0"), party);
        ToggleRow(SymbolRegular.Globe24, L.T("IPv6"), L.T("Try IPv6 when both PCs have it. A host without an open port then puts its IPv6 address into the party code."),
            () => Ini.Get("party_ipv6", "0") == "1", v => Ini.Set("party_ipv6", v ? "1" : "0"), party);
        TextRow(SymbolRegular.Server24, L.T("STUN server"), L.T("Empty uses stun.l.google.com:19302. Use off to disable."), L.T("Default"),
            () => S.Str("party_stun"), v => S.Set("party_stun", v), party);
        ComboRow(SymbolRegular.Document24, L.T("Party log detail"), L.T("Verbose and trace logging add overhead."),
            new[] { new Choice(L.T("Normal"), ""), new Choice(L.T("Verbose"), "verbose"), new Choice(L.T("Trace"), "trace") },
            () => S.Str("party_log"), v => S.Set("party_log", v), party);
        host = Rows(Hosting, network);
        TextRow(SymbolRegular.Globe24, L.T("Host public address"), L.T("Leave on Automatic unless guests reach you another way: your VPN address, or your public IP or DNS name when you forwarded the port yourself (host or host:port). The party code then carries it."), L.T("Automatic"),
            () => S.Str("party_public_addr"), v => S.Set("party_public_addr", v), host);
        Add(Card(SymbolRegular.Link24, L.T("Connect a guest"), L.T("Host: copy the guest's BBG1 code first, then add it here."),
            SmallButton(L.T("Add copied guest code"), SymbolRegular.Link24, (_, _) => {
                try {
                    var code = ClipboardText.Get(out var holder) ?? throw new InvalidOperationException(ClipboardText.Busy(holder, reading: true));
                    if (SeamlessSession.Read(S)?.role != "host" || code.Length > 3500 ||
                        !(code.Contains("BBG1", StringComparison.OrdinalIgnoreCase) || code.Contains("BBG6", StringComparison.OrdinalIgnoreCase)))
                        throw new InvalidOperationException(L.T("Host a party and copy the guest's BBG1 connection code first."));
                    SeamlessSession.Command(S, "add_guest_code", code);
                } catch (Exception e) { Prompt.Tell(L.T("Party"), e.Message); }
            }), out _), host);
        var join = Rows(Joining, network);
        // The code while the game runs (party_status.json), beside its Copy button; the timer keeps it current.
        Add(Card(SymbolRegular.Link24, L.T("Guest connection code"), L.T("Guests can share this with a host when NAT prevents a direct connection."),
            CodeLine(L.T("Copy guest code"), out _guestButton, out _guestBox), out _guestHint, wide: true), join);
        Add(Card(SymbolRegular.Link24, L.T("Join through a member"), L.T("Guest: when the host cannot be reached but another member can, copy that member's guest code and add it here."),
            SmallButton(L.T("Add copied member code"), SymbolRegular.Link24, (_, _) => {
                try {
                    var code = ClipboardText.Get(out var holder) ?? throw new InvalidOperationException(ClipboardText.Busy(holder, reading: true));
                    if (SeamlessSession.Read(S)?.role != "guest" || code.Length > 3500 || !code.Contains("BBG1", StringComparison.OrdinalIgnoreCase))
                        throw new InvalidOperationException(L.T("Join a party and copy another member's BBG1 guest code first."));
                    SeamlessSession.Command(S, "add_relay_code", code);
                } catch (Exception e) { Prompt.Tell(L.T("Party"), e.Message); }
            }), out _), join);

        // Party rules as in the game's System > Party rules (visy 0.7.3), here by topic. Joining: the rules are the host's and
        // reach you on connect; the start-up rules a guest must match are taken from the host's refusal by the main window
        // (SeamlessSettings.TakeHostStartupRules).
        Target = _tabPages[1];
        host = Section(L.T("Party rules"), Hosting);
        host.Children.Add(Text(L.T("The host's rules for the whole party. When you join, the host's count and yours are kept for when you host (in the game: System > Party rules)."), "Faint"));
        host.Children.Add(Card(SymbolRegular.Settings24, L.T("Co-op setup"),
            L.T("A few questions that set the difficulty rules below: guest health, dying, supplies, scaling and rot."), Row(
            SmallButton(L.T("Run Setup Wizard"), SymbolRegular.Play24, (_, _) => CoopWizard.Open()),
            SmallButton(L.T("Back to recommended"), SymbolRegular.ArrowUndo24, (_, _) => BackToRecommended())), out _presetHint));

        host = Section(L.T("Difficulty"), Hosting);
        IniToggles(host, ("party_level_sync", L.T("Level sync"), true),
            // visy 0.7.9 (fc532488) party_open_any_level: open games skip the co-op level range; the host's own setting, read live.
            ("party_open_any_level", L.T("Any level can join my open game"), true),
            ("party_phantom_hp", L.T("Phantom health cut"), false));
        var rot = IniToggles(host, ("party_rot", L.T("Rot on death"), false))[0];
        IniToggles(Under(rot, host), ("party_rot_cleanse_boss", L.T("Boss kill cleanses rot"), true),
            ("party_rot_cleanse_killer", L.T("Killing your killer cleanses its rot"), true),
            ("party_rot_cleanse_echoes", L.T("Retrieving Blood Echoes cleanses its rot"), true),
            ("party_rot_extra", L.T("Rot: stamina recovery"), false));
        IniNumbers(Fold(L.T("Enemy and boss scaling"), Hosting, L.T("How much tougher enemies and bosses get for each guest.")),
            ("party_boss_hp", L.T("Boss HP per guest (%)"), 150), ("party_boss_damage", L.T("Boss damage per guest (%)"), 10),
            ("party_boss_poise", L.T("Boss poise per guest (%)"), 100), ("party_enemy_hp", L.T("Enemy HP per guest (%)"), 50),
            ("party_enemy_damage", L.T("Enemy damage per guest (%)"), 0), ("party_enemy_poise", L.T("Enemy poise per guest (%)"), 0));

        IniToggles(Section(L.T("Travel and lamps"), Hosting),
            ("party_share_lamps", L.T("Shared lamps"), true), ("party_gather", L.T("Host can gather the party"), true),
            ("party_guest_gather", L.T("Guests can gather the party"), true), ("party_layer_travel", L.T("Chalice layer travel"), true),
            ("party_travel_vote", L.T("Party votes on travel"), false), ("party_guests_bring_lamps", L.T("Guests bring their lamps"), false),
            ("party_chalice_rejoin", L.T("Stay in Chalice Dungeons"), true));

        IniToggles(Section(L.T("Death and revival"), Hosting),
            ("party_guest_respawn", L.T("Guest respawn"), true), ("party_guest_revive_inplace", L.T("Get up without a loading screen"), true),
            ("party_guest_refill", L.T("Refill guest supplies"), true));

        IniToggles(Section(L.T("World and story"), Hosting),
            ("party_kill_record", L.T("Enemies stay dead"), true), ("party_open_world", L.T("Remove multiplayer barriers"), true),
            ("party_story_mirror", L.T("Cutscenes for every player"), true), ("party_npc_mirror", L.T("NPCs as in the host's world"), true),
            ("party_covenant_per_player", L.T("Covenant outcomes per player"), true),
            ("party_npc_fights", L.T("NPC hunters fight the whole party"), true),
            ("party_boss_share", L.T("Bosses share attention"), true), ("party_any_kidnap", L.T("Anyone can be abducted"), true),
            ("party_boss_drops", L.T("Boss drops for guests"), true));

        host = Section(L.T("PvP"), Hosting);
        var pvp = IniToggles(host, ("party_friendly_fire", L.T("Friendly fire / PvP"), false))[0];
        IniToggles(Under(pvp, host), ("party_pvp_full_hp", L.T("Full health in PvP"), true));

        host = Section(L.T("Start-up rules"), Hosting);
        host.Children.Add(Text(L.T("Read when the game starts. Every guest needs the host's values: joining a party from the list on your network sets them first; any other join is refused once, takes them and restarts the game."), "Faint"));
        StartupRows(host);
        IniToggles(host, ("party_skip_prologue", L.T("Skip the prologue (new characters)"), false));

        // Preferences: each player's own settings that never reach the save (the game's System > My party), by topic.
        Target = _tabPages[3];
        party = Section(L.T("Screen"), InParty);
        party.Children.Add(Text(L.T("Only for you and your screen: nothing here changes your save (in the game: System > My party)."), "Faint"));
        IniToggles(party,
            ("party_hud", L.T("Party HUD"), true), ("party_name_tags", L.T("Party name tags"), true), ("party_pings", L.T("Pings"), true),
            ("party_toasts", L.T("Join, leave and travel notices"), true), ("party_item_notices", L.T("Shared item notices"), true),
            ("party_hide_bad_names", L.T("Hide offensive names"), true));
        ComboRow(SymbolRegular.Alert24, L.T("Party messages"), PartyInfo("party_messages"),
            new[] { new Choice(L.T("All"), "all"), new Choice(L.T("Errors only"), "errors"), new Choice(L.T("Off"), "off") },
            () => Ini.Get("party_messages", "all"), v => Ini.Set("party_messages", v), party);
        party = Fold(L.T("Display"), InParty);
        IniToggles(party,
            ("party_hud_ping", L.T("Ping in the party list"), true),
            ("party_conn_warnings", L.T("Connection warnings"), true), ("party_through_walls", L.T("Show party through walls"), false),
            ("party_glow_off", L.T("Companions without glow"), true));
        IniNumbers(party, ("party_overhead", L.T("Name tag detail (0–4)"), 3), ("party_npc_talk_range", L.T("NPC dialogue range (m)"), 25));

        IniToggles(Section(L.T("Chat and sharing"), InParty),
            ("party_chat", L.T("Party chat"), true), ("party_chat_receive", L.T("Show others' chat"), true),
            ("party_npc_talk", L.T("Share NPC dialogue"), true), ("party_give_items", L.T("Give items to the party"), true),
            ("party_give_gear", L.T("Give weapons and armor"), true), ("party_look_sync", L.T("Share look changes"), true),
            ("party_map_marks", L.T("Shared map markers"), true));

        party = Section(L.T("Loading and rejoining"), InParty);
        IniToggles(party,
            ("party_parallel_follow", L.T("Load with the host"), true), ("party_load_beside", L.T("Arrive beside the host"), true),
            ("party_quick_rejoin", L.T("Rejoin in place"), true), ("party_settled_drop", L.T("Hold the screen until smooth"), true),
            ("party_stay", L.T("Stay in my world"), false));
        foreach (var option in SeamlessSettings.Switches)
        {
            var key = option.Key;
            ToggleRow(SymbolRegular.People24, option.Label, PartyInfo(key), () => SeamlessSettings.Flag(S, key), v => S.Set(key, v), party);
        }

        IniToggles(Section(L.T("Chalice"), InParty),
            ("party_glyph_list", L.T("Chalice glyph list"), true),
            ("chalice_glyphdb", L.T("Community Chalice glyphs (Noxde's list)"), true),
            ("chalice_glyph_browser", L.T("Chalice Glyph Browser"), true),
            ("party_guest_altar", L.T("Ritual Altar as a guest"), true));

        party = Section(L.T("More"), InParty);
        IniToggles(party,
            ("party_nw_direct", L.T("Allow direct connection (lower ping, party members see your IP)"), false),
            ("party_splitscreen", L.T("Splitscreen mode"), false));

        // Progress: every switch that reaches your own save (SeamlessSettings.OwnSwitches and the key item rows). Each
        // player's own choice, never compared with the host's (Key items for every player is: a start-up rule).
        Target = _tabPages[2];
        party = Section(L.T("Shared with the party"), InParty);
        party.Children.Add(Text(L.T("What reaches your own save from the party. Read at the next game start."), "Faint"));
        var progress = IniToggles(party, ("party_progress", L.T("Shared progression"), true))[0];
        IniToggles(Under(progress, party), ("party_progress_npc", L.T("Shared NPC quest choices"), true));
        IniToggles(party, ("party_story", L.T("Shared story and endings"), true));
        party = Section(L.T("What you keep"), InParty);
        var keyView = IniToggles(party, ("party_key_view", L.T("Own key items as a guest"), true))[0];
        IniToggles(Under(keyView, party), ("party_key_items_summoned", L.T("Key items at once"), true));
        IniToggles(party, ("party_grant_bells", L.T("Grant co-op bells"), true));

        // Saves: the saves folder and single-player backups (PlayPage.Game.cs), then the party's own saves
        // (Host and Join only: a solo player never uses savedata_party).
        Target = _tabPages[4];
        Group(L.T("Saves"));
        BuildSaves();
        Target = Section(L.T("Party saves"), InParty);
        Target.Children.Add(Text(L.T("Seamless play uses its own savedata_party folder. Automatic snapshots keep single-player and party progress recoverable."), "Faint"));
        ComboRow(SymbolRegular.Timer24, L.T("Backup interval"), L.T("Minutes; session-start snapshots are always kept."),
            new[] { new Choice(L.T("5 min"), "5"), new Choice(L.T("10 min"), "10"), new Choice(L.T("30 min"), "30"), new Choice(L.T("At start"), "0") },
            () => S.Str("party_backup_minutes") is { Length: > 0 } n ? n : "10", v => S.Set("party_backup_minutes", v));
        ComboRow(SymbolRegular.Save24, L.T("Backups to keep"), null,
            new[] { new Choice("10", "10"), new Choice("20", "20"), new Choice("50", "50"), new Choice("100", "100") },
            () => S.Str("party_backup_keep") is { Length: > 0 } n ? n : "10", v => S.Set("party_backup_keep", v));
        Add(Card(SymbolRegular.Copy24, L.T("Copy single-player progress into party saves"), L.T("Existing party saves are backed up before replacement."),
            SmallButton(L.T("Copy progress"), SymbolRegular.Copy24, async (_, _) => {
                if (!Prompt.Confirm(L.T("Copy progress"), L.T("Copy this profile's single-player saves into its party save folder? Existing party progress will be backed up."), L.T("Copy"))) return;
                await SaveAction("copy");
            }), out _));
        Add(Card(SymbolRegular.Save24, L.T("Undo last party session"), L.T("Restores both save folders and first backs up their current contents."),
            SmallButton(L.T("Review restore"), SymbolRegular.Save24, async (_, _) => {
                try {
                    var description = await SeamlessSession.SaveTool(S, "describe");
                    if (Prompt.Confirm(L.T("Undo party session"), description, L.T("Restore"))) await SaveAction("undo");
                } catch (Exception e) { Prompt.Tell(L.T("Party saves"), e.Message); }
            }), out _));
        // visy 0.7.7 (scripts/party_offline.py): the party-only state is cleaned out of the copy.
        Add(Card(SymbolRegular.Copy24, L.T("Copy party character to offline"), L.T("A party character goes into the same single-player slot, cleaned for offline play. The party save is not changed."),
            SmallButton(L.T("Copy to offline"), SymbolRegular.Copy24, async (_, _) => await CopyPartyToOffline()), out _));

        _timer.Tick += (_, _) => {
            RefreshPublic();
            UpdateInvite();
            if (++_ticks % 5 == 0) RefreshRoute();
            RefreshLobby();
            RefreshParties();  // its help text goes by the lobby's rows
            RefreshPublicLobby();
            UpdateVpn();
        };
        Loaded += (_, _) => { _timer.Start(); RefreshPublic(); RefreshRoute(); StartListener(); RunCheck(); };
        Unloaded += (_, _) => { _timer.Stop(); _listener?.Dispose(); _listener = null; _lobby?.Dispose(); _lobby = null; _publicBrowser.Forget(); };
        ShowMode();
    }

    /// <summary>The first time this tab is shown, the co-op setup wizard (after the page is on screen).</summary>
    private readonly TextBlock _gameModeHint;

    /// <summary>"Nocturne 1.3", "No mods" or "My mods (N)" (the hash of a Nocturne folder is read off the UI thread).</summary>
    private int _gameModeReads;

    private async void ShowGameMode()
    {
        var read = ++_gameModeReads;
        if (ModsPage.Switching != null)
        {
            SetHint(_gameModeHint, ModsPage.SwitchDownloads ? ModsPage.DownloadText() : "");
            return;
        }
        var mode = CuratedMods.Mode(S);
        var dir = GameEnvironment.ModsDir(S);
        string text;
        try
        {
            text = await Task.Run(() => mode switch
            {
                "standard" => L.T("No mods"),
                "nocturne" => CuratedMods.Installed(dir) is { Kind: InstalledKind.Known, Version: { } v } ? L.F($"Nocturne {v}") : L.T("Nocturne"),
                "world" => Randomizer.Active(S) is { } world
                    ? (CuratedMods.WorldHostLabel(dir, world.Folder) != null ? L.F($"Randomized world {world.Code}") : L.F($"Randomized world {world.Code} (not shown in the Join list: built on other mods)"))
                    : L.T("Randomized world"),
                _ => L.F($"My mods ({CuratedMods.MyModsCount(S, dir)})"),
            });
        }
        catch (Exception)
        {
            text = L.T("My mods");
        }
        if (read != _gameModeReads) return; // a newer read (or the download's progress) owns the line
        // Back on the UI thread in the app; a host without a dispatcher context (the off-screen shots) resumes elsewhere.
        if (_gameModeHint.Dispatcher.CheckAccess()) SetHint(_gameModeHint, text);
        else _ = _gameModeHint.Dispatcher.BeginInvoke(() => SetHint(_gameModeHint, text));
    }

    /// <summary>Opens the Workshop tab, whose first page is Mods.</summary>
    private static void OpenModsPage()
    {
        if (MainWindow.Instance is not { } window || window.FindName("WorkshopItem") is not System.Windows.Controls.RadioButton item) return;
        item.IsChecked = true;
        window.Dispatcher.BeginInvoke(DispatcherPriority.Loaded, () =>
        {
            if (window.FindName("PageFrame") is Frame { Content: WorkshopPage workshop }) workshop.ShowSection("mods");
        });
    }

    public override void OnShown()
    {
        RefreshGame();
        ShowGameMode();
        if (InParty(S.Str("party_mode"))) FirstCoop();
    }

    /// <summary>Solo, Host or Join picked beside the Play button.</summary>
    private void ModeChanged()
    {
        // Picking Host or Join opens the Party tab (Solo shows only Saves, so it would stay there).
        if (InParty(S.Str("party_mode"))) s_tab = 0;
        ShowMode();
        RunCheck();
        UpdateRunning();
        if (InParty(S.Str("party_mode"))) FirstCoop();
    }

    /// <summary>Co-op shown (Host or Join on this page): the VPN comes back if it went idle, and the first time the co-op
    /// setup wizard opens (after the page is on screen); later a new build offers the Nightwatch VPN once.</summary>
    private void FirstCoop()
    {
        _ = VpnIdleCheck(VpnIdleTrigger.CoopShown, windowActive: true, inactiveSince: null);
        if (S.Bool(CoopPresets.DoneKey)) { OfferVpnSetup(); return; }
        S.Set(CoopPresets.DoneKey, true);
        Dispatcher.BeginInvoke(DispatcherPriority.ApplicationIdle, CoopWizard.Open);
    }
    private PartyDiscovery.Book _book = new();
    private PartyDiscovery.Listener? _listener;
    private VpnLobby.Poller? _lobby;
    private volatile bool _lobbyOn;
    private string _lobbySignature = "\0";
    private readonly TextBlock _lobbyHint = Text("", "Faint");
    // The pane captions' inset (LauncherPage) on the left; on the right the rows' content edge (list margin + row padding).
    private readonly StackPanel _worldBuild = new() { Visibility = Visibility.Collapsed, Margin = new Thickness(14, 4, 28, 8) };
    private readonly TextBlock _worldBuildText = Text("", "StatLabel");
    private readonly System.Windows.Controls.ProgressBar _worldBuildBar = new() { Height = 4, Minimum = 0, Maximum = 1, Margin = new Thickness(0, 4, 0, 0) };
    private readonly StackPanel _lobbyList;
    private readonly ScrollViewer _lobbyScroll;
    private readonly TextBlock _lobbyCount = Text("", "Faint");

    /// <summary>The lobby search row: wraps onto a second line when the window or a translation is too narrow for it.</summary>
    private static WrapPanel WrapRow(params FrameworkElement[] children)
    {
        var panel = new WrapPanel { VerticalAlignment = VerticalAlignment.Center };
        foreach (var child in children)
        {
            child.Margin = new Thickness(child.Margin.Left, child.Margin.Top + 2, child.Margin.Right, child.Margin.Bottom + 2);
            panel.Children.Add(child);
        }
        return panel;
    }
    private System.Windows.Controls.CheckBox LobbyFilter(string label, string key)
    {
        var box = new System.Windows.Controls.CheckBox { Content = label, IsChecked = S.Bool(key),
            VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 12, 0) };
        box.Click += (_, _) => { S.Set(key, box.IsChecked == true); Ws.SaveSoon(); RefreshLobby(); RefreshParties(); };
        return box;
    }
    private readonly VpnConnection _vpn = new();
    private bool _vpnSetup;
    private static bool _vpnWanted;  // the player connected in this launcher and has not pressed Disconnect since (VpnIdle);
                                     // static: ReloadPages makes a new page, the wish belongs to the launcher
    private string _vpnNote = "";
    private StackPanel _partyList = null!;
    private TextBlock _partiesHint = null!;
    private Wpf.Ui.Controls.TextBox _codeBox = null!;
    private readonly Segmented _hostMode;
    private readonly StackPanel _privateCodes;
    private readonly Wpf.Ui.Controls.TextBox _searchBox;
    private bool _changingHost;
    private readonly bool? _previewPublic;
    private readonly Segmented _mode;

    /// <summary>Puts the party mode on Host, as picking it by hand does (the Randomizer page's Load).</summary>
    public void StartHosting()
    {
        if (S.Str("party_mode") != "host") _mode.Select(1, notify: true);
    }
    /// <summary>An Online party on the Nightwatch VPN route (HostTypes; the old Nightwatch Online type's way of hosting).</summary>
    private bool IsPublic => _previewPublic ?? HostTypes.OnVpnRoute(S);
    /// <summary>The VPN / LAN party type (else Online).</summary>
    private bool IsLan => HostTypes.IsLan(S);

    internal static string OnlineTypeNote => L.T("Direct: the router's port (UPnP), hole punching and IPv6. The Nightwatch VPN only when friends can't reach you, and only if you say yes.");
    internal static string LanTypeNote => L.T("Your own VPN (Radmin, Hamachi, Tailscale, ZeroTier) or a local network.");
    private readonly TextBlock _hostTypeNote;
    private readonly SettingRow _internetCard, _lanCard;
    private readonly TextBlock _internetHint, _lanHint, _vpnRowHint;
    private readonly Wpf.Ui.Controls.Button _vpnRowConnect, _vpnRowUninstall;
    private Wpf.Ui.Controls.Button _hostDirect = null!;
    private VpnUi _hostVpnUi = null!;

    /// <summary>The selected type's whole line under the Party type switch (ComboRow shortens a long note).</summary>
    private void ShowHostTypeNote()
    {
        SetHint(_hostTypeNote, IsLan ? LanTypeNote : OnlineTypeNote);
        _hostTypeNote.ToolTip = null;
    }

    private PasswordBox _joinPassword = null!, _hostPassword = null!;
    private System.Windows.Controls.ComboBox _hostSize = null!;
    private string _partySignature = "\0";
    private string _joinNote = "";  // the list's status line after Join: "Restart the game to join ..."
    private long _listenSinceMs;
    private const int ListenGraceMs = 4000;  // a host announces every 1.5 s: an empty list before this is not yet news

    private PasswordBox PasswordRow(Panel into, Func<string> get, Action<string> set, string hint, string title)
    {
        var box = new PasswordBox { Width = 300, Password = get(), PlaceholderText = L.T("Party password"), PlaceholderEnabled = true };
        box.PasswordChanged += (_, _) => { if (box.Password != get()) { set(box.Password); Ws.SaveSoon(); } };
        Add(Card(SymbolRegular.Password24, title, hint, box, out _), into);
        return box;
    }

    private static Choice[] PartySizes() =>
        new[] { new Choice("2", "2"), new Choice("3", "3"), new Choice("4", "4"), new Choice(L.T("5 (experimental)"), "5"),
                new Choice(L.T("6 (experimental)"), "6") };
    private static string PartySize() => S.Str("party_max") is { Length: > 0 } n ? n : "3";

    /// <summary>Copies text; a clipboard another program holds open is reported (naming it) instead of freezing or
    /// crashing the launcher. True when it was copied.</summary>
    private static bool Copy(string text)
    {
        if (ClipboardText.Set(text, out var holder)) return true;
        Prompt.Tell(L.T("Party"), ClipboardText.Busy(holder));
        return false;
    }

    /// <summary>A code beside its Copy button. The code is read-only text: a click on it copies it all, and a part of it
    /// can be selected and copied with Ctrl+C or the right-click menu (both through <see cref="Copy"/>, not WPF's own
    /// clipboard call, which froze on some PCs). The button reads "Copied" for a moment after a copy.</summary>
    private static StackPanel CodeLine(string label, out Wpf.Ui.Controls.Button button, out System.Windows.Controls.TextBox box)
    {
        var text = new System.Windows.Controls.TextBox
        {
            IsReadOnly = true,
            IsReadOnlyCaretVisible = false,
            BorderThickness = new Thickness(0),
            Background = System.Windows.Media.Brushes.Transparent,
            Padding = new Thickness(4, 2, 4, 2),
            Margin = new Thickness(10, 0, 0, 0),
            MinWidth = 120,
            VerticalAlignment = VerticalAlignment.Center,
            Cursor = System.Windows.Input.Cursors.Hand,
            ToolTip = L.T("Click to copy, or select a part and press Ctrl+C"),
        };
        text.SetResourceReference(ForegroundProperty, "TextFillColorPrimaryBrush");
        Wpf.Ui.Controls.Button copy = null!;
        void CopyAll()
        {
            if (text.Text.Length == 0 || !Copy(text.Text)) return;
            copy.Content = L.T("Copied");
            var back = new DispatcherTimer { Interval = TimeSpan.FromSeconds(1.5) };
            back.Tick += (_, _) => { back.Stop(); copy.Content = label; };
            back.Start();
        }
        copy = SmallButton(label, SymbolRegular.Copy24, (_, _) => CopyAll());
        copy.Margin = new Thickness(0);
        text.PreviewMouseLeftButtonUp += (_, _) =>
        {
            if (text.SelectionLength > 0) return;  // a part was selected by dragging: leave it for Ctrl+C
            text.SelectAll();
            CopyAll();
        };
        text.CommandBindings.Add(new System.Windows.Input.CommandBinding(System.Windows.Input.ApplicationCommands.Copy,
            (_, e) => { Copy(text.SelectionLength > 0 ? text.SelectedText : text.Text); e.Handled = true; },
            (_, e) => { e.CanExecute = text.Text.Length > 0; e.Handled = true; }));
        button = copy;
        box = text;
        return Row(copy, text);
    }

    /// <summary>Shows a code in its line (only when it changed: the page's timer calls this every second, and setting
    /// the same text again would drop a selection being made).</summary>
    private static void ShowCode(System.Windows.Controls.TextBox box, Wpf.Ui.Controls.Button button, string code)
    {
        if (box.Text != code) box.Text = code;
        button.IsEnabled = code.Length > 0;
    }

    /// <summary>Shows the firewall commands. Yes runs them in an administrator PowerShell, No copies them to paste by hand.</summary>
    private static void FixFirewall()
    {
        var port = int.TryParse(S.Str("party_port"), out var p) && p is >= 1 and <= 65535 ? p : NetworkRoute.DefaultPort;
        var script = FirewallFix.Script(port);
        var answer = System.Windows.MessageBox.Show(
            L.T("These lines add Windows Firewall rules that let friends reach your party and remove rules that block the game. Nothing else is changed:") + "\n\n" + script + "\n\n" +
            L.T("Yes: run them now (Windows asks for administrator permission).") + "\n" +
            L.T("No: copy them, then paste them into PowerShell opened as administrator yourself."),
            L.T("Fix firewall issues"), MessageBoxButton.YesNoCancel, MessageBoxImage.Question);
        if (answer == MessageBoxResult.No) Copy(script);
        else if (answer == MessageBoxResult.Yes) FirewallFix.RunElevated(port);
    }

    /// <summary>Runs the connection doctor on this PC's last and previous session logs (names and IPs hidden).
    /// With no log yet the script prints its own usage.</summary>
    private static void CheckConnection()
    {
        var bat = Paths.NetDoctorBat;
        var logs = new[] { GameRunner.SessionLog, Path.Combine(Path.GetDirectoryName(GameRunner.SessionLog)!, "previous_session.log") }
            .Where(File.Exists);
        var args = string.Join(" ", new[] { "--redactnames", "--redactips" }.Concat(logs.Select(log => $"\"{log}\"")));
        var info = new System.Diagnostics.ProcessStartInfo(bat, args) { UseShellExecute = true, WorkingDirectory = Path.GetDirectoryName(bat)! };
        System.Diagnostics.Process.Start(info)?.Dispose();
    }

    /// <summary>The password has a Host row and a Join row: show the stored values (the Join row's password is the
    /// one remembered for the code or address typed there). The party size is the host's alone: a guest takes the host's.</summary>
    private void SyncSharedRows()
    {
        foreach (var (box, password) in new[] { (_joinPassword, S.JoinPassword(S.Str("party_code"))), (_hostPassword, S.PartyPassword) })
            if (box.Password != password) box.Password = password;
        var index = Choices.IndexOf(PartySizes(), PartySize());
        if (_hostSize.SelectedIndex != index) _hostSize.SelectedIndex = index;
    }

    /// <summary>The host's password for a join, or null when cancelled or left empty (a party with a password needs it).</summary>
    private static string? AskPartyPassword(string host, string remembered)
    {
        var password = Prompt.Secret(L.T("Join ") + host, L.T("Type the host's party password."),
            new Prompt.Field(L.T("Password"), remembered, L.T("Party password")), L.T("Join"));
        if (password == null) return null;
        if (password.Trim().Length > 0) return password;
        Prompt.Tell(L.T("No password"), L.T("This party has a password: ask the host for it."));
        return null;
    }

    /// <summary>Join in the list: asks for the host's password (filled with the one last used for that host), then
    /// sets the host's address and party size and starts the game as Play starts it. A running game is never stopped.</summary>
    private async void JoinParty(FoundParty party)
    {
        _joinNote = "";
        if (Ws.Game.Running)
        {
            _joinNote = L.T("Restart the game to join ") + party.Info.Name + ".";
            _partySignature = "\0";
            RefreshParties();
            return;
        }
        if (!party.Info.Password && !party.Info.Open)
        {
            Prompt.Tell(L.T("Join ") + party.Info.Name, L.T("This host has no password and shares a party code: ask the host for it."));
            return;
        }
        var password = "";
        if (party.Info.Password)
        {
            if (AskPartyPassword(party.Info.Name, S.JoinPassword(party.Address)) is not { } typed) return;
            password = typed;
        }
        S.SetJoinPassword(party.Address, password);
        _codeBox.Text = party.Address;  // saved by the row
        Ws.SaveSoon();
        SyncSharedRows();
        _partySignature = "\0";
        RefreshParties();
        SeamlessSettings.PendingHostOptions = PartyDiscovery.AdoptEnv(party.Info, party.Rules);
        try { await StartJoin(); }
        finally { SeamlessSettings.PendingHostOptions = null; }
    }

    /// <summary>The Online party on the Nightwatch VPN route (true: after a yes to a fallback question or Connect anyway,
    /// <paramref name="why"/> says which) or hosting directly again, with the host settings that go with it.</summary>
    private void SetVpnRoute(bool on, string why = HostTypes.WhyAsked)
    {
        if (on) { S.Set(HostTypes.TypeKey, HostTypes.Online); S.Set(HostTypes.WhyKey, why); }
        S.Set(HostTypes.RouteKey, on ? "1" : "0");
        ApplyHostMode(on, Ini.Get("party_discovery", "1") == "1");
        _hostMode.Select(IsLan ? 1 : 0, notify: false);
        ShowHostTypeNote();
        Ws.SaveSoon(); ShowMode(); UpdateInvite(); UpdateVpn();
    }

    /// <summary>Play with the VPN route chosen while the Nightwatch VPN is not installed (removed outside the launcher): the
    /// party hosts directly again, and the player is told.</summary>
    public static void HostDirectlyAgain(LauncherSettings s)
    {
        s.Set(HostTypes.RouteKey, "0");
        Prompt.Tell(L.T("Nightwatch VPN"), L.T("The Nightwatch VPN is not installed any more, so your Online party hosts directly again."));
    }

    /// <summary>An Online host on the VPN route with the VPN installed: Play checks the tunnel (<see cref="ReadyToHostOnline"/>).</summary>
    public static bool HostsOnline(LauncherSettings s) =>
        s.Str("party_mode") == "host" && HostTypes.OnVpnRoute(s) && NightwatchVpn.Backend() != null;

    /// <summary>Play as a host on the VPN route with the tunnel down: no one could reach the party on it, so the player
    /// connects (their own press, VpnIdle's rule) or hosts directly again; there is no "play anyway" (user, 4 Nov).
    /// True when the game may start now; false leaves the player on this page (the VPN bar says why a connect failed).</summary>
    public async Task<bool> ReadyToHostOnline()
    {
        while (_vpn.Busy || _vpnSetup) await Task.Delay(500);
        _adapters = await Task.Run(NetworkRoute.Enumerate);
        if (VpnLobby.TunnelIp(_adapters) != null) return true;
        var pick = Prompt.Choose(L.T("Nightwatch VPN"),
            L.T("This party runs on the Nightwatch VPN, which is not connected, so friends can't join it. Connect, or host directly."),
            L.T("Host directly"), L.T("Connect and play"));
        if (pick == 0) SetVpnRoute(false);
        if (pick != 1) return false;
        await ToggleVpn();
        return VpnLobby.TunnelIp(_adapters) != null;
    }

    /// <summary>The Host connection check before the game starts (friends.md E), for an Online host hosting directly: a
    /// recent result for this network or a new STUN check (~1.5 s). The Nightwatch VPN is offered only when UDP is certainly
    /// blocked or a join failed on this network before; an unclear result hosts directly. True when the game may start
    /// now (No hosts directly); false leaves the player on this page.</summary>
    public async Task<bool> CheckBeforeHosting()
    {
        if (!HostCheck.Applies(S.Str("party_mode") == "host", IsLan || IsPublic, Ini.Get("party_vpn", "auto"), S.Str("party_public_addr"),
                NetworkRoute.VpnLabels(_adapters).Count, NightwatchVpn.Shipped != null))
            return true;
        var port = int.TryParse(S.Str("party_port"), out var p) && p is >= 1 and <= 65535 ? p : NetworkRoute.DefaultPort;
        var stun = S.Str("party_stun");
        var running = Ws.Game.Running;
        var (failedHere, kind) = await Task.Run(async () =>
        {
            var (_, record) = NetworkMemory.Current();
            if (HostCheck.Cached(record, DateTime.UtcNow) is { } cached) return (record?.FailedJoin == true, cached);
            var nat = await NatCheck.RunAsync(port, stun, tryPartyPort: !running);
            if (nat.Kind != NatKind.Unclear) NetworkMemory.RememberCheck(nat.Kind, null);
            return (record?.FailedJoin == true, nat.Kind);
        });
        if (HostCheck.Question(kind, failedHere, ConnectionCheck.LocalProblem(_problems)) is not { } question) return true;
        var pick = Prompt.Choose(question.Title, question.Text, question.No, question.Yes);
        if (pick == 0) return true;
        if (pick != 1) return false;
        return await SwitchToNightwatchVpn(HostTypes.WhyAsked);
    }

    /// <summary>Yes to a fallback question, or Connect anyway: the Online party moves to the Nightwatch VPN route (install on
    /// first use, connect, then the route). The route changes only once the tunnel is up; a failure leaves the player here
    /// with the reason.</summary>
    private async Task<bool> SwitchToNightwatchVpn(string why)
    {
        while (_vpn.Busy || _vpnSetup) await Task.Delay(500);
        _adapters = await Task.Run(NetworkRoute.Enumerate);
        if (VpnLobby.TunnelIp(_adapters) == null) await ToggleVpn();
        if (VpnLobby.TunnelIp(_adapters) == null)
        {
            if (_vpnNote.Length > 0) Prompt.Tell(L.T("Nightwatch VPN"), _vpnNote);
            return false;
        }
        SetVpnRoute(true, why);
        return true;
    }

    /// <summary>The question Connect in the Nightwatch VPN row asks first (user, 10 Dec 2026): a friend invited from the
    /// friends column usually gets in directly. Its buttons: index 0 Connect anyway, 1 Go back and invite friend (the main one).</summary>
    internal static (string Title, string Text, string[] Choices) ConnectQuestion => (L.T("Nightwatch VPN"),
        L.T("Have you tried inviting a friend first? Try playing online with the VPN disconnected and inviting your friend."),
        new[] { L.T("Connect anyway"), L.T("Go back and invite friend") });

    /// <summary>The Nightwatch VPN row's button: Connect asks <see cref="ConnectQuestion"/> first; Disconnect (the tunnel up
    /// while the party hosts directly) disconnects.</summary>
    private async Task VpnRowClick()
    {
        if (_vpn.Busy || _vpnSetup || _changingHost) return;
        if (VpnLobby.TunnelIp(_adapters) != null) { await ToggleVpn(); return; }
        var (title, text, choices) = ConnectQuestion;
        var pick = Prompt.Choose(title, text, choices);
        if (pick == 1)
        {
            if (MainWindow.Instance is { FriendsAvailable: true } window) window.ShowFriends(true);
            else Prompt.Tell(L.T("Friends"), L.T("Turn on Online features under Advanced networking and troubleshooting to invite friends."));
            return;
        }
        if (pick == 0) await SwitchToNightwatchVpn(HostTypes.WhyPlayer);
    }

    /// <summary>"Check my connection": the STUN check, UPnP (a temporary mapping, removed again) and what this network's
    /// record says, in a message without addresses. The result is remembered for this network.</summary>
    private async void CheckMyConnection(Wpf.Ui.Controls.Button button)
    {
        button.IsEnabled = false;
        try
        {
            var port = int.TryParse(S.Str("party_port"), out var p) && p is >= 1 and <= 65535 ? p : NetworkRoute.DefaultPort;
            var stun = S.Str("party_stun");
            var running = Ws.Game.Running;
            var local = NetworkRoute.SelectLan(_adapters)?.IpText ?? "";
            var lines = await Task.Run(async () =>
            {
                var natTask = NatCheck.RunAsync(port, stun, tryPartyPort: !running);
                // While the game runs it holds the port and its own mapping: never touched.
                var upnp = running ? new UpnpReport(UpnpState.Skipped, "") : await UpnpCheck.RunAsync(port, local, TimeSpan.FromSeconds(8));
                var nat = await natTask;
                var outside = NatCheck.ClassifyOutside(upnp.ExternalIp, nat.Public?.Address.ToString() ?? "");
                if (nat.Kind != NatKind.Unclear) NetworkMemory.RememberCheck(nat.Kind, upnp.State);
                var (known, record) = NetworkMemory.Current();
                return HostCheck.Lines(nat, upnp, outside, known, record?.FailedJoin == true);
            });
            Prompt.Tell(L.T("Check my connection"), string.Join("\n", lines));
        }
        finally { button.IsEnabled = true; }
    }

    /// <summary>True when the host's Online party is on the Nightwatch VPN route and the VPN is not installed.</summary>
    public static bool NeedsVpn(LauncherSettings s) =>
        s.Str("party_mode") == "host" && HostTypes.OnVpnRoute(s) && NightwatchVpn.Backend() == null;

    /// <summary>One set of the Nightwatch VPN's controls: its state and its one button (Install, then Connect / Disconnect).
    /// Host shows the bar above the password, Join inside the lobbies card.</summary>
    private sealed record VpnUi(System.Windows.Shapes.Ellipse Dot, TextBlock Status, TextBlock Note, Wpf.Ui.Controls.ProgressRing Ring, Wpf.Ui.Controls.Button Button, Wpf.Ui.Controls.Button Uninstall, UIElement[] Shown);

    private VpnUi NewVpnUi(Func<VpnUi, UIElement[]> shown, bool host = false)
    {
        var status = Text("", "RowTitle");
        status.VerticalAlignment = VerticalAlignment.Center;
        status.Margin = new Thickness(0, 0, 12, 0);
        var note = Text("", "Faint");
        note.TextWrapping = TextWrapping.Wrap;
        var ring = new Wpf.Ui.Controls.ProgressRing { Width = 18, Height = 18, IsIndeterminate = true, Margin = new Thickness(0, 0, 10, 0), Visibility = Visibility.Collapsed };
        var button = SmallButton(L.T("Install"), SymbolRegular.ArrowDownload24, async (_, _) => await VpnBarClick(host));
        button.VerticalAlignment = VerticalAlignment.Center;
        var uninstall = SmallButton(L.T("Uninstall"), SymbolRegular.Delete24, async (_, _) => await UninstallVpn());
        uninstall.VerticalAlignment = VerticalAlignment.Center;
        uninstall.Margin = new Thickness(8, 0, 0, 0);
        // The state dot left of the status (user, 4 Nov): green connected, red disconnected; the buttons stay plain.
        var dot = new System.Windows.Shapes.Ellipse { Width = 10, Height = 10, Margin = new Thickness(0, 0, 8, 0), VerticalAlignment = VerticalAlignment.Center };
        var ui = new VpnUi(dot, status, note, ring, button, uninstall, Array.Empty<UIElement>());
        ui = ui with { Shown = shown(ui) };
        _vpnUis.Add(ui);
        return ui;
    }
    private readonly List<VpnUi> _vpnUis = new();
    private static readonly System.Windows.Media.SolidColorBrush VpnUpDot = FrozenBrush(0x4C, 0xAF, 0x50);
    private static readonly System.Windows.Media.SolidColorBrush VpnDownDot = FrozenBrush(0xE5, 0x39, 0x35);
    private static System.Windows.Media.SolidColorBrush FrozenBrush(byte r, byte g, byte b)
    {
        var brush = new System.Windows.Media.SolidColorBrush(System.Windows.Media.Color.FromRgb(r, g, b));
        brush.Freeze();
        return brush;
    }

    /// <summary>The VPN bar: Join's inside the lobbies card; the host's under the Party type while an Online party runs on
    /// the VPN route (Disconnect = host directly again; Uninstall is in the Nightwatch VPN row under Advanced).</summary>
    private Border VpnBar(bool host = false)
    {
        Border? bar = null;
        var ui = NewVpnUi(_ => new UIElement[] { bar! }, host);
        var right = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center, Children = { ui.Ring, ui.Button, ui.Uninstall } };
        if (host)
        {
            // The route chosen but the tunnel down (it went idle, or the launcher restarted): Connect, or this.
            _hostDirect = SmallButton(L.T("Host directly"), SymbolRegular.ArrowHookUpLeft24, (_, _) => { if (!_vpn.Busy && !_vpnSetup) SetVpnRoute(false); });
            _hostDirect.Margin = new Thickness(8, 0, 0, 0);
            _hostDirect.Visibility = Visibility.Collapsed;
            right.Children.Add(_hostDirect);
        }
        DockPanel.SetDock(right, Dock.Right);
        bar = new Border
        {
            Child = new DockPanel { Children = { right, new StackPanel { VerticalAlignment = VerticalAlignment.Center, Children =
                { new StackPanel { Orientation = Orientation.Horizontal, Children = { ui.Dot, ui.Status } }, ui.Note } } } },
            BorderThickness = new Thickness(1), CornerRadius = new CornerRadius(8), Padding = new Thickness(14, 10, 14, 10),
            Margin = new Thickness(14, 8, 14, 4), Visibility = Visibility.Collapsed,
        };
        bar.SetResourceReference(Border.BorderBrushProperty, "CardStrokeColorDefaultBrush");
        _vpnUis[^1] = ui with { Shown = new UIElement[] { bar } };
        if (host) _hostVpnUi = _vpnUis[^1];
        return bar;
    }

    /// <summary>The bar's button. The host's bar on the VPN route: Disconnect hosts directly again once the tunnel is down.</summary>
    private async Task VpnBarClick(bool host)
    {
        if (_vpn.Busy || _vpnSetup) return;
        if (NightwatchVpn.Backend() == null) { await InstallVpn(); return; }
        var wasUp = VpnLobby.TunnelIp(_adapters) != null;
        await ToggleVpn();
        if (host && wasUp && IsPublic && VpnLobby.TunnelIp(_adapters) == null) SetVpnRoute(false);
    }

    /// <summary>Installs OpenVPN once the player agreed, then connects (the Join side's Install, and the Co-op tab's offer).</summary>
    private async Task InstallVpn()
    {
        if (await SetUpOpenVpn() == null) { RunCheck(); return; }
        if (VpnLobby.TunnelIp(_adapters) == null) await ToggleVpn();
        RunCheck();
    }

    /// <summary>Removes OpenVPN and its network components, disconnecting first. The personal key and certificate stay:
    /// enrolling is limited per day, and a ban is per install, so a reinstall must not make a new one.</summary>
    private async Task UninstallVpn()
    {
        if (_vpn.Busy || _vpnSetup || NightwatchVpn.Backend() is not { } gui) return;
        if (Ws.Game.Running) { Prompt.Tell(L.T("Nightwatch VPN"), L.T("Close the game before uninstalling the Nightwatch VPN.")); return; }
        _adapters = await Task.Run(NetworkRoute.Enumerate);
        var up = VpnLobby.TunnelIp(_adapters) != null;
        if (up && !NightwatchVpn.OwnedHere) { _vpnNote = L.T("Another launcher window holds the connection."); UpdateVpn(); return; }
        if (!Prompt.Confirm(L.T("Uninstall Nightwatch VPN"),
                WineHost.IsWine
                    ? L.T("This ends the connection, removes the Nightwatch connection from NetworkManager and deletes the key files in ~/.local/share/nightwatch-vpn. NetworkManager's OpenVPN plugin stays. Your personal VPN key stays in the launcher for a later setup.")
                    : L.T("This removes OpenVPN GUI and its network components, and ends the connection. Windows may ask for administrator permission. Your personal VPN key stays on this PC for a later install."),
                L.T("Uninstall")))
            return;
        if (up)
        {
            await ToggleVpn();
            if (VpnLobby.TunnelIp(_adapters) != null) return;
        }
        _vpnSetup = true;
        _vpnNote = L.T("Uninstalling…");
        UpdateVpn();
        await Task.Run(() => NightwatchVpn.ExitGui(gui));
        var result = WineHost.IsWine
            ? await LinuxVpn.RemoveAsync() ? OpenVpnSetupResult.Installed : OpenVpnSetupResult.Failed
            : await OpenVpnSetup.UninstallAsync();
        _vpnSetup = false;
        _vpnNote = result switch
        {
            OpenVpnSetupResult.Installed => L.T("Nightwatch VPN uninstalled."),
            OpenVpnSetupResult.Declined => L.T("Uninstall was cancelled, so nothing was removed."),
            OpenVpnSetupResult.Busy => L.T("Another installer is running. Wait for it to finish and press Uninstall again."),
            OpenVpnSetupResult.Failed when WineHost.IsWine => L.T("The Nightwatch connection could not be removed. Remove it in NetworkManager (connection Nightwatch) or run: ") + LinuxVpn.ManualCommand("remove"),
            OpenVpnSetupResult.NotOurs => L.T("This OpenVPN was not installed by Nightwatch Co-op. Remove it in Windows Settings, under Apps."),
            OpenVpnSetupResult.Tampered or OpenVpnSetupResult.Missing => L.T("The OpenVPN installer in this package is damaged or missing. Reinstall Nightwatch Co-op, or play with UPnP, VPN or LAN."),
            _ => L.T("OpenVPN could not be removed. Try again, or remove it in Windows Settings, under Apps."),
        };
        // Without the VPN the Online party hosts directly.
        if (result == OpenVpnSetupResult.Installed && S.Str(HostTypes.RouteKey) == "1") SetVpnRoute(false);
        UpdateVpn();
        RunCheck();
    }

    private static string BuildVersion() =>
        (typeof(PlayPage).Assembly.GetCustomAttributes(typeof(System.Reflection.AssemblyInformationalVersionAttribute), false)
            .OfType<System.Reflection.AssemblyInformationalVersionAttribute>().FirstOrDefault()?.InformationalVersion ?? "").Split('+')[0];

    /// <summary>The Co-op tab on a PC without OpenVPN offers the setup once per launcher version: a new install, and again after an update.</summary>
    private void OfferVpnSetup() => Dispatcher.BeginInvoke(DispatcherPriority.ApplicationIdle, async () =>
    {
        if (_previewPublic != null || NightwatchVpn.Shipped == null || NightwatchVpn.Backend() != null || _vpn.Busy || _vpnSetup) return;
        // A host's Online party installs it at the first yes or Connect (it hosts directly first), so only Join offers it.
        if (S.Str("party_mode") == "host") return;
        if (WineHost.IsWine) return;  // Linux: the player presses Install / Connect (it may need a terminal, so it is never a surprise)
        var version = BuildVersion();
        if (S.Str("party_vpn_offered") == version) return;
        S.Set("party_vpn_offered", version);
        Ws.SaveSoon();
        await InstallVpn();
    });

    /// <summary>First use under Wine / Proton (Linux, Steam Deck): enrolls, writes the key files and the profile into
    /// ~/.local/share/nightwatch-vpn and has the helper script add the NetworkManager connection. If the script cannot run from
    /// inside Proton, or NetworkManager's OpenVPN plugin is missing, the player gets the exact commands with a copy button.
    /// Null: nothing to connect with yet.</summary>
    private async Task<string?> SetUpLinuxVpn(bool agreed = false)
    {
        if (NightwatchVpn.Shipped is not { } endpoint) return null;
        if (LinuxVpn.Dir == null)
        {
            Prompt.Tell(L.T("Nightwatch VPN"), L.T("The Linux home folder could not be found from inside Proton, so the Nightwatch VPN cannot be set up here. You can still play with UPnP, VPN or LAN."));
            return null;
        }
        if (!agreed && !Prompt.Confirm(L.T("Set up online play"),
                L.T("Online play uses the Nightwatch VPN network. On Linux and Steam Deck it runs through NetworkManager's OpenVPN: setup adds one connection called Nightwatch and keeps its key files in ~/.local/share/nightwatch-vpn. If NetworkManager's OpenVPN plugin is missing, the next window shows the commands to install it."),
                L.T("Set up and continue"), L.T("Want to know more?"), OpenVpnSetup.LearnMoreUrl))
            return null;
        _vpnSetup = true;
        _vpnNote = L.T("Setting up online play…");
        UpdateVpn();
        var result = LinuxVpnResult.Failed;
        try
        {
            var install = await NightwatchVpn.ReadyAsync(endpoint, Paths.ConfigDir);
            await Task.Run(() => NightwatchVpn.WriteLinuxFiles(install));
            result = await LinuxVpn.RunAsync("setup", 60);
        }
        catch (VpnException e) { _vpnSetup = false; _vpnNote = VpnMessage(e); UpdateVpn(); return null; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Security.Cryptography.CryptographicException)
        {
            _vpnSetup = false;
            _vpnNote = L.T("Could not write the VPN key files in the Linux home folder.");
            UpdateVpn();
            return null;
        }
        _vpnSetup = false;
        _vpnNote = result == LinuxVpnResult.Ok ? "" : HostMessage(result);
        UpdateVpn();
        if (result != LinuxVpnResult.Ok) TellHostSetup(result, "setup");
        UpdateVpn();
        return NightwatchVpn.Backend();
    }

    private static string HostMessage(LinuxVpnResult host) => host switch
    {
        LinuxVpnResult.NoHost => L.T("The launcher could not run the Nightwatch VPN setup on the Linux side. Run the command it shows in a terminal."),
        LinuxVpnResult.NoNmcli or LinuxVpnResult.NoPlugin => L.T("NetworkManager's OpenVPN plugin is not installed."),
        LinuxVpnResult.NmDown => L.T("NetworkManager is not running."),
        LinuxVpnResult.Denied => L.T("NetworkManager did not allow the launcher to change connections. Run the command it shows in a terminal of your own desktop session."),
        LinuxVpnResult.NoProfile or LinuxVpnResult.NoConnection => L.T("The Nightwatch connection is missing in NetworkManager. Press Install to set it up again."),
        _ => L.T("NetworkManager could not start the connection."),
    };

    /// <summary>What to do by hand: the exact commands and a button that copies them. Failed (no usable detail) only gets the note.</summary>
    private void TellHostSetup(LinuxVpnResult host, string verb)
    {
        if (host is LinuxVpnResult.Ok or LinuxVpnResult.Failed) return;
        var steamOs = host is LinuxVpnResult.NoPlugin or LinuxVpnResult.NoNmcli;
        var command = steamOs ? LinuxVpn.SteamOsCommands(verb) : LinuxVpn.ManualCommand(verb);
        var message = steamOs
            ? L.T("The Nightwatch VPN on Linux needs NetworkManager's OpenVPN plugin. On a Steam Deck switch to Desktop Mode, open Konsole and run these lines once (the first lines unlock the read-only system; a SteamOS update can remove the plugin again). On other distributions install the plugin your distribution calls network-manager-openvpn or NetworkManager-openvpn, then run the last line only. When it says ok, come back here: the launcher notices.")
            : host == LinuxVpnResult.Denied
                ? L.T("NetworkManager did not allow the launcher to do this from inside Proton. Open a terminal in your own desktop session (on a Steam Deck: Desktop Mode, Konsole) and run this line. When it says ok, come back here: the launcher notices.")
                : L.T("The launcher could not do this step from inside Proton. Open a terminal (on a Steam Deck: Desktop Mode, Konsole) and run this line once. When it says ok, come back here: the launcher notices.");
        if (Prompt.Choose(L.T("Nightwatch VPN on Linux"), message + "\n\n" + command, L.T("Close"), L.T("Copy the commands")) == 1)
            ClipboardText.Set(command);
    }

    /// <summary>First use on a PC without OpenVPN: the player agrees, then the shipped installer runs (one UAC prompt).
    /// Cancel installs nothing. Null: no OpenVPN to connect with, and the note says why. <paramref name="agreed"/>: the player
    /// already said yes to installing it (a party move's question in game said so), so the launcher does not ask again.</summary>
    private async Task<string?> SetUpOpenVpn(bool agreed = false)
    {
        if (WineHost.IsWine) return await SetUpLinuxVpn(agreed);
        if (!File.Exists(OpenVpnSetup.PackagedMsi))
        {
            Prompt.Tell(L.T("Nightwatch VPN"), L.T("The OpenVPN installer in this package is damaged or missing. Reinstall Nightwatch Co-op, or play with UPnP, VPN or LAN."));
            return null;
        }
        if (!agreed && !Prompt.Confirm(L.T("Set up online play"),
                L.T("Online play uses the Nightwatch VPN network. Setup will install OpenVPN GUI and the required networking components. Windows may ask for administrator permission."),
                L.T("Install and continue"), L.T("Want to know more?"), OpenVpnSetup.LearnMoreUrl))
            return null;
        _vpnSetup = true;
        _vpnNote = L.T("Setting up online play…");
        UpdateVpn();
        var result = await OpenVpnSetup.InstallAsync();
        _vpnSetup = false;
        _vpnNote = result switch
        {
            OpenVpnSetupResult.Installed when NightwatchVpn.Backend() != null => "",
            OpenVpnSetupResult.Declined => L.T("Setup was cancelled, so nothing was installed. You can still play with UPnP, VPN or LAN."),
            OpenVpnSetupResult.Busy => L.T("Another installer is running. Wait for it to finish and press Connect again."),
            OpenVpnSetupResult.Tampered or OpenVpnSetupResult.Missing => L.T("The OpenVPN installer in this package is damaged or missing. Reinstall Nightwatch Co-op, or play with UPnP, VPN or LAN."),
            _ => L.T("OpenVPN could not be installed. You can still play with UPnP, VPN or LAN."),
        };
        UpdateVpn();
        return NightwatchVpn.Backend();
    }

    /// <summary>Connect / Disconnect: sets up OpenVPN and enrolls on first use, renews when due, then OpenVPN GUI runs the
    /// tunnel. The state holds until the tunnel's adapter confirms it (<see cref="WatchVpn"/>).</summary>
    /// <summary>MainWindow asks on a timer and when the player may need the tunnel (VpnIdle): drops a tunnel left idle,
    /// brings back one the player wanted. Uses the same connect / disconnect path as the button.</summary>
    public async Task VpnIdleCheck(VpnIdleTrigger trigger, bool windowActive, DateTime? inactiveSince)
    {
        if (NightwatchVpn.Shipped == null || NightwatchVpn.Backend() == null || !_vpnWanted) return;
        _adapters = await Task.Run(NetworkRoute.Enumerate);
        var state = new VpnIdleState(_vpnWanted, NightwatchVpn.OwnedHere,
            VpnLobby.TunnelIp(_adapters) != null, _vpn.Busy || _vpnSetup, Ws.Game.Running, windowActive, inactiveSince, DateTime.UtcNow);
        switch (VpnIdle.Decide(state, trigger))
        {
            case VpnIdleAction.Disconnect:
                await ToggleVpn(byPlayer: false);
                _vpnNote = L.T("Disconnected while idle; it reconnects when you need it.");
                UpdateVpn();
                break;
            case VpnIdleAction.Connect:
                await ToggleVpn(byPlayer: false);
                break;
        }
    }

    private async Task ToggleVpn(bool byPlayer = true, bool agreed = false)
    {
        if (NightwatchVpn.Shipped is not { } endpoint || _vpn.Busy || _vpnSetup) return;
        _adapters = await Task.Run(NetworkRoute.Enumerate);
        var up = VpnLobby.TunnelIp(_adapters) != null;
        if (up && !NightwatchVpn.OwnedHere) return;
        if (up && NightwatchVpn.Backend() == null) { _vpnNote = L.T("Could not start the connection through OpenVPN."); UpdateVpn(); return; }
        if (NightwatchVpn.Backend() is not { } gui)
        {
            if (await SetUpOpenVpn(agreed) is not { } installed) return;
            gui = installed;
        }
        _vpnNote = "";
        try
        {
            if (up)
            {
                if (byPlayer) _vpnWanted = false;  // a manual Disconnect stays off until Connect
                _vpn.BeginDisconnect(DateTime.UtcNow);
                UpdateVpn();
                await Task.Run(() => NightwatchVpn.Disconnect(gui));
            }
            else
            {
                if (!NightwatchVpn.TryOwn())
                {
                    _vpnNote = L.T("Another launcher window holds the connection.");
                    UpdateVpn();
                    return;
                }
                if (byPlayer) _vpnWanted = true;
                _vpn.BeginConnect(DateTime.UtcNow);
                UpdateVpn();
                var install = await NightwatchVpn.ReadyAsync(endpoint, Paths.ConfigDir);
                await Task.Run(() => NightwatchVpn.Connect(install, gui));
            }
            await WatchVpn(gui);
            return;
        }
        catch (VpnException e)
        {
            _vpnNote = VpnMessage(e);
            if (e.Failure == VpnFailure.Host) { _vpn.Abort(false); UpdateVpn(); TellHostSetup(e.Host, "up"); }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.ComponentModel.Win32Exception or System.Security.Cryptography.CryptographicException)
        {
            _vpnNote = L.T("Could not start the connection through OpenVPN.");
        }
        _vpn.Abort(VpnLobby.TunnelIp(_adapters) != null);
        if (_vpn.Phase == VpnPhase.Off) NightwatchVpn.ReleaseOwnership();
        RefreshRoute();
        UpdateVpn();
    }

    /// <summary>Until the adapter confirms the change or the time is up. A connection that timed out is called off, so it
    /// cannot come up later unasked.</summary>
    private async Task WatchVpn(string gui)
    {
        var connecting = _vpn.Phase == VpnPhase.Connecting;
        while (_vpn.Busy)
        {
            await Task.Delay(500);
            _adapters = await Task.Run(NetworkRoute.Enumerate);
            _vpn.Observe(VpnLobby.TunnelIp(_adapters) != null, DateTime.UtcNow);
        }
        if (_vpn.TimedOut)
        {
            _vpnNote = connecting
                ? L.T("The connection did not come up: the VPN server may be full, or a firewall blocks it. You can still play with UPnP, VPN or LAN.")
                : WineHost.IsWine
                    ? L.T("NetworkManager did not confirm the disconnect. Disconnect Nightwatch in its network menu, or run: ") + LinuxVpn.ManualCommand("down")
                    : L.T("OpenVPN did not confirm the disconnect. Check its tray icon.");
            if (connecting) await Task.Run(() => NightwatchVpn.Disconnect(gui));
        }
        if (_vpn.Phase == VpnPhase.Off) NightwatchVpn.ReleaseOwnership();
        RefreshRoute();
        UpdateVpn();
    }

    private static string VpnMessage(VpnException e) => e.Failure switch
    {
        VpnFailure.Blocked => L.T("This install is blocked."),
        VpnFailure.RateLimited => NightwatchVpn.FormatSignUpLimit(e.RetryAfterSeconds),
        VpnFailure.PinMismatch => L.T("The VPN server could not prove who it is, so nothing was sent."),
        VpnFailure.Unreachable => L.T("Could not reach the VPN server. Check your connection and try again."),
        VpnFailure.Protect => L.T("Could not read the VPN keys for this Windows user."),
        VpnFailure.Host => HostMessage(e.Host),
        _ => L.T("The VPN server refused the request."),
    };

    /// <summary>The renders' VPN state (SaveEditorShots --host-tab): installed and connected, without a VPN on the PC.</summary>
    internal (bool Installed, bool Up)? PreviewVpn { get; set; }

    private void UpdateVpn()
    {
        var up = PreviewVpn?.Up ?? VpnLobby.TunnelIp(_adapters) != null;
        var busy = _vpn.Busy || _vpnSetup;
        var installed = PreviewVpn?.Installed ?? NightwatchVpn.Backend() != null;
        var shown = NightwatchVpn.Shipped != null || _previewPublic != null ? Visibility.Visible : Visibility.Collapsed;
        var note = _vpnNote.Length > 0 ? _vpnNote : _vpn.Phase == VpnPhase.Disconnecting ? L.T("Disconnecting…") : busy ? L.T("Connecting…") : "";
        foreach (var ui in _vpnUis)
        {
            foreach (var element in ui.Shown) element.Visibility = shown;
            ui.Status.Text = !installed ? L.T("Nightwatch VPN not installed") : up ? L.T("Nightwatch VPN connected") : L.T("Nightwatch VPN disconnected");
            ui.Button.Content = !installed ? L.T("Install") : up ? L.T("Disconnect") : L.T("Connect");
            ui.Button.Icon = new SymbolIcon { Symbol = !installed ? SymbolRegular.ArrowDownload24 : SymbolRegular.Globe24 };
            ui.Dot.Fill = up ? VpnUpDot : VpnDownDot;
            ui.Dot.Visibility = installed ? Visibility.Visible : Visibility.Collapsed;
            // A tunnel another launcher window or program holds is not ours to close (ToggleVpn refuses it too).
            ui.Button.IsEnabled = !busy && !_changingHost && !(up && !NightwatchVpn.OwnedHere && PreviewVpn == null);
            ui.Uninstall.Visibility = installed ? Visibility.Visible : Visibility.Collapsed;
            ui.Uninstall.IsEnabled = !busy && !_changingHost && !(up && !NightwatchVpn.OwnedHere && PreviewVpn == null);
            ui.Ring.Visibility = busy ? Visibility.Visible : Visibility.Collapsed;
            SetHint(ui.Note, note);
        }
        UpdateHostVpn(up, busy, installed, note);
        if (NightwatchVpn.Shipped == null) return;
        // A tunnel of ours from before this launcher started (a crash) belongs to whoever closes it next.
        if (up && !NightwatchVpn.OwnedHere && !_vpn.Busy && File.Exists(NightwatchVpn.ProfilePath)) NightwatchVpn.TryOwn();
        if (up && !busy) _vpnNote = "";
    }

    /// <summary>The host's VPN controls (user, 10 Dec 2026): the bar under the Party type only while the Online party runs on
    /// the VPN route (connected: the reason and Disconnect; down: Connect or Host directly), never Uninstall there; the
    /// Nightwatch VPN row under Advanced with the state, Connect (hidden while the bar has Disconnect) and Uninstall.</summary>
    private void UpdateHostVpn(bool up, bool busy, bool installed, string note)
    {
        var onRoute = S.Str("party_mode") == "host" && IsPublic;
        if (!onRoute) _hostVpnBar.Visibility = Visibility.Collapsed;
        var bar = _hostVpnUi;
        bar.Uninstall.Visibility = Visibility.Collapsed;
        _hostDirect.Visibility = onRoute && !up && !busy ? Visibility.Visible : Visibility.Collapsed;
        _hostDirect.IsEnabled = !_changingHost;
        if (onRoute && note.Length == 0)
            SetHint(bar.Note, up
                ? S.Str(HostTypes.WhyKey) == HostTypes.WhyPlayer
                    ? L.T("You connected the Nightwatch VPN, so this party runs on it. Disconnect hosts directly again.")
                    : L.T("Friends could not reach you directly, so this party runs on the Nightwatch VPN. Disconnect hosts directly again.")
                : L.T("This party runs on the Nightwatch VPN: connect it, or host directly."));

        var lockedElsewhere = up && !NightwatchVpn.OwnedHere && PreviewVpn == null;
        _vpnRowConnect.Content = up ? L.T("Disconnect") : L.T("Connect");
        _vpnRowConnect.Visibility = up && onRoute ? Visibility.Collapsed : Visibility.Visible;
        _vpnRowConnect.IsEnabled = !busy && !_changingHost && !lockedElsewhere;
        _vpnRowUninstall.Visibility = installed ? Visibility.Visible : Visibility.Collapsed;
        _vpnRowUninstall.IsEnabled = !busy && !_changingHost && !lockedElsewhere;
        SetHint(_vpnRowHint, note.Length > 0 ? note
            : !installed ? L.T("Not installed. Online parties connect directly first.")
            : up && onRoute ? L.T("Connected: this party runs on it (Disconnect is on the Party type above).")
            : up ? L.T("Connected; this party still hosts directly.")
            : L.T("Installed, not connected. Online parties connect directly first."));
    }

    /// <summary>Join in the VPN lobby's list: asks for the password, then starts the game as Play starts it. The address
    /// and the password stay in memory for this start (SeamlessSettings.PendingJoin).</summary>
    private async void JoinLobbyGame(LobbyGame game, bool invade = false)
    {
        if (Ws.Game.Running)
        {
            Prompt.Tell(L.T("Join ") + game.Name, L.T("Restart the game to join ") + game.Name + ".");
            return;
        }
        var password = "";
        if (invade)
        {
            if (!Prompt.Confirm(L.T("Invade"), string.Format(L.T("Invade {0}'s world? You join as a hostile phantom: the host and their guests can kill you and you can kill them. You go home when you die or when they die."), game.Name), L.T("Invade")))
                return;
        }
        else if (game.Password)
        {
            if (AskPartyPassword(game.Name, "") is not { } typed) return;
            password = typed;
        }
        SeamlessSettings.PendingJoin = (game.JoinCode, password);
        SeamlessSettings.PendingInvade = invade;
        // The lobby tells the slots, and the host's start-up rules when it relays them (type 15): the join is not refused for them.
        var hostOptions = new Dictionary<string, string>(game.Rules ?? new Dictionary<string, string>());
        if (PartyDiscovery.PartySize(game.Max) is { } size) hostOptions["BB_PARTY_MAX"] = size;
        if (hostOptions.Count > 0) SeamlessSettings.PendingHostOptions = hostOptions;
        try { await MainWindow.Instance!.PlayOrStopAsync(); }
        finally { SeamlessSettings.PendingJoin = null; SeamlessSettings.PendingInvade = false; SeamlessSettings.PendingHostOptions = null; }
    }

    // The Nocturne manifest for the Join rows (which host versions can be fetched): read in the background, again after 5 min.
    private ModManifest? _rowManifest;
    private long _rowManifestAt = long.MinValue;

    private void RefreshRowManifest()
    {
        if (Environment.TickCount64 - _rowManifestAt < 5 * 60 * 1000) return;
        _rowManifestAt = Environment.TickCount64;
        _ = Task.Run(async () =>
        {
            try { _rowManifest = await CuratedMods.FetchManifestAsync(); }
            catch (Exception e) when (e is System.Net.Http.HttpRequestException or TaskCanceledException or FormatException or InvalidDataException) { }
        });
    }

    /// <summary>"Use Nocturne X and join": a heads-up (with the download size when it must be fetched), the switch to that
    /// version in Nocturne mode, then the join as usual. The row's hint shows the download.</summary>
    private void UseNocturneAndJoin(LobbyGame game, string version, TextBlock? hint) =>
        UseNocturneAndJoin(game.Name, version, hint, () => JoinLobbyGame(game), () => _lobbySignature = "\0");

    /// <summary>The same for any list's row: <paramref name="join"/> after the switch; <paramref name="redraw"/> makes that
    /// list draw again.</summary>
    private async void UseNocturneAndJoin(string hostName, string version, TextBlock? hint, Action join, Action? redraw = null)
    {
        if (Ws.Game.Running)
        {
            Prompt.Tell(L.T("Join ") + hostName, L.T("Restart the game to join ") + hostName + ".");
            return;
        }
        var dir = GameEnvironment.ModsDir(S);
        var manifest = _rowManifest;
        var installed = await Task.Run(() => CuratedMods.Installed(dir, manifest));
        var download = !(installed.Kind == InstalledKind.Known && string.Equals(installed.Version, version, StringComparison.OrdinalIgnoreCase));
        var mb = manifest?.Find(version) is { } entry ? (int)Math.Ceiling(entry.Size / 1e6) : 0;
        var text = download
            ? string.Format(L.T("{0} plays with Nocturne {1}. It is downloaded now ({2} MB) and your game switches to Nocturne mode (your other mods are paused; My mods brings them back). Continue?"), hostName, version, mb)
            : string.Format(L.T("{0} plays with Nocturne {1}. Your game switches to Nocturne mode (your other mods are paused; My mods brings them back). Continue?"), hostName, version);
        if (!Prompt.Confirm(L.T("Nocturne"), text, download ? L.T("Download and join") : L.T("Switch and join"))) return;
        try
        {
            var progress = new Progress<double>(f => { if (hint != null) SetHint(hint, string.Format(L.T("Downloading Nocturne {0}: {1}%"), version, (int)(f * 100))); });
            await CuratedMods.UseNocturneAsync(S, dir, version, manifest, progress);
            Ws.SaveSoon();
        }
        catch (Exception e) when (e is IOException or InvalidDataException or System.Net.Http.HttpRequestException or TaskCanceledException or UnauthorizedAccessException)
        {
            Prompt.Tell(L.T("Nocturne"), L.F($"Nocturne could not be set up: {e.Message}"));
            redraw?.Invoke();
            return;
        }
        redraw?.Invoke();
        join();
    }

    /// <summary>"Build world and join": a heads-up (Nocturne's download size when it must be fetched, and the build), then
    /// CuratedMods.UseWorldAsync builds or reuses the host's world and plays it, then the join as usual.</summary>
    private void UseWorldAndJoin(LobbyGame game, JoinChoice advice, TextBlock? hint) =>
        UseWorldAndJoin(game.Name, game.Mods, advice, hint, () => JoinLobbyGame(game), () => _lobbySignature = "\0");

    /// <summary>The same for a party heard on the network (the label of its 'M' datagram, PartyDiscovery.ParseMods).</summary>
    private void UseWorldAndJoin(FoundParty party, JoinChoice advice, TextBlock? hint) =>
        UseWorldAndJoin(party.Info.Name, party.Mods, advice, hint, () => JoinParty(party), () => _partySignature = "\0");

    private async void UseWorldAndJoin(string hostName, string hostLabel, JoinChoice advice, TextBlock? hint, Action join, Action redraw)
    {
        if (Ws.Game.Running)
        {
            Prompt.Tell(L.T("Join ") + hostName, L.T("Restart the game to join ") + hostName + ".");
            return;
        }
        if (_worldBuilding) return;
        var dir = GameEnvironment.ModsDir(S);
        var manifest = _rowManifest;
        // The base by content: folders here under any name (CuratedMods.ResolveBase); only a missing Nocturne is fetched.
        var built = await Task.Run(() => CuratedMods.HasWorld(dir, advice.Code!, advice.Check!, advice.Base));
        var missing = built ? new List<string>() : (await Task.Run(() => CuratedMods.ResolveBase(dir, advice.Base, manifest))).Missing;
        var download = advice.Version is { } version && missing.Contains(CuratedMods.LabelKey + "@" + version.ToLowerInvariant());
        var mb = download && manifest?.Find(advice.Version!) is { } entry ? (int)Math.Ceiling(entry.Size / 1e6) : 0;
        var text = (advice.Version != null
                ? string.Format(L.T("{0} plays a randomized world on Nocturne {1}."), hostName, advice.Version)
                : string.Format(L.T("{0} plays a randomized world."), hostName)) + " " +
            (download ? string.Format(L.T("Nocturne {0} is downloaded first ({1} MB)."), advice.Version, mb) + " " : "") +
            (built ? "" : L.T("Your launcher builds the same world from your game files (about a minute).") + " ") +
            L.T("Your game switches to that world, with its own saves; your mods come back when you pick another game mode on the Mods page. Continue?");
        if (!Prompt.Confirm(L.T("Randomized world"), text, built ? L.T("Switch and join") : L.T("Build and join"))) return;
        _worldBuilding = true;
        ShowWorldBuild(0, string.Format(L.T("Setting up {0}'s world…"), hostName));
        try
        {
            var progress = new Progress<double>(f => ShowWorldBuild(f, string.Format(L.T("Downloading Nocturne {0}: {1}%"), advice.Version, (int)(f * 100))));
            await CuratedMods.UseWorldAsync(S, dir, advice, manifest, progress,
                () => Dispatcher.Invoke(() => ShowWorldBuild(0, L.T("Building the world…"))), hostLabel: hostLabel,
                buildProgress: (f, step) => Dispatcher.Invoke(() => ShowWorldBuild(f, L.T("Building the world…") + " " + step + " " + (int)(f * 100) + " %")));
            WorldSaves.NameForGuest(S, hostName);
            Ws.SaveSoon();
        }
        catch (Exception e) when (e is IOException or InvalidDataException or InvalidOperationException or System.Net.Http.HttpRequestException
                                      or TaskCanceledException or UnauthorizedAccessException or System.ComponentModel.Win32Exception)
        {
            Prompt.Tell(L.T("Randomized world"), L.F($"The world could not be set up: {e.Message}"));
            redraw();
            return;
        }
        finally
        {
            _worldBuilding = false;
            _worldBuild.Visibility = Visibility.Collapsed;
        }
        redraw();
        join();
    }

    private bool _worldBuilding;

    /// <summary>The join list's bar while a host's world is set up: the fraction done and what happens now.</summary>
    private void ShowWorldBuild(double fraction, string text)
    {
        _worldBuild.Visibility = Visibility.Visible;
        _worldBuildBar.Value = Math.Clamp(fraction, 0, 1);
        SetHint(_worldBuildText, text);
    }

    /// <summary>Where the poller asks: the lobby on the tunnel from this PC's tunnel address, or a test lobby; null sends nothing.</summary>
    private (IPEndPoint Target, string? Bind)? LobbySource()
    {
        if (!_lobbyOn) return null;
        if (VpnLobby.TestTarget() is { } test) return (test, null);
        return VpnLobby.TunnelIp(_adapters) is { } ip ? (new IPEndPoint(IPAddress.Parse(VpnLobby.Address), VpnLobby.Port), ip) : null;
    }

    /// <summary>Redraws the VPN games from the poller's list, only when it changed. Shows the name, players, a lock for a
    /// password and the version; another version is greyed out and cannot be joined.</summary>
    private void RefreshLobby()
    {
        if (!_lobbyOn) return;
        var test = VpnLobby.TestTarget() != null;
        var up = test || VpnLobby.TunnelIp(_adapters) != null;
        var games = VpnLobby.Rows(_lobby?.Games ?? new List<LobbyGame>(), test).Where(g => CoopHostMode.MatchesSearch(g.Name, _searchBox.Text)).ToList();
        var prefix = PartyDiscovery.BuildPrefix(Updater.ReleaseVersion());
        var result = LobbyListRules.Apply(games, prefix, S.Bool("lobby_hide_full"), S.Bool("lobby_hide_wrong_build"), S.Bool("lobby_no_password"));
        games = result.Games;
        RefreshRowManifest();
        var manifest = _rowManifest;
        if (games.Count > 0) PartyHashes.Refresh(S, Ws.Game.Running); // this PC's hashes as a start would have them now
        // A host's world on a mod named by content ("m:" key): this PC's mods are worked out by content too (in the background).
        var byContent = games.Any(g => CuratedMods.WorldOf(CuratedMods.ModsPart(g.Mods), out _) is { Base: { } b } && b.Contains(CuratedMods.ModToken));
        var local = games.Any(g => g.Mods.Length > 0) || CuratedMods.Mode(S) != "my" ? CuratedMods.Local(S, GameEnvironment.ModsDir(S), manifest, byContent)
            : new LocalMods("my", null, CuratedMods.MyModsCount(S, GameEnvironment.ModsDir(S)), PartyHashes.Current.Mods, PartyHashes.Current.Patches);
        var offered = manifest?.Versions.Select(v => v.Version).ToList();
        var signature = result.Total + "|" + result.Hidden + "|" + _searchBox.Text + "|" + up + "|" + (_lobby?.Answered == true) + "|" + local + "|" +
                        (offered == null ? "-" : string.Join(",", offered)) + "|" +
                        string.Join(";", games.Select(g => $"{g.Name}/{g.Ip}/{g.Port}/{g.Players}/{g.Max}/{g.Build}/{g.Password}/{g.Invaders}/{g.Mods}"));
        if (signature == _lobbySignature) return;
        _lobbySignature = signature;
        SetHint(_lobbyHint, !up ? L.T("Connect to the Nightwatch VPN to see its games.") : !(_lobby?.Answered == true) ? L.T("Waiting for the lobby…") :
            result.Total == 0 ? (_searchBox.Text.Trim().Length > 0 ? L.T("No matching parties.") : L.T("No games on the Nightwatch VPN right now.")) : "");
        SetHint(_lobbyCount, string.Format(L.T("{0} lobbies, {1} hidden"), result.Total, result.Hidden));
        var offset = _lobbyScroll.VerticalOffset;
        _lobbyList.Children.Clear();
        foreach (var game in games)
        {
            var sameVersion = PartyDiscovery.BuildMatches(game.Build, prefix);
            var open = sameVersion && game.Players < game.Max;
            var picked = game;
            var advice = CuratedMods.JoinAdvice(game.Mods, local, offered);
            TextBlock? rowHint = null;
            var useNocturne = open && advice.Kind == JoinKind.GetNocturne && advice.Version is { } wanted;
            var buildWorld = open && advice.Kind == JoinKind.BuildWorld;
            var join = SmallButton(!sameVersion ? L.T("Different version") : !open ? L.T("Full") :
                                   useNocturne ? string.Format(L.T("Use Nocturne {0} and join"), advice.Version) :
                                   buildWorld ? L.T("Build world and join") : L.T("Join"),
                SymbolRegular.Link24, (_, _) =>
                {
                    if (useNocturne) UseNocturneAndJoin(picked, advice.Version!, rowHint);
                    else if (buildWorld) UseWorldAndJoin(picked, advice, rowHint);
                    else JoinLobbyGame(picked);
                });
            join.IsEnabled = open;
            UIElement buttons = join;
            if (sameVersion && game.Invadable)
            {
                var invade = SmallButton(L.T("Invade"), SymbolRegular.Shield24, (_, _) => JoinLobbyGame(picked, invade: true));
                // Red, with a sword (user, 4 Nov): Fluent has no sword glyph, so it is drawn beside the text.
                invade.Icon = null;
                invade.Content = new StackPanel { Orientation = Orientation.Horizontal, Children =
                {
                    new System.Windows.Shapes.Path { Data = Sword, Width = 18, Height = 18, Stretch = System.Windows.Media.Stretch.Uniform,
                        Fill = System.Windows.Media.Brushes.White, Margin = new Thickness(0, 0, 6, 0), VerticalAlignment = VerticalAlignment.Center,
                        LayoutTransform = new System.Windows.Media.RotateTransform(45) },
                    new TextBlock { Text = L.T("Invade"), VerticalAlignment = VerticalAlignment.Center },
                } };
                Tint(invade, true);
                invade.ToolTip = L.T("Join as a hostile phantom. The host allows invasions: no password is needed or sent.");
                buttons = Row(invade, join);
            }
            var row = Card(SymbolRegular.People24, game.Name, null, WithAccessMark(!game.Password, LockInfo(game.Password), buttons), out var hint);
            rowHint = hint;
            if (!open) row.Opacity = 0.6;
            var hostWorld = CuratedMods.WorldOf(CuratedMods.ModsPart(game.Mods), out _) != null;
            var hostMods = hostWorld ? " · " + L.T("Randomized world") + (CuratedMods.NocturneOf(game.Mods) is { } wv ? " (Nocturne " + wv + ")" : "")
                : CuratedMods.NocturneOf(game.Mods) is { } hv ? " · Nocturne " + hv : CuratedMods.ModsPart(game.Mods).Length > 0 ? " · " + L.T("Modded") : "";
            SetHint(hint, L.T("Nightwatch Online") + " · " + game.Players + " / " + game.Max + " · " + VpnLobby.VersionOf(game.Build) + hostMods +
                          (sameVersion ? "" : "\n" + L.T("This host runs another version of the co-op: update the launcher or ask the host to.")));
            if (sameVersion && hint.Parent is Panel details)
                foreach (var note in ModsNotes(advice, hint.FontSize).Reverse())
                    details.Children.Insert(details.Children.IndexOf(hint) + 1, note);
            _lobbyList.Children.Add(row);
        }
        _lobbyScroll.UpdateLayout();
        _lobbyScroll.ScrollToVerticalOffset(offset);
    }

    private static readonly System.Windows.Media.SolidColorBrush ModsNoteBrush = FrozenBrush(0xFF, 0x6B, 0x6B);

    /// <summary>A lobby row's mods problem, in red under its details (user, 4 Nov): a Nocturne version this PC does not have
    /// links to the Workshop (underlined); other mods that differ ask for the same mods. Null when the mods match.</summary>
    private static IEnumerable<TextBlock> ModsNotes(JoinChoice advice, double fontSize)
    {
        var modsDiffer = advice.Kind is JoinKind.Modded or JoinKind.MismatchJoinAnyway;
        if (advice.Kind == JoinKind.NocturneNotAvailable) yield return NocturneNote(advice, fontSize);
        if (CuratedMods.WorldProblemText(advice) is { } world) yield return NoteLine(world, fontSize);
        // Patches (user, 4 Nov: a mod's own XML patch refused a join the lobby did not warn about).
        if (modsDiffer && advice.PatchesDiffer)
            yield return NoteLine(L.T("Mods and patches differ: enable the same mods and patches and try again."), fontSize);
        else if (modsDiffer) yield return NoteLine(L.T("Mods mismatch: enable the same mods and try again."), fontSize);
        else if (advice.PatchesDiffer)
            yield return NoteLine(L.T("Patches differ: turn on the same patches as the host (a mod's own patch counts too)."), fontSize);
    }

    private static TextBlock NoteLine(string text, double fontSize) =>
        new() { Foreground = ModsNoteBrush, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 2, 0, 0), FontSize = fontSize, Text = text };

    private static TextBlock NocturneNote(JoinChoice advice, double fontSize)
    {
        var note = NoteLine("", fontSize);
        {
            // {1} is the link; the text either side of it stays plain.
            var text = string.Format(L.T("You do not have Nocturne {0} installed. Install it in the {1}."), advice.Version, "\u0001");
            var parts = text.Split('\u0001');
            note.Inlines.Add(new System.Windows.Documents.Run(parts[0]));
            var link = new System.Windows.Documents.Hyperlink(new System.Windows.Documents.Run(L.T("Workshop")))
                { Foreground = ModsNoteBrush, TextDecorations = TextDecorations.Underline, Cursor = System.Windows.Input.Cursors.Hand };
            link.Click += (_, _) => OpenModsPage();
            note.Inlines.Add(link);
            if (parts.Length > 1) note.Inlines.Add(new System.Windows.Documents.Run(parts[1]));
        }
        return note;
    }

    /// <summary>An upright sword (pointed blade, crossguard, grip, pommel), turned 45 degrees on the Invade button.</summary>
    private static readonly System.Windows.Media.Geometry Sword = System.Windows.Media.Geometry.Parse(
        "F0 M12 0.5 L13.9 3.6 V14.4 H10.1 V3.6 Z M6.4 14.4 H17.6 V16.6 H6.4 Z M10.9 16.6 H13.1 V20.3 H10.9 Z " +
        "M10.2 21.6 A1.8 1.8 0 1 0 13.8 21.6 A1.8 1.8 0 1 0 10.2 21.6 Z");

    private static readonly System.Windows.Media.Geometry Padlock = System.Windows.Media.Geometry.Parse(
        "F0 M6.25 11 V7.75 A5.75 5.75 0 0 1 17.75 7.75 V11 H15.55 V7.75 A3.55 3.55 0 0 0 8.45 7.75 V11 Z " +
        "M4.7 11 H19.3 V20.8 A1.2 1.2 0 0 1 18.1 22 H5.9 A1.2 1.2 0 0 1 4.7 20.8 Z " +
        "M11.45 18.8 V16.7 A1.2 1.2 0 1 1 12.55 16.7 V18.8 Z");

    /// <summary>A party's Join button with a globe (public) or closed lock (private) before it; hovering the mark gives the details.</summary>
    private static StackPanel WithAccessMark(bool isPublic, string info, UIElement join)
    {
        FrameworkElement icon;
        if (isPublic)
        {
            icon = new SymbolIcon { Symbol = SymbolRegular.Globe24, FontSize = 20, Filled = true };
            icon.SetResourceReference(System.Windows.Documents.TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
        }
        else
        {
            var padlock = new System.Windows.Shapes.Path { Data = Padlock, Width = 20, Height = 20, Stretch = System.Windows.Media.Stretch.Uniform };
            padlock.SetResourceReference(System.Windows.Shapes.Shape.FillProperty, "TextFillColorPrimaryBrush");
            icon = padlock;
        }
        // The transparent background makes the whole mark hoverable, not only the glyph's strokes.
        var mark = new Border { Child = icon, Padding = new Thickness(6), Margin = new Thickness(0, 0, 6, 0), VerticalAlignment = VerticalAlignment.Center,
            Background = System.Windows.Media.Brushes.Transparent, ToolTip = info };
        System.Windows.Automation.AutomationProperties.SetName(mark, info);
        ToolTipService.SetInitialShowDelay(mark, 150);
        var line = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
        line.Children.Add(mark);
        line.Children.Add(join);
        return line;
    }

    private static string LockInfo(bool password) =>
        password ? L.T("This party has a password.") : L.T("No password: anyone who sees the party can join.");

    /// <summary>The networks the list hears parties on, for the list's status line.</summary>
    private string ListenLine()
    {
        var (nets, tailscale) = PartyDiscovery.Networks(_adapters);
        var line = nets.Count > 0 ? L.T("Listening on ") + string.Join(", ", nets.Select(n => n == "LAN" ? L.T("Local network") : n))
                                  : L.T("No VPN or local network to listen on.");
        return tailscale ? line + "\n" + L.T("Parties on Tailscale are not listed: paste the host's address under Join by host code or address.") : line;
    }

    /// <summary>Listens while the page is shown in Join mode; stops otherwise (the thread ends within half a second).</summary>
    private void StartListener(bool restart = false)
    {
        var wanted = IsLoaded && S.Str("party_mode") == "join";
        _lobbyOn = S.Str("party_mode") == "join";
        if (!wanted) { _lobby?.Dispose(); _lobby = null; }
        else _lobby ??= new VpnLobby.Poller(LobbySource);
        RefreshLobby();
        if (_listener != null && (!wanted || restart)) { _listener.Dispose(); _listener = null; }
        if (!wanted || _listener != null) return;
        // No own-address filter: the adapters are still empty on the page's first listen and known on every later one, so a
        // party on this PC was listed until the first Refresh and then gone until the launcher restarted.
        _book = new PartyDiscovery.Book();
        _listener = new PartyDiscovery.Listener(_book, () => _adapters);
        _listenSinceMs = PartyDiscovery.NowMs;
        _partySignature = "\0";
    }

    /// <summary>Redraws the list from the listener's snapshot, only when it changed.</summary>
    private void RefreshParties()
    {
        if (S.Str("party_mode") != "join") return;
        var now = PartyDiscovery.NowMs;
        var own = new HashSet<string>(_adapters.Select(a => a.IpText));  // your own game is never listed
        var parties = _book.Snapshot(now).Where(p => !own.Contains(p.Ip) && CoopHostMode.MatchesSearch(p.Info.Name, _searchBox.Text)).ToList();
        var prefix = PartyDiscovery.BuildPrefix(Updater.ReleaseVersion());
        var waited = now - _listenSinceMs > ListenGraceMs;
        var lobbyRows = _lobbyList.Children.Count > 0;
        var saved = S.Str("party_code");
        var listen = ListenLine();
        var signature = _searchBox.Text + "|" + _joinNote + "|" + _listener?.Error + "|" + waited + "|" + saved + "|" + listen + "|" + lobbyRows + "|" +
                        string.Join(";", parties.Select(p => $"{PartyDiscovery.Tag(p, _adapters)}/{p.Info.Id}/{p.Ip}/{p.Info.Players}/{p.Info.Max}/{p.Info.Level}/{p.Info.Area}/{p.Info.Name}/{p.Info.Password}/{p.Info.Open}/{p.Info.Build}/{p.Mods}"));
        // A host's mods label (its 'M' datagram, game 0.7.9; none from older games): the same advice as the lobby's rows.
        var manifest = _rowManifest;
        var offered = manifest?.Versions.Select(v => v.Version).ToList();
        LocalMods? local = null;
        if (parties.Any(p => p.Mods.Length > 0))
        {
            RefreshRowManifest();
            var byContent = parties.Any(p => CuratedMods.WorldOf(CuratedMods.ModsPart(p.Mods), out _) is { Base: { } b } && b.Contains(CuratedMods.ModToken));
            local = CuratedMods.Local(S, GameEnvironment.ModsDir(S), manifest, byContent);
            signature += "|" + local + "|" + (offered == null ? "-" : string.Join(",", offered));
        }
        if (signature == _partySignature) return;
        _partySignature = signature;
        _partyList.Children.Clear();
        SetHint(_partiesHint, listen + (_joinNote.Length > 0 ? "\n" + _joinNote : "") + "\n" + (
            _listener?.Error.Length > 0 ? L.T("Could not listen for parties: ") + _listener?.Error + L.T(". Paste the host's code below instead.") :
            parties.Count > 0 || lobbyRows ? "" : _searchBox.Text.Trim().Length > 0 ? L.T("No matching parties.") :
            !waited ? L.T("Looking for parties…") :
            L.T("No party found yet. Check that:") + "\n• " + L.T("the host has Show my party in the lobby browser on and has started the game") +
            "\n• " + L.T("you are both on the same VPN or local network") + "\n• " + L.T("Windows Firewall allows Nightwatch Co-op on Public networks too (VPN adapters often count as Public)")).TrimEnd('\n'));
        foreach (var party in parties)
        {
            var info = party.Info;
            var state = PartyDiscovery.StateOf(info, prefix);
            var selected = PartyDiscovery.Selected(party, saved);
            var text = L.T(PartyDiscovery.Tag(party, _adapters)) + " · " + (selected ? L.T("Selected") + " · " : "") + L.T("Level ") + (info.Level > 0 ? info.Level.ToString() : "?") + " · " +
                       info.Players + " / " + info.Max + (!info.Password && !info.Open ? " · " + L.T("Code required") : "") + " · " + VpnLobby.VersionOf(info.Build) + (info.Area.Length > 0 ? " · " + info.Area : "");
            if (state == PartyDiscovery.RowState.OtherBuild) text += "\n" + L.T("This host runs another version of the co-op: update the launcher or ask the host to.");
            var picked = party;
            var advice = local != null && party.Mods.Length > 0 ? CuratedMods.JoinAdvice(party.Mods, local, offered) : (JoinChoice?)null;
            if (party.Mods.Length > 0)
                text += " · " + (CuratedMods.WorldOf(CuratedMods.ModsPart(party.Mods), out _) != null
                    ? L.T("Randomized world") + (CuratedMods.NocturneOf(party.Mods) is { } wv ? " (Nocturne " + wv + ")" : "")
                    : CuratedMods.NocturneOf(party.Mods) is { } hv ? "Nocturne " + hv : L.T("Modded"));
            var buildWorld = state == PartyDiscovery.RowState.Join && (info.Password || info.Open) && advice?.Kind == JoinKind.BuildWorld;
            TextBlock? rowHint = null;
            var join = SmallButton(state switch
                {
                    PartyDiscovery.RowState.Join => buildWorld ? L.T("Build world and join") : L.T("Join"),
                    PartyDiscovery.RowState.Full => L.T("Full"),
                    _ => L.T("Different version"),
                }, selected ? SymbolRegular.Checkmark24 : SymbolRegular.Link24, (_, _) =>
                {
                    if (buildWorld) UseWorldAndJoin(picked, advice!.Value, rowHint);
                    else JoinParty(picked);
                },
                selected ? ControlAppearance.Primary : ControlAppearance.Secondary);
            join.IsEnabled = state == PartyDiscovery.RowState.Join;
            var access = info.Password || info.Open ? LockInfo(info.Password) : L.T("This host has no password and shares a party code: ask the host for it.");
            var row = Card(SymbolRegular.People24, info.Name, null, WithAccessMark(!info.Password && info.Open, access, join), out var hint);
            if (state != PartyDiscovery.RowState.Join) row.Opacity = 0.6;
            rowHint = hint;
            SetHint(hint, text);
            if (advice is { } said && state != PartyDiscovery.RowState.OtherBuild && hint.Parent is Panel details)
                foreach (var note in ModsNotes(said, hint.FontSize).Reverse())
                    details.Children.Insert(details.Children.IndexOf(hint) + 1, note);
            _partyList.Children.Add(row);
        }
    }

    private readonly Wpf.Ui.Controls.Button _internetButton, _lanButton, _guestButton, _onlineCodeButton;
    private readonly System.Windows.Controls.TextBox _internetBox, _lanBox, _guestBox;
    private string _onlineCode = "";
    private readonly TextBlock _guestHint;
    private string? _publicIp;
    private string _publicKey = "";
    private DateTime _publicAt;
    private bool _publicLooking;
    private readonly System.Windows.Controls.ComboBox _vpnPick;
    private readonly FrameworkElement _vpnPickRow;
    private readonly Border _hostVpnBar;
    private bool _syncingVpn;
    private IReadOnlyList<NetAdapter> _adapters = Array.Empty<NetAdapter>();
    private Route _route = Route.None;
    private bool _adaptersBusy;
    private int _ticks;

    /// <summary>Reads the adapters off the UI thread (the system call can take a moment), then redraws the card.</summary>
    private async void RefreshRoute()
    {
        if (_adaptersBusy) return;
        _adaptersBusy = true;
        try
        {
            _adapters = await Task.Run(NetworkRoute.Enumerate).ConfigureAwait(false);
            await Dispatcher.InvokeAsync(UpdateRoute);
        }
        catch (Exception e) when (e is InvalidOperationException or TaskCanceledException) { }
        finally { _adaptersBusy = false; }
    }

    private void UpdateRoute()
    {
        var port = int.TryParse(S.Str("party_port"), out var p) ? p : NetworkRoute.DefaultPort;
        _route = NetworkRoute.Choose(_adapters, Ini.Get("party_vpn", "auto"), port);
        var pref = Ini.Get("party_vpn", "auto");
        var vpns = NetworkRoute.VpnLabels(_adapters);
        _vpnPickRow.Visibility = vpns.Count > 1 ? Visibility.Visible : Visibility.Collapsed;
        _syncingVpn = true;
        if (!_vpnPick.Items.Cast<string>().SequenceEqual(vpns))
        {
            _vpnPick.Items.Clear();
            foreach (var vpn in vpns) _vpnPick.Items.Add(vpn);
        }
        _vpnPick.SelectedItem = vpns.FirstOrDefault(l => l.Contains(pref, StringComparison.OrdinalIgnoreCase) || pref.Contains(l, StringComparison.OrdinalIgnoreCase));
        _syncingVpn = false;
        UpdateInvite();
        UpdateVpn();
    }

    /// <summary>The Invite friends card: the code for the way friends join (Internet code, or the local network / VPN code).
    /// While the game hosts it is the engine's own (party_code.txt: UPnP, IPv6); before that it is made here from the saved
    /// secret, the password, the port and the address (PartyCodes), so it can be copied without starting the game.</summary>
    private void UpdateInvite()
    {
        _privateCodes.Visibility = S.Str("party_mode") == "host" && !IsPublic ? Visibility.Visible : Visibility.Collapsed;
        _internetCard.Visibility = IsLan ? Visibility.Collapsed : Visibility.Visible;
        _lanCard.Visibility = IsLan ? Visibility.Visible : Visibility.Collapsed;
        UpdateOnlineCode();
        UpdateGuestCode();
        if (S.Str("party_mode") != "host" || IsPublic) { ShowCode(_internetBox, _internetButton, ""); ShowCode(_lanBox, _lanButton, ""); return; }
        var password = S.PartyPassword.Length > 0;
        var port = int.TryParse(S.Str("party_port"), out var p) && p is >= 1 and <= 65535 ? p : NetworkRoute.DefaultPort;
        var file = Ws.Game.Running ? PartyCodes.ReadFile(GameEnvironment.UserDir(S)) : (Internet: "", Lan: "");
        var secret = PartyCodes.HostSecret(GameEnvironment.UserDir(S), password, save: !Ws.Game.Running && _previewPublic == null);
        var internet = file.Internet;
        var lan = file.Lan;
        if (internet.Length == 0 && _publicIp != null && IPAddress.TryParse(_publicIp, out var ip))
        {
            internet = PartyCodes.Encode(false, password, ip.GetAddressBytes(), port, secret);
        }
        var route = NetworkRoute.Choose(_adapters, Ini.Get("party_vpn", "auto") == "off" ? "auto" : Ini.Get("party_vpn", "auto"), port);
        if (lan.Length == 0 && IPAddress.TryParse(route.Address.Split(':')[0], out var local))
            lan = PartyCodes.Encode(true, password, local.GetAddressBytes(), port, secret);
        ShowCode(_internetBox, _internetButton, internet);
        ShowCode(_lanBox, _lanButton, lan);
        // Only what is missing, and why; the code itself is on its line.
        SetHint(_internetHint, internet.Length == 0 ? L.T("Party code unavailable until your public address is known.") : null);
        SetHint(_lanHint, lan.Length == 0 ? L.T("LAN code unavailable: no VPN or local network found.") : null);
    }

    /// <summary>The guest's connection code while its game runs and joins (party_status.json; the game makes it once it
    /// knows its outside address), so it can be copied while the join is still trying.</summary>
    private void UpdateGuestCode()
    {
        var code = S.Str("party_mode") == "join" && Ws.Game.Running ? SeamlessSession.Read(S)?.guest_code ?? "" : "";
        ShowCode(_guestBox, _guestButton, code);
        SetHint(_guestHint, code.Length > 0 ? null
            : Ws.Game.Running ? L.T("Not made yet: it shows here a few seconds after your game starts joining.")
            : L.T("Shown here while your game is joining a party."));
    }

    /// <summary>Nightwatch Online with "Show my party" off: the party is not listed, so its code (made for this PC's tunnel
    /// address) is copied by hand. Needs the tunnel up, because the address is in the code.</summary>
    private void UpdateOnlineCode()
    {
        var wanted = S.Str("party_mode") == "host" && IsPublic && Ini.Get("party_discovery", "1") != "1";
        _onlineCodeButton.Visibility = wanted ? Visibility.Visible : Visibility.Collapsed;
        _onlineCode = "";
        if (wanted && VpnLobby.TunnelIp(_adapters) is { } tunnel && IPAddress.TryParse(tunnel, out var address))
        {
            var password = S.PartyPassword.Length > 0;
            var port = int.TryParse(S.Str("party_port"), out var p) && p is >= 1 and <= 65535 ? p : NetworkRoute.DefaultPort;
            var secret = PartyCodes.HostSecret(GameEnvironment.UserDir(S), password, save: !Ws.Game.Running && _previewPublic == null);
            _onlineCode = PartyCodes.Encode(true, password, address.GetAddressBytes(), port, secret);
        }
        _onlineCodeButton.IsEnabled = _onlineCode.Length > 0;
        _onlineCodeButton.ToolTip = _onlineCode.Length > 0 ? null : L.T("Connect to the Nightwatch VPN first.");
    }

    /// <summary>Looks up this PC's public address for the Internet code (the Host public address, else STUN) off the UI
    /// thread: when the page opens, when those settings change, every few minutes, and again soon after a failure.</summary>
    private async void RefreshPublic()
    {
        if (_publicLooking || S.Str("party_mode") != "host" || IsPublic) return;
        var over = S.Str("party_public_addr").Trim();
        var stun = S.Str("party_stun").Trim();
        var age = DateTime.UtcNow - _publicAt;
        if (over + "|" + stun == _publicKey && age < (_publicIp != null ? TimeSpan.FromMinutes(5) : TimeSpan.FromSeconds(30))) return;
        _publicLooking = true;
        UpdateInvite();
        string? found = null;
        // A best-effort lookup: whatever goes wrong (no network, a mistyped server) is "not found", never a crash.
        try { found = await PartyCodes.PublicAddressAsync(over, stun).ConfigureAwait(false); }
        catch (Exception e) when (e is not OutOfMemoryException) { }
        await Dispatcher.InvokeAsync(() => {
            _publicIp = found;
            _publicKey = over + "|" + stun;
            _publicAt = DateTime.UtcNow;
            _publicLooking = false;
            UpdateInvite();
        });
    }

    /// <summary>The host's start-up rules (the game reads them once; a guest must have the host's values).</summary>
    private void StartupRows(Panel into)
    {
        IniToggles(into,
            ("party_guest_lamps", L.T("Guests use lamps"), true), ("party_guest_mark", L.T("Guests can use Hunter's Mark"), true),
            ("party_full_rewards", L.T("Full Blood Echo rewards"), true));
        ComboRow(SymbolRegular.People24, L.T("Insight for bosses"), PartyInfo("party_guest_insight"),
            new[] { new Choice(L.T("Same as host"), "parity"), new Choice(L.T("Full bonus"), "full"), new Choice(L.T("Game's own"), "0") },
            () => SeamlessSettings.StartupValue("party_guest_insight", Ini.Get("party_guest_insight", "parity")),
            v => Ini.Set("party_guest_insight", v), into);
        ComboRow(SymbolRegular.Play24, L.T("Party starts"), PartyInfo("party_start"),
            new[] { new Choice(L.T("After the prologue"), "prologue_solo"), new Choice(L.T("Right away"), "immediate") },
            () => SeamlessSettings.StartupValue("party_start", S.Str("party_start")), v => S.Set("party_start", v), into);
        IniToggles(into, ("party_items", L.T("Key items for every player"), true));
    }

    /// A panel for the next rows (in the page, or in a fold), shown in the modes when accepts (ShowMode).
    private StackPanel Rows(Func<string, bool> when, Panel? into = null)
    {
        var rows = new StackPanel();
        (into ?? Target).Children.Add(rows);
        _byMode.Add((rows, when));
        return rows;
    }
    /// A folded part of the current group, shown in the modes when accepts; its rows go in the panel returned.
    private StackPanel Fold(string title, Func<string, bool> when, string? tip = null)
    {
        var section = new AdvancedSection(title, tip);
        Rows(when).Children.Add(section);
        return section.Rows;
    }
    private void RefreshLists()
    {
        _book.Clear(); _partySignature = _lobbySignature = _publicSignature = "\0";
        _publicBrowser.RefreshSoon();
        _lobby?.Dispose(); _lobby = null;
        RefreshRoute(); StartListener(restart: true); RefreshParties(); RefreshLobby();
    }

    private async Task StartJoin()
    {
        if (Ws.Game.Running) { Prompt.Tell(L.T("Party"), L.T("Restart the game to join the party.")); return; }
        await MainWindow.Instance!.PlayOrStopAsync();
    }

    // ---- The silent connection check (Core/ConnectionCheck): a banner only when something is wrong ----

    private Border _checkBanner = null!;
    private StackPanel _checkLines = null!;
    private Wpf.Ui.Controls.Button _checkFix = null!;
    private readonly StackPanel _checkPanel = new(), _hostChecks = new(), _joinChecks = new();
    private List<CheckProblem> _problems = new();
    private CheckFacts? _checkFacts;
    private int _checkRun;

    private Border CheckBanner()
    {
        _checkLines = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
        _checkFix = SmallButton(L.T("Fix"), SymbolRegular.Wrench24, (_, _) => FixProblems());
        _checkFix.Margin = new Thickness(12, 0, 0, 0);
        _checkFix.VerticalAlignment = VerticalAlignment.Center;
        DockPanel.SetDock(_checkFix, Dock.Right);
        var banner = new Border
        {
            Child = new DockPanel { Children = { _checkFix, _checkLines } },
            BorderThickness = new Thickness(1), CornerRadius = new CornerRadius(8), Padding = new Thickness(14, 10, 14, 10),
            Margin = new Thickness(14, 8, 14, 4), Visibility = Visibility.Collapsed,
        };
        banner.SetResourceReference(Border.BorderBrushProperty, "DangerTextBrush");
        return banner;
    }

    /// <summary>Runs on tab open and when Host or Join is pressed; a newer run replaces an older one's result.</summary>
    private async void RunCheck()
    {
        var mode = S.Str("party_mode");
        if (mode.Length == 0 || _previewPublic != null) return;
        var run = ++_checkRun;
        var port = int.TryParse(S.Str("party_port"), out var p) && p is >= 1 and <= 65535 ? p : NetworkRoute.DefaultPort;
        var adapters = await Task.Run(NetworkRoute.Enumerate);
        _adapters = adapters;
        var pref = Ini.Get("party_vpn", "auto");
        var start = new CheckFacts
        {
            Hosting = mode == "host",
            PublicParty = IsPublic,
            LocalAddress = NetworkRoute.SelectLan(adapters)?.IpText ?? "",
            VpnsUp = NetworkRoute.VpnLabels(adapters),
            AutomaticRoute = NetworkRoute.HostOverOf(pref) == HostOver.Automatic,
            VpnNote = _vpn.Busy || _vpnSetup ? "" : _vpnNote,
            ClockSkew = NightwatchVpn.ClockSkew,
        };
        var stun = S.Str("party_stun");
        var running = Ws.Game.Running;
        var facts = await Task.Run(() => ConnectionCheck.Gather(start, port, stun, running));
        if (run != _checkRun) return;
        _checkFacts = facts;
        _problems = ConnectionCheck.Detect(facts);
        _checkLines.Children.Clear();
        foreach (var problem in _problems)
        {
            var line = Text(problem.Text, "Faint");
            line.TextWrapping = TextWrapping.Wrap;
            line.Margin = new Thickness(0, 2, 0, 2);
            _checkLines.Children.Add(line);
        }
        _checkFix.Visibility = _problems.Any(c => c.Fix != CheckFix.None) ? Visibility.Visible : Visibility.Collapsed;
        _checkBanner.Visibility = _problems.Count > 0 ? Visibility.Visible : Visibility.Collapsed;
    }

    /// <summary>Everything fixable, in one go: the firewall's commands are shown first as always.</summary>
    private async void FixProblems()
    {
        foreach (var fix in _problems.Select(c => c.Fix).Distinct().ToList())
        {
            if (fix == CheckFix.Firewall) FixFirewall();
            else if (fix == CheckFix.NextPort && _checkFacts is { NextFreePort: > 0 } facts
                     && Prompt.Confirm(L.T("Party port"), L.T("Move the party to port ") + facts.NextFreePort + L.T("? Friends then need your new code."), L.T("Move")))
            {
                S.Set("party_port", facts.NextFreePort.ToString());
                Ws.SaveSoon();
                UpdateInvite();
            }
        }
        // The elevated window takes a moment to finish its rules.
        await Task.Delay(TimeSpan.FromSeconds(8));
        RunCheck();
    }

    private void ApplyHostMode(bool isPublic, bool show) =>
        CoopHostMode.Apply(isPublic, show, Ini.Get("party_vpn", "auto"), (k, v) => Ini.Set(k, v));

    /// <summary>The Party type switch: Online starts direct (no VPN route); VPN / LAN first ends a Nightwatch VPN connection
    /// of this launcher's, after asking.</summary>
    private async void ChangeHostMode(string value)
    {
        var lanBefore = IsLan;
        if (_changingHost) { _hostMode.Select(lanBefore ? 1 : 0, notify: false); return; }
        var lan = value == HostTypes.Lan;
        if (lan == lanBefore) return;
        var up = VpnLobby.TunnelIp(_adapters) != null;
        if (lan && up && !Prompt.Confirm(L.T("VPN / LAN"),
            L.T("VPN / LAN turns off the Nightwatch VPN. You can still play with friends over your own VPN or a local network."), L.T("Disconnect")))
        { _hostMode.Select(0, notify: false); ShowHostTypeNote(); return; }
        _changingHost = true;
        _hostMode.IsEnabled = false;
        try
        {
            if (lan && up)
            {
                await ToggleVpn();
                if (VpnLobby.TunnelIp(_adapters) != null) { _hostMode.Select(0, notify: false); return; }
            }
            S.Set(HostTypes.TypeKey, lan ? HostTypes.Lan : HostTypes.Online);
            S.Set(HostTypes.RouteKey, "0");
            ApplyHostMode(false, Ini.Get("party_discovery", "1") == "1");
            Ws.SaveSoon(); ShowMode(); UpdateInvite();
        }
        finally { _changingHost = false; _hostMode.IsEnabled = true; ShowHostTypeNote(); UpdateVpn(); RunCheck(); }
    }

    private static void MoveTo(Panel panel, Panel to)
    {
        if (panel.Parent == to) return;
        (panel.Parent as Panel)?.Children.Remove(panel);
        to.Children.Add(panel);
    }

    private void ShowMode()
    {
        var mode = S.Str("party_mode");
        foreach (var (element, when) in _byMode)
            element.Visibility = when(mode) ? Visibility.Visible : Visibility.Collapsed;
        var shown = 0;
        for (var i = 0; i < _tabPages.Length; i++) { _tabs.SetVisible(i, TabShown(i, mode)); if (TabShown(i, mode)) shown++; }
        _tabs.Width = shown * 112;
        _tabs.Visibility = shown > 1 ? Visibility.Visible : Visibility.Collapsed;  // Solo: only Saves, no tab bar
        ShowTab(s_tab, scroll: false);
        MoveTo(_checkPanel, Joining(mode) ? _joinChecks : _hostChecks);
        SyncSharedRows();
        UpdateRoute();
        RefreshPublic();
        StartListener();
    }
    // Party rules from engine/gpu/shim/bbport_game_menu_pages.cpp; My party descriptions from
    // engine/docs/party/my_party_settings.md, plus the remaining My party rows.
    private static string? PartyInfo(string key) => key switch
    {
        "party_kill_record" => L.T("A party kill stays dead for everyone, even when maps reload, until a rest."),
        "party_gather" => L.T("Party > Gather the party brings every guest to you; each guest is asked first."),
        "party_guest_gather" => L.T("On by default. A guest may use Party > Gather the party too: the host and the other guests are asked and come to that guest by an in-world warp, never through a loading screen. Off: only the host gathers. The host's rule: guests follow it."),
        "party_layer_travel" => L.T("On by default. In the host's Chalice Dungeon a lamp lists the Hunter's Dream and every lit lamp of the dungeon, and the party goes with the host. Off: the lamp only offers the way back to the Hunter's Dream. The host's rule: guests follow it."),
        "party_npc_mirror" => L.T("An NPC gone from your world is gone for guests too."),
        "party_covenant_per_player" => L.T("Annalise's, Alfred's and Valtr's quest outcomes stay in each player's own save."),
        "party_travel_vote" => L.T("Party travel by lamp, headstone or Hunter's Mark needs every member's approval; one refusal cancels it."),
        "party_npc_fights" => L.T("A hunter NPC that turns hostile is hostile to guests too, so everyone can fight it."),
        "party_boss_share" => L.T("A boss in a party fight turns on each hunter in reach in turn instead of keeping to the nearest one. The host's rule."),
        "party_any_kidnap" => L.T("A Snatcher grabbing a guest takes the whole party to the Hypogean Gaol, just as when it grabs the host."),
        "party_friendly_fire" => L.T("Party members can hurt each other; being killed by a party member counts as a normal death."),
        "party_boss_drops" => L.T("The item a world boss drops for you also goes to every guest who is there when it dies, once, in their own save. Key and unique items already reach every guest and are not given twice."),
        "party_pvp_full_hp" => L.T("While friendly fire is on, hunters who joined keep their full maximum health (no phantom health cut), so a duel is fair. Switching keeps each hunter's health at the same fraction. Off: the phantom health cut applies in PvP too. The host's rule: guests follow it."),
        "party_share_lamps" => L.T("A lamp any party member lights is lit for everyone, in each save."),
        "party_guests_bring_lamps" => L.T("A joining guest's own lamps light up in your world too. Requires Shared lamps."),
        "party_rot" => L.T("Each death adds a penalty, stacking up to five times; resting at a lamp removes it."),
        "party_rot_cleanse_boss" => L.T("A boss's death removes all rot from everyone in the host's world. Requires Rot on death."),
        "party_rot_cleanse_killer" => L.T("When the enemy that killed you dies, the rot from that death is removed. Requires Rot on death."),
        "party_rot_extra" => L.T("Off by default. A death may also add a stack that slows your stamina recovery by 15 %. Requires Rot on death."),
        "party_look_sync" => L.T("On by default. When your appearance changes (the Dream's mirror or any editor), the other players see the new look at once, without a reload."),
        "party_map_marks" => L.T("On by default. A spot you mark on the in-game map (right click, P or R3) shows on every companion's map, and theirs on yours."),
        "party_parallel_follow" => L.T("On by default. When the host travels by lamp, headstone or Hunter's Mark, your game starts loading at once, behind one loading screen, instead of after the host's load."),
        "party_load_beside" => L.T("On by default. A party travel's load puts you beside the host, with no jump after the loading screen."),
        "party_quick_rejoin" => L.T("On by default. Party > Rejoin in the host's world reloads you beside the host with one loading screen, without leaving and going home first."),
        "party_settled_drop" => L.T("On by default. In a party the loading screen stays up until the world runs smoothly (at most 3 seconds more)."),
        "party_nw_direct" => L.T("Off by default. Over the Nightwatch VPN, a party member who also allows it is tried directly for about 3 seconds and used only if clearly faster than the tunnel. That member then sees your public IP. Takes effect at the next party link."),
        "party_rot_cleanse_echoes" => L.T("Retrieving your Blood Echoes removes the rot from the death that dropped them. Requires Rot on death."),
        "party_boss_hp" => L.T("Controls how much boss health scales for each additional guest."),
        "party_boss_damage" => L.T("Controls how much boss damage scales for each additional guest."),
        "party_boss_poise" => L.T("Controls how much boss poise scales for each additional guest."),
        "party_enemy_hp" => L.T("Controls how much enemy health scales for each additional guest."),
        "party_enemy_damage" => L.T("Controls how much enemy damage scales for each additional guest."),
        "party_enemy_poise" => L.T("Controls how much enemy poise scales for each additional guest."),
        "party_chat" => L.T("On by default. T (keyboard) or touchpad + L1 (pad: a list of short lines) writes to the party; lines show in your colour."),
        "party_give_items" => L.T("On by default. On: an item's menu in the inventory has Give, to send consumables or materials to another hunter, and you accept theirs. Off: others' gifts are refused. Each player sets their own."),
        "party_chat_receive" => L.T("With party chat on: show the lines the other hunters write (off = mute them)."),
        "party_hide_bad_names" => L.T("On: a hateful player name shows as Hunter and a short code on your screen (display only)."),
        "party_hud" => L.T("Shows companions' names, health and where they are, in the bottom left corner. Party mode only."),
        "party_conn_warnings" => L.T("A notice with the fix when the Windows Firewall, the router or a wrong address keeps the party from working. Each at most once per session. Your own setting, not a host rule."),
        "party_name_tags" => L.T("On: our name plates above companions, never hidden by walls. Off: the game's own plate."),
        "party_pings" => L.T("Touchpad + R3, or the Ping key (default B, under Controls), marks where you look. Everyone sees the mark for 10 s."),
        "party_through_walls" => L.T("A small marker with the distance on each companion on your map, also behind walls."),
        "party_glow_off" => L.T("On: other hunters look like normal hunters on your screen. Off: the game's blue phantom glow."),
        "party_toasts" => L.T("A short notice in a top corner when a hunter joins, leaves or travels."),
        "party_item_notices" => L.T("A short notice when a key or unique item, a weapon or a rune is shared with the party. Never for ordinary pickups. Shows only while join, leave and travel notices are on."),
        "party_splitscreen" => L.T("For several game windows on one screen (the Nucleus Co-op splitscreen mod): the party HUD shows only the compass, with no name tags, and party messages are cut to errors only."),
        "party_messages" => L.T("Which party notices and message boxes show: all, only errors (connection lost or unstable, a refused or failed join, a desync), or none. Splitscreen mode turns All into Errors only."),
        "party_npc_talk" => L.T("See and hear the NPC conversations of companions near you (subtitles, choices, gifts)."),
        "party_guest_lamps" => L.T("Guests may use lamps and headstones; the whole party travels with them. Needs a restart."),
        "party_key_view" => L.T("While you are a guest, your own keys and badges show in Key Items; off shows the game's empty list. Takes effect on the next game start."),
        "party_key_items_summoned" => L.T("While you are a guest, a key the host's world gives you is yours at once (needs Own key items as a guest). Off: the key waits until you are back in your own world."),
        "party_npc_talk_range" => L.T("How close a companion has to be for you to see their NPC conversation."),
        "party_overhead" => L.T("What shows above companions in view, only for you: nothing, name, name and level, name and health, name and deaths, or name and ping."),
        "party_grant_bells" => L.T("Gives the Beckoning Bell and Small Resonant Bell after the prologue, for ringing by hand. Takes effect on the next game start."),
        "party_give_gear" => L.T("On by default. On: a weapon's or armor's menu in the inventory has Give, to send it to another hunter (a weapon keeps its upgrade level and blood gems), and you accept theirs. Never worn or story gear. Each player sets their own."),
        "party_guest_altar" => L.T("On by default. On: as a guest you can use the Ritual Altar in the host's Hunter's Dream, with your own chalice and materials. Your own setting."),
        "party_glyph_list" => L.T("On by default. At the Ritual Altar, Search by Chalice Glyph first shows a list of the party's glyphs to pick from (your own dungeons, the guests' dungeons and the shipped list), then the code keyboard: typing a code still works. Pick one and the whole party enters that dungeon together. Your own setting."),
        "chalice_glyphdb" => L.T("On by default. At the Ritual Altar, Search by Chalice Glyph also offers the community's glyph list (Noxde's list on GitHub, Nexus mod 121), grouped by purpose: farming, equipment, blood gems. The launcher fetches the list from GitHub when this is turned on and before a game start (at most once a week), keeps it in your own data folder and checks every entry; creators' names are never kept. Works solo or as host."),
        "chalice_glyph_browser" => L.T("On by default. At the Ritual Altar, the Chalice Glyph Browser shows the community glyphs as a list of cards with tabs, a search bar and an on-screen keyboard for controllers, instead of the text list. Chalice Dungeon Search is hidden while it is on. Needs Community Chalice glyphs. Joining needs a party (host, or a party of one); not in plain single player."),
        "party_open_any_level" => L.T("An open game is held to the game's co-op level range (a level 100 host takes 60 to 140). On: any level can join it, and nobody is removed later. Password and party-code joins never had a range; invaders keep theirs."),
        "party_open_world" => L.T("Removes co-op walls on area borders so the party can walk anywhere. The host's rule: guests follow it."),
        "party_guest_respawn" => L.T("A guest who dies comes back at the host's last lamp and is summoned again, instead of being sent home. The host's rule: guests follow it."),
        "party_guest_refill" => L.T("Guests' Blood Vials and Quicksilver Bullets refill when the host rests, dies or travels. The host's rule: guests follow it."),
        "party_chalice_rejoin" => L.T("If a death or forced trip takes a guest out of the host's dungeon, the guest is summoned back. Leaving by choice: use Rejoin. The host's rule."),
        "party_guest_mark" => L.T("A guest's Hunter's Mark asks whether to travel alone or with the party; off uses the game's own behavior. Takes effect on the next game start."),
        "party_full_rewards" => L.T("While you are a guest, receive full Blood Echoes and enemy drops like the host; off uses the game's co-op amounts. Takes effect on the next game start."),
        "party_items" => L.T("Key items and unique items the host picks up or is given (a key, a badge, a gift that exists only once) are given to each guest too, once, in their own world. Ordinary pickups such as vials, bullets and materials are not copied. Takes effect on the next game start."),
        "party_progress" => L.T("Bosses, lamps, shortcuts and key events are copied into every guest's save. Applies to host and guests on the next game start."),
        "party_progress_npc" => L.T("The first NPC quest choice anyone makes applies to every save (needs Shared progression). Takes effect on the next game start."),
        "party_story" => L.T("Guests see the host's cutscenes, time of day and ending. Applies to host and guests on the next game start."),
        "party_story_mirror" => L.T("A guest in the host's world watches cutscenes with the host; off lets the guest watch them later in their own world. The host's rule: guests follow it."),
        "party_guest_revive_inplace" => L.T("A guest who dies gets up at the host's lamp right away, with no loading screen (after a fall: the respawn load). Off: every death takes the respawn loading screen. The host's rule: guests follow it."),
        "party_level_sync" => L.T("As in the game's own co-op: a hunter whose level is above the host's range is scaled down while it plays in the host's world (less maximum health and stamina, less defence and resistance) and gets a blue icon by its name. Anyone can still join at any level. Off: everyone keeps full stats. The host's rule: guests follow it."),
        "party_phantom_hp" => L.T("Off by default. As in the game's own co-op: hunters who join a party have 30 % less maximum health. Off: full maximum health for everyone. The host's rule: guests follow it."),
        "party_skip_prologue" => L.T("A new character (one that has not finished the prologue) skips the clinic and the first dream visit: the prologue's story flags are set, the starting weapons are given and the hunter appears at the first lamp in the city, ready for the party. Characters past the prologue are never touched. Off: the prologue is played as in the game. The host's rule, read when the character starts."),
        "party_restart" => L.T("Automatically restarts the game after a crash and rejoins the party."),
        "party_guest_insight" => L.T("Controls the Insight you receive as a guest when the host kills a boss. Takes effect on the next game start."),
        "party_start" => L.T("Each new character normally completes its own prologue first; Right away starts the party at once. The host's rule, read at game start: a guest must have the same value, or the host refuses the join."),
        _ => null,
    };

    /// Switches kept in bbport.ini like the game's party pages, so both show the same value.
    private ToggleSwitch[] IniToggles(Panel into, params (string Key, string Label, bool Fallback)[] rows) =>
        rows.Select(row =>
        {
            var (key, label, fallback) = row;
            return ToggleRow(SymbolRegular.People24, label, PartyInfo(key), () => Ini.Get(key, fallback ? "1" : "0") == "1", v =>
            {
                Ini.Set(key, v ? "1" : "0");
                if (key == "chalice_glyphdb" && v) ChaliceGlyphDb.StartRefresh(GameEnvironment.UserDir(S), line => Ws.Log(line));
            }, into);
        }).ToArray();

    /// <summary>A group shown in the modes when accepts; its rows go in the panel returned.</summary>
    private StackPanel Section(string title, Func<string, bool> when)
    {
        _byMode.Add((Group(title), when));
        return Rows(when);
    }

    /// <summary>Rows that matter only while a switch is on: indented under it, hidden while it is off.</summary>
    private StackPanel Under(ToggleSwitch master, Panel into)
    {
        var rows = new StackPanel { Margin = new Thickness(28, 0, 0, 0) };
        into.Children.Add(rows);
        void Show() => rows.Visibility = master.IsChecked == true ? Visibility.Visible : Visibility.Collapsed;
        master.Click += (_, _) => Show();
        Show();
        return rows;
    }

    private static bool TabShown(int tab, string mode) => tab switch { 1 => Hosting(mode), 0 or 2 or 3 => InParty(mode), _ => true };

    private void ShowTab(int tab, bool scroll)
    {
        if (!TabShown(tab, S.Str("party_mode"))) tab = InParty(S.Str("party_mode")) ? 0 : 4;
        s_tab = tab;
        _tabs.Select(tab, notify: false);
        for (var i = 0; i < _tabPages.Length; i++) _tabPages[i].Visibility = i == tab ? Visibility.Visible : Visibility.Collapsed;
        if (tab == 1) ShowPreset();
        if (scroll) ScrollToTabs();
    }

    /// <summary>After a tab change further down the page: back up to the tab bar (the Play button and the game folder
    /// stay above it), never down.</summary>
    private void ScrollToTabs()
    {
        if (!_tabs.IsVisible) return;
        UpdateLayout();
        var top = _tabs.TransformToAncestor(Scroller).Transform(new Point(0, 0)).Y + Scroller.VerticalOffset;
        if (Scroller.VerticalOffset > top) Scroller.ScrollToVerticalOffset(Math.Max(0, top - 8));
    }

    /// <summary>The setup wizard's answers against the recommended ones, under Co-op setup.</summary>
    private void ShowPreset()
    {
        var pages = CoopPresets.Pages();
        string? Raw(string key) => Ini.Raw(key);
        var scaling = pages.First(p => p.Choices.Any(c => c.Values.Any(v => v.Key == "party_boss_hp")));
        var pick = CoopPresets.Match(scaling, Raw);
        var name = pick >= 0 ? scaling.Choices[pick].Name : L.T("Custom");
        var differ = pages.Count(p => CoopPresets.Match(p, Raw) != CoopPresets.Match(p, _ => null));
        SetHint(_presetHint, differ == 0 ? L.F($"Scaling: {name}. Everything as recommended.")
            : L.F($"Scaling: {name}. {differ} of {pages.Length} answers differ from the recommended setup."));
    }

    private void BackToRecommended()
    {
        if (!Prompt.Confirm(L.T("Back to recommended"), L.T("Set the setup wizard's rules (guest health, scaling, rot on death, level sync, boss drops, travel votes) back to the recommended values?"), L.T("Reset"))) return;
        CoopPresets.ApplyRecommended((key, value) => Ini.Set(key, value));
        Ws.SaveSoon();
        MainWindow.Instance?.ReloadPages();
    }
    private void IniNumbers(Panel into, params (string Key, string Label, int Value)[] rows)
    {
        foreach (var (key, label, value) in rows)
            TextRow(SymbolRegular.Settings24, label, PartyInfo(key), value.ToString(), () => Ini.Get(key, value.ToString()), v => Ini.Set(key, v), into, width: 120);
    }
    /// <summary>Saves folder › Browse: the player picks a folder or a save file (nothing is searched
    /// for them: a wrong find only shows once the game loads it), then imports those saves (copies
    /// them into this profile's folder) or uses that folder (the game plays and saves there).</summary>
    private void ChooseSaves()
    {
        var title = L.T("Saves folder");
        if (Ws.Game.Running) { Prompt.Tell(title, L.T("Close the game first: it has the saves open.")); return; }
        var how = Prompt.Choose(title,
            L.T("Choose the folder with your saves (another port's whole folder is fine), or a save file: ") +
            L.T("a .zip of the save, or one of its files (userdata0000)."),
            L.T("Cancel"), L.T("A folder…"), L.T("A file or .zip…"));
        if (how <= 0) return;
        string? folder;
        if (how == 1) folder = PickFolder(L.T("The folder with your saves (another port's whole folder is fine)"), GameEnvironment.SavesRoot(S));
        else
        {
            var dialog = new Microsoft.Win32.OpenFileDialog
            {
                Title = L.T("A save file: a .zip of the save, or one of its files (userdata0000)"),
                Filter = L.T("Bloodborne saves (*.zip;userdata*)|*.zip;userdata*|All files|*.*"),
            };
            try { folder = dialog.ShowDialog() == true ? SaveImport.FolderOfFile(dialog.FileName) : null; }
            catch (Exception e) { Prompt.Tell(title, L.T("Could not open that file: ") + e.Message); return; }
        }
        if (folder == null) return;
        if (SaveImport.Find(folder, L.T("chosen folder")).FirstOrDefault() is not { } found)
        {
            if (SaveImport.HasEncryptedPs4Save(folder))
                Prompt.Tell(title,
                    L.T("That is a PS4 save as the console copies it to USB: it is encrypted with that PS4's own keys, ") +
                    L.T("which only the console has, so no PC program can open it.\n\n") +
                    L.T("Export it decrypted instead: on a jailbroken PS4 with Apollo Save Tool (Copy save game → decrypted, to USB), ") +
                    L.T("or with Save Wizard for PS4. Then import that folder here."));
            else if (how != 1)
                Prompt.Tell(title, L.T("No Bloodborne saves in that folder or the folders under it (a SPRJ0005 folder with userdata files)."));
            // An empty folder can still be the saves folder: the game starts there with no characters.
            else if (Prompt.Choose(title,
                         L.T("No Bloodborne saves in that folder or the folders under it (a SPRJ0005 folder with userdata files).") + "\n\n" +
                         L.T("Use it as your saves folder anyway? The game then starts with no characters."),
                         L.T("Cancel"), L.T("Use")) == 1)
                UseSavesFolder(folder);
            return;
        }
        // Use needs a folder the game plays from as it is; a file or .zip is unpacked to a temporary folder.
        var playRoot = how == 1 ? SaveImport.PlayRoot(S, found.Dir) : null;
        if (playRoot != null && string.Equals(Path.GetFullPath(playRoot), Path.GetFullPath(GameEnvironment.UserDir(S)), StringComparison.OrdinalIgnoreCase))
        {
            Prompt.Tell(title, L.T("Those are already this profile's saves."));
            return;
        }
        var what = L.F($"Bloodborne saves found ({found.From}), last saved {found.Saved:d MMM yyyy, HH:mm}:\n{found.Dir}") + "\n\n";
        var choice = playRoot != null
            ? Prompt.Choose(title, what + L.T("Import copies them into your Nightwatch saves folder; the originals are not changed.\n") +
                                   L.T("Use plays from that folder as it is: the game saves there too."),
                L.T("Cancel"), L.T("Import"), L.T("Use"))
            : Prompt.Choose(title, what + L.T("Import copies them into your Nightwatch saves folder; the originals are not changed.\n") +
                                   L.T("They can only be imported: the game cannot play from them where they are."),
                L.T("Cancel"), L.T("Import"));
        if (choice <= 0) return;
        if (choice == 2) { UseSavesFolder(playRoot!); return; }
        ImportSaves(found.Dir);
    }

    /// <summary>Copies the saves in `from` into this profile's single-player and/or multiplayer saves.</summary>
    private void ImportSaves(string from)
    {
        var title = L.T("Import saves");
        var pick = Prompt.Choose(title, L.T("Where should these saves go?"),
            L.T("Cancel"), L.T("Single player"), L.T("Multiplayer"), L.T("Both"));
        if (pick <= 0) return;
        var where = pick == 1 ? SaveImport.Where.Single : pick == 2 ? SaveImport.Where.Party : SaveImport.Where.Both;
        var folders = new[] { where != SaveImport.Where.Party ? SaveImport.Target(S) : null, where != SaveImport.Where.Single ? SaveImport.PartyTarget(S) : null }
            .Where(f => f != null).Select(f => f!).ToList();
        if (folders.Any(f => string.Equals(Path.GetFullPath(from), Path.GetFullPath(f), StringComparison.OrdinalIgnoreCase)))
        {
            Prompt.Tell(title, L.T("Those are already this profile's saves."));
            return;
        }
        var replacing = folders.Any(SaveImport.HasSaves)
            ? L.T("\n\nWhat is replaced is backed up first (single player: Save backups › Restore…; multiplayer: the save_backups folder).")
            : "";
        if (!Prompt.Confirm(title, L.F($"Copy the saves from\n{from}\ninto{PlayerProfiles.Current(S)}'s {(pick == 1 ? L.T("single-player") : pick == 2 ? L.T("multiplayer") : L.T("single-player and multiplayer"))} saves?{replacing}"), L.T("Import")))
            return;
        try
        {
            SaveImport.Import(S, from, where);
            Ws.Log(L.F($"Saves imported from {from}."), LogLevel.Good);
            Prompt.Tell(L.T("Saves imported"), L.T("Start the game and choose Continue or Load Game."));
        }
        catch (Exception e)
        {
            Ws.Log(L.T("Could not import the saves: ") + e.Message, LogLevel.Bad);
            Prompt.Tell(title, L.T("Could not import: ") + e.Message);
        }
    }

    private sealed record OfflineCharacter(int slot, string name, int level, string? replaces);

    private async Task CopyPartyToOffline()
    {
        var title = L.T("Copy party character to offline");
        try
        {
            var characters = System.Text.Json.JsonSerializer.Deserialize<OfflineCharacter[]>(
                await SeamlessSession.OfflineTool(S, "list")) ?? [];
            if (characters.Length == 0) { Prompt.Tell(title, L.T("There is no party character yet.")); return; }
            var choice = Prompt.Choose(title, L.T("Which character?"), characters.Select(c => $"{c.slot + 1}: {c.name} ({c.level})").ToArray());
            if (choice < 0) return;
            var pick = characters[choice];
            var replaces = pick.replaces is null ? "" : L.F($"\n\nIt replaces {pick.replaces} in single-player slot {pick.slot + 1}.");
            if (!Prompt.Confirm(title,
                    L.F($"Copy {pick.name} (level {pick.level}) to single-player slot {pick.slot + 1}? Party-only state is cleaned out of the copy and your party save is not changed.{replaces}\n\nYour single-player saves are copied to user\\save_backups first."),
                    L.T("Copy")))
                return;
            Prompt.Tell(title, await SeamlessSession.OfflineTool(S, "copy", pick.slot.ToString()));
        }
        catch (Exception e) { Prompt.Tell(title, e.Message); }
    }
    private async Task SaveAction(string action)
    {
        try { Prompt.Tell(L.T("Party saves"), await SeamlessSession.SaveTool(S, action)); }
        catch (Exception e) { Prompt.Tell(L.T("Party saves"), e.Message); }
    }
}
