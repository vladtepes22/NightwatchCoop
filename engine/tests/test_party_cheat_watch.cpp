// SPDX-License-Identifier: GPL-3.0-or-later
// Cheat watch: what a member's vitals can show (party_cheat_watch.h). ninja -C out/gpu party-cheat-watch-test
#undef NDEBUG
#include <cstdio>
#include <set>
#include <string>

#include "party/party_cheat_watch.h"

using namespace party;

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

int main() {
    std::set<std::string> said;
    MemberVitals ok;
    ok.level = 544; ok.hp = 4000; ok.max_hp = 5000; ok.stamina = 200; ok.max_stamina = 2000;
    CHECK(JudgeVitals(ok, &said).empty());      // at the limits is fine
    CHECK(JudgeVitals(MemberVitals{}, &said).empty());  // nothing known

    MemberVitals bad = ok;
    bad.level = 545;
    auto f = JudgeVitals(bad, &said);
    CHECK(f.size() == 1 && f[0].kind == "level" && f[0].level == Suspicion::Certain);
    CHECK(JudgeVitals(bad, &said).empty());     // once per kind and member

    std::set<std::string> other;                // another member is judged on its own
    CHECK(JudgeVitals(bad, &other).size() == 1);

    bad.max_hp = 99999; bad.max_stamina = 9999;
    f = JudgeVitals(bad, &said);                // level was said already
    CHECK(f.size() == 2);
    CHECK(f[0].kind == "max_hp" && f[1].kind == "max_stamina" && f[1].level == Suspicion::Likely);
    CHECK(JudgeVitals(bad, nullptr).size() == 3);  // no memory: everything, every time
    CHECK(std::string(SuspicionName(Suspicion::Info)) == "info");
    CHECK(f[0].text.find("99999") != std::string::npos);

    if (g_fail) std::printf("%d of %d checks FAILED\n", g_fail, g_checks);
    else std::printf("all %d checks passed\n", g_checks);
    return g_fail ? 1 : 0;
}
