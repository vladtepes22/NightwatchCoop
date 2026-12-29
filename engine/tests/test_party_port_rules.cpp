// SPDX-License-Identifier: GPL-3.0-or-later
// The party port is never the discovery port (net/party_port_rules.h).
#include "net/party_discovery.h"
#include "net/party_port_rules.h"

#include <cassert>
#include <cstdio>

using namespace bbnet;

int main() {
    static_assert(disc::kDiscoveryPort == 9308);  // the launcher's PartyDiscovery.Port
    assert(party_port_ok(9307) && party_port_ok(9309) && party_port_ok(1) && party_port_ok(65535));
    assert(!party_port_ok(disc::kDiscoveryPort));
    assert(!party_port_ok(0) && !party_port_ok(-1) && !party_port_ok(65536));
    // 9307 taken: 9309, not the port the launcher listens on.
    assert(next_party_port(9307) == 9309);
    assert(next_party_port(9306) == 9307 && next_party_port(9308) == 9309);
    assert(next_party_port(65534) == 65535 && next_party_port(65535) == 0);
    std::uint16_t at = 9300;
    for (int i = 0; i < 16; ++i, at = next_party_port(at)) assert(party_port_ok(at));
    std::printf("party port rules: ok\n");
    return 0;
}
