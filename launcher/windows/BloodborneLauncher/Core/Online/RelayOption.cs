namespace BloodborneLauncher.Core.Online;

/// <summary>"Relay to Frankfurt server as a last measure" (Host and Join, advanced network options; one setting for both):
/// when a direct connection, IPv6 and a relay through another party member all failed, the connection between that player
/// and the host goes through the Nightwatch relay server. Settings.json <see cref="Key"/> "1" / "0" (empty = on); it needs
/// online features, so with those off it reads off and the stored choice stays. The game is started with
/// <see cref="Env"/>=1 or 0.</summary>
public static class RelayOption
{
    public const string Key = "party_relay";
    public const string Env = "BB_PARTY_SERVER_RELAY";

    public static bool On(LauncherSettings s) => s.Bool(OnlineService.SettingKey) && s.Str(Key) != "0";
}
