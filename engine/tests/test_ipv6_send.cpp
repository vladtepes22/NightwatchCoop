// The source address of the party port's IPv6 datagrams (net/party_ipv6_send.h), over this PC's own global addresses.
// ninja -C out/gpu party-ipv6-send-test. Needs a global IPv6 address on an up adapter; without one it passes as skipped.
// Two sockets of this PC talk over its global addresses (never ::1), nothing leaves the PC.
#include "net/party_ipv6_pick.h"
#include "net/party_ipv6_send.h"

#include <cstdio>
#include <cstdlib>

#if !defined(_WIN32)
int main() {
    std::puts("party-ipv6-send-test: skipped (Windows only)");
    return 0;
}
#else
#include <iphlpapi.h>

#include <vector>

#define CHECK(c)                                                              \
    do {                                                                      \
        if (!(c)) {                                                           \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed (socket error %d)\n", __FILE__, __LINE__, #c, WSAGetLastError()); \
            std::exit(1);                                                     \
        }                                                                     \
    } while (0)

using Ip = std::array<std::uint8_t, 16>;

static sockaddr_in6 sa6(const Ip& ip, std::uint16_t port_nbo) {
    sockaddr_in6 s{};
    s.sin6_family = AF_INET6;
    std::memcpy(&s.sin6_addr, ip.data(), 16);
    s.sin6_port = port_nbo;
    return s;
}

// A UDP socket on [::] (or on `bound`), its port in *port_nbo.
static SOCKET udp6(const Ip* bound, std::uint16_t* port_nbo) {
    const SOCKET s = ::socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
    CHECK(s != INVALID_SOCKET);
    sockaddr_in6 a = sa6(bound ? *bound : Ip{}, 0);
    CHECK(::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);
    int len = sizeof a;
    CHECK(::getsockname(s, reinterpret_cast<sockaddr*>(&a), &len) == 0);
    *port_nbo = a.sin6_port;
    return s;
}

// The source address of the next datagram on `s` within 2 s; false: none came.
static bool recv_source(SOCKET s, Ip* from) {
    WSAPOLLFD p{s, POLLIN, 0};
    if (::WSAPoll(&p, 1, 2000) <= 0) return false;
    char buf[64];
    sockaddr_in6 f{};
    int fl = sizeof f;
    if (::recvfrom(s, buf, sizeof buf, 0, reinterpret_cast<sockaddr*>(&f), &fl) < 0) return false;
    std::memcpy(from->data(), &f.sin6_addr, 16);
    return true;
}

int main() {
    WSADATA w;
    CHECK(::WSAStartup(MAKEWORD(2, 2), &w) == 0);
    // This PC's global addresses (preferred, on up adapters), as local_ipv6 scans them.
    ULONG size = 64 * 1024;
    std::vector<std::uint8_t> buf(size);
    std::vector<Ip> own;
    if (::GetAdaptersAddresses(AF_INET6, GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr,
                               reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &size) == NO_ERROR)
        for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()); a; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || a->IfType == IF_TYPE_TUNNEL) continue;
            for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
                if (u->Address.lpSockaddr->sa_family != AF_INET6 || u->DadState != IpDadStatePreferred) continue;
                Ip ip{};
                std::memcpy(ip.data(), &reinterpret_cast<sockaddr_in6*>(u->Address.lpSockaddr)->sin6_addr, 16);
                if (ipv6pick::eligible(ip)) own.push_back(ip);
            }
        }
    if (own.empty()) {
        std::puts("party-ipv6-send-test: skipped (no global IPv6 address on this PC)");
        return 0;
    }
    std::uint16_t host_port = 0, guest_port = 0;
    const SOCKET host = udp6(nullptr, &host_port);  // the party port's IPv6 socket: [::]
    int err = 0;
    for (const Ip& code : own) {
        // The source that was set is the one the other side hears, whichever address Windows prefers.
        const SOCKET guest = udp6(nullptr, &guest_port);
        const sockaddr_in6 to_guest = sa6(code, guest_port);
        CHECK(ipv6send::send_from(host, code, to_guest, "pin", 3, &err) == 3);
        Ip heard{};
        CHECK(recv_source(guest, &heard) && heard == code);
        ::closesocket(guest);
    }
    if (own.size() >= 2) {
        // A guest that sends to the address in the code (own[0]) from another address (own[1]): the [::] socket's
        // plain answer leaves from the address Windows picks for the guest's address (here that very address), not from
        // the one the guest sent to, where a stateful firewall waits for it. With the source set it does.
        const Ip code = own[0], other = own[1];
        const SOCKET guest = udp6(&other, &guest_port);
        const sockaddr_in6 to_host = sa6(code, host_port), to_guest = sa6(other, guest_port);
        CHECK(::sendto(guest, "hello", 5, 0, reinterpret_cast<const sockaddr*>(&to_host), sizeof to_host) == 5);
        Ip heard{};
        CHECK(recv_source(host, &heard) && heard == other);
        CHECK(::sendto(host, "plain", 5, 0, reinterpret_cast<const sockaddr*>(&to_guest), sizeof to_guest) == 5);
        CHECK(recv_source(guest, &heard));
        const bool plain_matches = heard == code;
        CHECK(ipv6send::send_from(host, code, to_guest, "pin", 3, &err) == 3);
        CHECK(recv_source(guest, &heard) && heard == code);
        std::printf("two global addresses: a plain answer %s the address the guest sent to; with the source set it does\n",
                    plain_matches ? "also leaves from" : "does not leave from");
        ::closesocket(guest);
    }
    {   // an address that is not this PC's is refused, with the error the party port falls back on
        Ip bogus = own[0];
        bogus[14] ^= 0xa5;
        bogus[15] ^= 0x5a;
        const SOCKET guest = udp6(nullptr, &guest_port);
        const sockaddr_in6 to_guest = sa6(own[0], guest_port);
        err = 0;
        CHECK(ipv6send::send_from(host, bogus, to_guest, "bad", 3, &err) < 0);
        CHECK(err == WSAEINVAL || err == WSAEADDRNOTAVAIL);
        ::closesocket(guest);
    }
    ::closesocket(host);
    std::printf("party-ipv6-send-test: ok (%zu global address(es))\n", own.size());
    return 0;
}
#endif
