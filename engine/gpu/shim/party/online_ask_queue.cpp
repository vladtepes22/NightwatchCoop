// Nightwatch online features: the questions waiting for the player and the request file (online_ask.h). No game code
// here, so the launcher bridge's test links it alone.
#include "online_ask.h"

#include <mutex>

namespace party::online {
namespace {
std::mutex g_mu;
AskQueue g_queue;     // under g_mu
Requests g_requests;  // under g_mu
}  // namespace

bool Enqueue(const Ask& a) {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_queue.Push(a);
}

void Cancel(const std::string& id) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_queue.Cancel(id);
}

bool PopAsk(Ask* out) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_queue.Empty()) return false;
    *out = g_queue.Front();
    g_queue.Pop();
    return true;
}

void Request(const Item& item) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_requests.Add(item);
}

std::uint64_t RequestsSeq() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_requests.Seq();
}

std::string RequestsJson() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_requests.Json();
}

}  // namespace party::online
