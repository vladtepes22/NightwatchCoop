// SPDX-License-Identifier: GPL-3.0-or-later
// Which UDP / TCP ports may be the party port. The launcher's Join list listens for hosts on kDiscoveryPort
// (party_discovery.h). A game holds its party port alone (SO_EXCLUSIVEADDRUSE), so with the party on that number no
// launcher on the PC could listen: the Join list stayed empty, the game's own party included.
#pragma once

#include <cstdint>

namespace bbnet {

namespace disc {
constexpr std::uint16_t kDiscoveryPort = 9308;
}

/// A number that may be the party port (BB_PARTY_PORT, party.json, the launcher's Party port).
constexpr bool party_port_ok(long port) { return port > 0 && port <= 65535 && port != disc::kDiscoveryPort; }

/// The port to try after `at` when another program holds it; 0 past the last one.
constexpr std::uint16_t next_party_port(std::uint16_t at) {
    for (long p = at + 1L; p <= 65535; ++p)
        if (party_port_ok(p)) return static_cast<std::uint16_t>(p);
    return 0;
}

}  // namespace bbnet
