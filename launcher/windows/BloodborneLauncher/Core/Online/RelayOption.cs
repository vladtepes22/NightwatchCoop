namespace BloodborneLauncher.Core.Online;

/// <summary>The player's switch for the relay of last resort ("Relay to Frankfurt server as a last measure", Host and Join
/// network options; on by default, off and greyed out while online features are off). Off: the game gets
/// BB_PARTY_SERVER_RELAY=0 (the host does not register, a guest never tries it) and the launcher asks for no token.</summary>
public static class RelayOption
{
    public const string Key = "party_relay";
    public const string Env = "BB_PARTY_SERVER_RELAY";
    public static bool On(LauncherSettings s) => s.Bool(OnlineService.SettingKey) && s.Str(Key) != "0";
}
