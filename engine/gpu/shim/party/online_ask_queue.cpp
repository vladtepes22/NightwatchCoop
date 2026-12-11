// Nightwatch online features: the questions waiting for the player and the request file (online_ask.h). No game code
// here, so the launcher bridge's test links it alone.
#include "online_ask.h"

#include <atomic>
#include <cstdlib>
#include <mutex>

namespace party::online {
namespace {
std::mutex g_mu;
AskQueue g_queue;     // under g_mu
std::string g_cancelled;  // under g_mu: the launcher withdrew the question that is already out of the queue
std::atomic<int> g_host_word{0};  // HostWord
Requests g_requests;  // under g_mu
std::atomic<int> g_ng{-1};
}  // namespace

void SetNgCycle(int ng) { g_ng.store(ng >= 0 && ng <= 7 ? ng : -1, std::memory_order_relaxed); }
int NgCycle() { return g_ng.load(std::memory_order_relaxed); }

bool Enqueue(const Ask& a) {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_queue.Push(a);
}

void Cancel(const std::string& id) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_queue.Cancel(id) && ValidId(id)) g_cancelled = id;
}

bool TakeCancelled(const std::string& id) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (id.empty() || g_cancelled != id) return false;
    g_cancelled.clear();
    return true;
}

void SetHostWord(const std::string& id, bool live) {
    static const std::string join_id = [] {
        const char* v = std::getenv("BB_ONLINE_JOIN_ID");
        return v ? std::string(v) : std::string();
    }();
    if (!ValidId(id) || id != join_id) return;
    g_host_word.store(static_cast<int>(live ? HostWord::Live : HostWord::Gone), std::memory_order_relaxed);
}

HostWord GetHostWord() { return static_cast<HostWord>(g_host_word.load(std::memory_order_relaxed)); }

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
