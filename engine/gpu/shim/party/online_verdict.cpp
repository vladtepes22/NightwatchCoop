// Nightwatch online features: the network facts for the verdict of a failed direct join (online_verdict.h).
#include "online_verdict.h"

#include <mutex>

namespace party::online {
namespace {
std::mutex g_mu;
verdict::Facts g_guest, g_host;  // under g_mu
}  // namespace

void SetGuestFacts(verdict::Nat nat, bool own_ipv6, bool host_ipv6) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_guest.guest_nat = nat;
    g_guest.guest_ipv6 = own_ipv6;
    g_guest.host_ipv6 = host_ipv6;
}

void SetHostFacts(verdict::Nat nat, bool port_open, verdict::Upnp upnp, bool ipv6, std::uint16_t port) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_host.host_nat = nat;
    g_host.host_port_open = port_open ? verdict::Tri::Yes : verdict::Tri::No;
    g_host.upnp = upnp;
    g_host.host_ipv6 = ipv6;
    g_host.port = port;
}

verdict::Facts GuestFacts() {
    std::lock_guard<std::mutex> lk(g_mu);
    verdict::Facts f = g_guest;
    f.host_side = false;
    f.stage = verdict::Stage::NoLink;
    f.host_port_open = verdict::Tri::No;  // no path to the host's party port answered this game
    return f;
}

verdict::Facts HostFacts() {
    std::lock_guard<std::mutex> lk(g_mu);
    verdict::Facts f = g_host;
    f.host_side = true;
    f.stage = verdict::Stage::NoLink;
    return f;
}

}  // namespace party::online
