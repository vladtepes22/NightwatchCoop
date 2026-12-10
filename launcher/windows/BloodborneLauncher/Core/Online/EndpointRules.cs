using System.Net;
using System.Net.Sockets;

namespace BloodborneLauncher.Core.Online;

/// <summary>Where a code is meant to lead: across the Internet, or inside the Nightwatch VPN tunnel.</summary>
public enum EndpointScope { Internet, Vpn }

/// <summary>What an endpoint that arrived from the network (a decrypted mailbox blob, a friend's status, an invite, a lobby
/// release) may point at before the launcher hands it to the game (friends-security.md 4 A).
///
/// Port 1024-65535. Internet: public unicast only. Refused IPv4: 0/8, 10/8, 100.64/10, 127/8, 169.254/16, 172.16/12,
/// 192.0.0/24, 192.0.2/24, 192.88.99/24 (6to4 relay), 192.168/16, 198.18/15, 198.51.100/24, 203.0.113/24, 224/4
/// (multicast), 240/4 and 255.255.255.255. IPv6: global unicast 2000::/3 only (so no ::, ::1, IPv4-mapped, fc00::/7,
/// fe80::/10, ff00::/8), and inside it not 2001::/23 (IETF special: Teredo 2001::/32, benchmarking, ORCHID), 2001:db8::/32
/// and 3fff::/20 (documentation) or 2002::/16 (6to4). VPN: a player address of the Nightwatch tunnel, 10.8.0.2 to 10.8.3.254
/// (<see cref="VpnLobby.IsTunnelAddress"/>, the game's is_tunnel_player_address), IPv4 only.
///
/// CGNAT (100.64/10) is refused for the Internet scope because the engine refuses it too: party_nw_direct_rules.h
/// candidate_ok and party_rdv.cpp usable_node treat 100.64/10 as not public, and party_util.h ip_is_private counts it as a
/// LAN / VPN range (Tailscale). A guest behind a provider NAT gets its provider's public address from STUN, so a real
/// Internet guest code never carries 100.64/10. Radmin (26/8) and Hamachi (25/8) addresses are public ranges and pass, as in
/// the engine. A LAN party code (only the last octet) is refused in both scopes: it says nothing checkable about the address.
/// The game checks the code again (its own decoders); this is the launcher's gate, not the only one.</summary>
public static class EndpointRules
{
    public const int MinPort = 1024, MaxPort = 65535;

    public static bool PortAllowed(int port) => port is >= MinPort and <= MaxPort;

    public static bool Allowed(EndpointScope scope, IPAddress address, int port) =>
        PortAllowed(port) && (scope == EndpointScope.Internet ? IsPublicUnicast(address) : IsTunnel(address));

    public static bool IsTunnel(IPAddress address) =>
        address.AddressFamily == AddressFamily.InterNetwork && VpnLobby.IsTunnelAddress(V4(address));

    public static bool IsPublicUnicast(IPAddress address)
    {
        if (address.AddressFamily == AddressFamily.InterNetwork) return IsPublic4(V4(address));
        if (address.AddressFamily != AddressFamily.InterNetworkV6 || address.ScopeId != 0) return false;
        var b = address.GetAddressBytes();
        if ((b[0] & 0xE0) != 0x20) return false;                                  // 2000::/3 global unicast
        if (b[0] == 0x20 && b[1] == 0x01 && b[2] < 0x02) return false;            // 2001::/23 IETF (Teredo 2001::/32 ...)
        if (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0x0d && b[3] == 0xb8) return false;  // 2001:db8::/32 documentation
        if (b[0] == 0x20 && b[1] == 0x02) return false;                           // 2002::/16 6to4
        if (b[0] == 0x3f && b[1] == 0xff && (b[2] & 0xF0) == 0) return false;     // 3fff::/20 documentation
        return true;
    }

    private static bool IsPublic4(uint ip)
    {
        uint a = ip >> 24, b = ip >> 16 & 0xff, c = ip >> 8 & 0xff;
        if (a is 0 or 10 or 127 || a >= 224) return false;                         // this network, private, loopback, multicast, 240/4, broadcast
        if (a == 100 && b is >= 64 and <= 127) return false;                       // 100.64/10 provider NAT
        if (a == 169 && b == 254) return false;                                    // link-local
        if (a == 172 && b is >= 16 and <= 31) return false;                        // private
        if (a == 192 && b == 168) return false;                                    // private
        if (a == 192 && b == 0 && c is 0 or 2) return false;                       // IETF, TEST-NET-1
        if (a == 192 && b == 88 && c == 99) return false;                          // 6to4 relay anycast
        if (a == 198 && b is 18 or 19) return false;                               // benchmarking
        if (a == 198 && b == 51 && c == 100) return false;                         // TEST-NET-2
        if (a == 203 && b == 0 && c == 113) return false;                          // TEST-NET-3
        return true;
    }

    private static uint V4(IPAddress address)
    {
        var b = address.GetAddressBytes();
        return (uint)(b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3]);
    }

    // ---------------------------------------------------------------- decode + rules in one step

    /// <summary>A guest code (BBG1 / BBG6) a host may punch towards: strict decode, then the scope's rules (VPN: BBG1 only).</summary>
    public static GuestEndpoint? AcceptGuestCode(string? text, EndpointScope scope)
    {
        var endpoint = GuestCodes.DecodeGuest(text);
        return endpoint != null && Allowed(scope, endpoint.Address, endpoint.Port) ? endpoint : null;
    }

    /// <summary>A member's relay code: BBG1 only (party_netroute.cpp parse_relay_token), then the scope's rules.</summary>
    public static GuestEndpoint? AcceptRelayCode(string? text, EndpointScope scope)
    {
        var endpoint = GuestCodes.DecodeGuest4(text);
        return endpoint != null && Allowed(scope, endpoint.Address, endpoint.Port) ? endpoint : null;
    }

    /// <summary>A party code to join: strict BBP3 decode, a full address (no LAN code) allowed in the scope, and an IPv6 tail
    /// (Internet only) that is public too.</summary>
    public static PartyCodeInfo? AcceptPartyCode(string? text, EndpointScope scope)
    {
        var code = GuestCodes.DecodeParty(text);
        if (code == null || code.Lan || !Allowed(scope, code.Address4, code.Port)) return null;
        if (code.Address6 is { } v6 && (scope != EndpointScope.Internet || !IsPublicUnicast(v6))) return null;
        return code;
    }
}
