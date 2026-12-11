using System.Net;

namespace BloodborneLauncher.Core.Online.Lobby;

/// <summary>Drives this launcher's <see cref="LobbyHost"/> from the main window's timer, whatever page is open: while the
/// player hosts with the game running and online features on, the row follows the party (players, rules, mods, route);
/// otherwise it is removed. What the row may say and when it is posted: <see cref="LobbyHostRules"/>.</summary>
public static class LobbyHostFeed
{
    public const int TickMs = 5000;
    private static LobbyHost? _host;
    private static ILobbyTransport? _for;
    private static bool _busy;

    /// <summary>The host while a transport exists (the Host tab shows its counts).</summary>
    public static LobbyHost? Host => _host;

    /// <summary>The host's counts or row changed (raised off the UI thread).</summary>
    public static event Action? Changed;

    /// <summary>One step: the offer is worked out off the UI thread and sent when it changed.</summary>
    public static async void Tick(Workspace ws)
    {
        if (_busy) return;
        _busy = true;
        try
        {
            var transport = LobbyService.Transport;
            var identity = LobbyService.Identity;
            if (!ReferenceEquals(transport, _for))
            {
                if (_host != null)
                {
                    await _host.UpdateAsync(null);
                    _host.Changed -= OnChanged;
                    _host.Dispose();
                }
                _host = transport != null && identity != null ? new LobbyHost(transport, identity) : null;
                if (_host != null)
                {
                    _host.Changed += OnChanged;
                    _host.GateClosedNow += () => ws.Log(L.T("Public lobby: 30 wrong passwords in an hour. Your party takes no passwords for 15 minutes."), LogLevel.Warn);
                }
                _for = transport;
            }
            if (_host == null) return;
            var running = ws.Game.Running;
            var offer = running && ws.Settings.Str("party_mode") == "host" ? await Task.Run(() => OfferOf(ws)) : null;
            await _host.UpdateAsync(offer);
        }
        catch (Exception e) when (e is System.IO.IOException or InvalidOperationException or ArgumentException or System.Security.Cryptography.CryptographicException
                                      or System.Text.Json.JsonException or OperationCanceledException) { }
        catch (Exception e) { OnlineFaults.Note("lobby host feed", e); }  // async void on the UI thread: nothing may escape (review T4)
        finally { _busy = false; }
    }

    private static void OnChanged() => Changed?.Invoke();

    /// <summary>The packed area of the row from the game's status: the local member's map (<see cref="AreaNames.PackedArea"/>), 0
    /// when the game says none or the map has no name.</summary>
    internal static uint AreaOf(SeamlessSession.Status? status)
    {
        var local = status?.members?.FirstOrDefault(m => m is { local: true });
        return AreaNames.PackedArea(local?.area, local?.chalice ?? 0);
    }

    /// <summary>The host's row and release for the party as it runs now, or null when it is not listed.</summary>
    internal static LobbyOffer? OfferOf(Workspace ws)
    {
        var s = ws.Settings;
        var ini = ws.Ini;
        var nightwatchType = HostTypes.OnVpnRoute(s);  // PlayPage.IsPublic: an Online party on the Nightwatch VPN route
        // the tunnel is the only adapter that counts, and only for the VPN route: an Online party is listed whatever other
        // VPN adapters the PC has (LobbyHostRules)
        var tunnel = nightwatchType ? VpnLobby.TunnelIp(NetworkRoute.Enumerate()) : null;
        var status = SeamlessSession.Read(s);
        // the game hosts: its own word, or the mode it was started in before its first status (a guest's game with the Host
        // tab open posts nothing)
        var hosting = s.Str("party_mode") == "host" && LobbyHostRules.GameRole(OnlineService.StartMode, status?.role) == "host";
        NetworkMemory.NoteGame(status, DateTime.UtcNow);
        var (_, record) = NetworkMemory.Current();
        var kind = HostCheck.Effective(record, DateTime.UtcNow);
        // review S4: while someone else holds this party code's mailbox (slot_taken) the row is not posted: a guest from the
        // lobby would reach the squatter's hello (it fails the row's key check, but the row would only waste their time)
        var slotTaken = OnlineService.Current?.HostState == HostHelloState.SlotTaken;
        var route = LobbyHostRules.RouteFor(hosting, ws.Game.Running, onlineOn: true, CoopHostMode.Listed(s),
            nightwatchType, tunnel != null, HostTypes.IsLan(s), kind, record?.FailedNow(DateTime.UtcNow) == true, slotTaken, CoopHostMode.AppearOffline(s));
        if (route is not { } r) return null;
        var password = s.PartyPassword;
        if (!LobbyPayloads.ValidPassword(password)) return null;
        var port = int.TryParse(s.Str("party_port"), out var p) && p is >= 1 and <= 65535 ? p : NetworkRoute.DefaultPort;
        var user = GameEnvironment.UserDir(s);
        var code = r == LobbyRoute.Vpn && tunnel != null && IPAddress.TryParse(tunnel, out var address)
            ? PartyCodes.Encode(false, password.Length > 0, address.GetAddressBytes(), port, PartyCodes.HostSecret(user, password.Length > 0, save: false))
            : PartyCodes.ReadFile(user).Internet;
        if (LobbyHostRules.CodeFor(r, code) is not { } released) return null;
        var max = int.Parse(PartyDiscovery.PartySize(int.TryParse(s.Str("party_max"), out var m) ? m : 0) ?? "3");
        var players = Math.Clamp(status?.members?.Count(x => x.connected || x.local) ?? 1, 1, max);
        var modsDir = GameEnvironment.ModsDir(s);
        var hostLabel = CuratedMods.HostLabel(s, modsDir) ??
                        (CuratedMods.ModsOn(s) && PartyHashes.Current.Mods is { } hash && hash != CuratedMods.NoGameplayMods ? "mods:" + hash : null);
        var (mods, world) = LobbyHostRules.Labels(hostLabel);
        var rules = LobbyRows.RuleIdsOf(key => key == "party_start" ? s.Str(key) : ini.Get(key, ""));
        var name = SeamlessSettings.Name(s);
        // the NG cycle from party_status.json (unknown: 0, "NG"); the area is the host's own map (a dungeon: with its chalice, the
        // same source as the friends line); no time of day yet: 0 ("-"). The row is re-posted by the Tick only when its text changes.
        var ng = Math.Clamp(status?.ng ?? 0, 0, LobbyRows.MaxNg);
        var area = AreaOf(status);
        return new LobbyOffer(r, released, password, world, players, max, Updater.EngineId, mods, LobbyRows.ValidName(name) ? name : null, rules, area, 0, ng);
    }
}
