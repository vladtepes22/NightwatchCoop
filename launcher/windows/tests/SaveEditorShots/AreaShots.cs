using System.IO;
using System.Windows.Media;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Core.Online.Lobby;
using BloodborneLauncher.Views;

/// <summary>Area names in the status lines, off-screen: the public lobby's rows and the friends column with real names from
/// <see cref="AreaNames"/>, a chalice dungeon row (the chalice's name; "Chalice Dungeons" when the chalice is unknown) and rows whose id has no name (no area, no stray
/// separator). The lobby's demo rows carry their own ids, so their area table is pointed at the real names here (the rows' ids
/// are the demo's); the friends' statuses are built from map ids the way the game reports them.</summary>
internal static class AreaShots
{
    internal static void Run(string output)
    {
        Directory.CreateDirectory(output);
        var config = Path.Combine(Path.GetTempPath(), "nw-area-shots-" + Guid.NewGuid().ToString("N"));
        Environment.SetEnvironmentVariable("BB_LAUNCHER_CONFIG_DIR", config);
        Environment.SetEnvironmentVariable("BB_LOBBY_DEMO", "1");
        Environment.SetEnvironmentVariable(DemoFriendsTransport.Variable, "1");
        Environment.SetEnvironmentVariable("BB_PARTY_VPNLOBBY_ADDR", "127.0.0.1:1");
        var settings = Workspace.Current.Settings;
        settings.Set("party_stun", "off");
        settings.Set("party_name", "Example");
        settings.Set("party_mode", "join");
        var shots = 0;
        foreach (var (theme, look) in new[] { ("default", "classic"), ("eldritch", "eldritch") })
        {
            settings.Set("ui_theme", theme);
            settings.Set("ui_theme_colour", "");
            LauncherTheme.Apply(settings, true);
            var shade = LauncherTheme.ShadeColour(settings);

            var page = LobbyShots.JoinPage(allRows: true);
            // the demo rows' ids 0x0101.. -> real names as the table gives them (0x0105 left out: a row with no area)
            LobbyText.AreaNames = new Dictionary<uint, string>
            {
                [0x0101] = AreaNames.Name("m24_01_00_00"), [0x0102] = AreaNames.Name("m24_00_00_00"), [0x0103] = AreaNames.Name("m29_10_90_00", 6319),
                [0x0104] = AreaNames.Name("m27_00_00_00"), [0x0106] = AreaNames.Name("m21_00_00_00"),
            };
            page.RedrawPublicLobby(force: true);
            LobbyShots.Crop(output, $"lobby-chalice-{look}.png", shade, page, "Lobby", 1500);
            shots++;
            LobbyText.AreaNames = null;

            var demo = new DemoFriendsTransport(PartyDiscovery.BuildPrefix(Updater.ReleaseVersion()));
            var statuses = (Dictionary<string, FriendStatus>)demo.Statuses;
            var areas = new[] { AreaNames.Name("m29_10_90_00", 6509), AreaNames.Name("m29_10_90_00", 6502), "Chalice Dungeons", AreaNames.Name("m24_01_00_00"), AreaNames.Name("m29_10_90_00", 6209), AreaNames.Name("m26_00_00_00"), AreaNames.Name("m21_00_00_00 (prologue)") };
            var n = 0;
            foreach (var key in statuses.Keys.ToList())
                if (statuses[key].State is FriendState.Hosting or FriendState.Alone)
                    statuses[key] = statuses[key] with { Area = areas[n++ % areas.Length] };
            var service = new FriendsService(demo);
            demo.Replay();
            var column = new FriendsColumn(service, new Host()) { Height = double.NaN };
            column.Refresh();
            FriendsShots.Save(FriendsShots.Frame(column, shade), FriendsColumn.ColumnWidth, 900, Path.Combine(output, $"friends-chalice-{look}.png"));
            shots++;
        }
        LobbyService.Reset();
        if (Directory.Exists(config)) Directory.Delete(config, true);
        Console.WriteLine("area renders: " + shots);
    }

    private sealed class Host : IFriendsColumnHost
    {
        public string OwnName => "Example";
        public string OwnBuildPrefix => PartyDiscovery.BuildPrefix(Updater.ReleaseVersion());
        public bool SelfHosting => false;
        public string? ModsDoubt(FriendStatus status) => null;
        public void Join(Friend friend, JoinVerdict verdict) { }
        public void Invite(Friend friend) { }
        public bool Copy(string text) => true;
        public void Close() { }
    }
}
