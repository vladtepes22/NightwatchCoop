// SPDX-License-Identifier: GPL-3.0-or-later
// One IPv6 datagram with its source address set (IPV6_PKTINFO), for a socket bound to [::]. Without it Windows chooses
// the source per datagram: the address it prefers at that moment for that destination, which need not be the one a
// party code carries or the one the datagram being answered was sent to. Used by the party port (net_socket.cpp
// wire_send) and its native test (party-ipv6-send-test).
#pragma once

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace ipv6send {

// Bytes sent, or -1 with the reason in *error (WSAGetLastError; WSAEINVAL / WSAEADDRNOTAVAIL: `src` is not an address
// of this PC). The route is looked up among the interfaces that own `src`.
inline int send_from(SOCKET s, const std::array<std::uint8_t, 16>& src, const sockaddr_in6& to, const void* data,
                     std::size_t n, int* error) {
    char ctl[WSA_CMSG_SPACE(sizeof(in6_pktinfo))] = {};
    WSABUF buf{static_cast<ULONG>(n), const_cast<CHAR*>(static_cast<const CHAR*>(data))};
    sockaddr_in6 dst = to;
    WSAMSG m{};
    m.name = reinterpret_cast<sockaddr*>(&dst);
    m.namelen = sizeof dst;
    m.lpBuffers = &buf;
    m.dwBufferCount = 1;
    m.Control.buf = ctl;
    m.Control.len = sizeof ctl;
    WSACMSGHDR* c = WSA_CMSG_FIRSTHDR(&m);
    c->cmsg_level = IPPROTO_IPV6;
    c->cmsg_type = IPV6_PKTINFO;
    c->cmsg_len = WSA_CMSG_LEN(sizeof(in6_pktinfo));
    in6_pktinfo pi{};
    std::memcpy(&pi.ipi6_addr, src.data(), 16);
    std::memcpy(WSA_CMSG_DATA(c), &pi, sizeof pi);
    DWORD sent = 0;
    if (::WSASendMsg(s, &m, 0, &sent, nullptr, nullptr) == 0) return static_cast<int>(sent);
    if (error) *error = ::WSAGetLastError();
    return -1;
}

}  // namespace ipv6send
#endif
