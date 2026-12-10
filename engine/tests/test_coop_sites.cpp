// SPDX-License-Identifier: GPL-3.0-or-later
// The co-op hook site table (gpu/shim/party/coop_sites.h), checked without the game and, when BB_TEST_EBOOT names a
// game executable (eboot.bin or eboot.elf, 1.09), against it:
//   - the table is well formed: names and features set, unique names, sizes in range, no two writes overlap,
//     every feature has a required site;
//   - patches/coop-sites.json is what the table generates (the launcher's patch check reads it);
//   - every site holds its original bytes in the game image, every call / jump goes where the table says.
// Build and run: ninja -C out/gpu coop-sites-test && out/gpu/coop-sites-test.exe
//   BB_TEST_EBOOT=path\to\eboot.bin out/gpu/coop-sites-test.exe        (the game checks)
//   out/gpu/coop-sites-test.exe --write-json patches/coop-sites.json   (regenerate the file)
// No game file is in the repo or in CI: without BB_TEST_EBOOT the game checks are skipped and say so.
#include "party/coop_sites.h"
#include "party/eboot_image.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace coop::sites;

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            std::printf("FAIL line %d: %s\n", __LINE__, #c);             \
            ++g_fail;                                                    \
        }                                                                \
    } while (0)
#define CHECKF(c, ...)                                                   \
    do {                                                                 \
        if (!(c)) {                                                      \
            std::printf("FAIL line %d: ", __LINE__);                     \
            std::printf(__VA_ARGS__);                                    \
            std::printf("\n");                                           \
            ++g_fail;                                                    \
        }                                                                \
    } while (0)

static const char* kind_name(Kind k) {
    switch (k) {
    case Kind::Prologue: return "prologue";
    case Kind::Replace: return "replace";
    case Kind::Call: return "call";
    case Kind::TailJump: return "tail_jump";
    case Kind::Patch: return "patch";
    case Kind::Filter: return "filter";
    }
    return "?";
}

static std::string json_str(const char* s) {
    std::string o = "\"";
    for (; *s; ++s) {
        if (*s == '"' || *s == '\\') o += '\\';
        o += *s;
    }
    return o + "\"";
}

// What patches/coop-sites.json holds: one line per site, so a diff names the site that moved.
static std::string table_json() {
    std::string o = "{\n  \"format\": 1,\n  \"sites\": [\n";
    for (std::size_t i = 0; i < kCount; ++i) {
        const Site& s = *kAll[i];
        char buf[512];
        std::string hex;
        for (int k = 0; k < s.orig.n; ++k) {
            char h[4];
            std::snprintf(h, sizeof h, "%02x", s.orig.b[k]);
            hex += h;
        }
        std::snprintf(buf, sizeof buf, "{\"name\": %s, \"feature\": %s, \"kind\": \"%s\", \"off\": %llu, \"len\": %zu, "
                      "\"required\": %s, \"bytes\": \"%s\", \"target\": %llu}",
                      json_str(s.name).c_str(), json_str(s.feature).c_str(), kind_name(s.kind),
                      static_cast<unsigned long long>(s.off), s.span(), s.required ? "true" : "false", hex.c_str(),
                      static_cast<unsigned long long>(s.target));
        o += std::string("    ") + buf + (i + 1 < kCount ? ",\n" : "\n");
    }
    return o + "  ]\n}\n";
}

static void test_table() {
    CHECK(kCount > 0);
    std::set<std::string> names;
    std::map<std::string, int> required_per_feature;
    std::set<std::string> features;
    for (std::size_t i = 0; i < kCount; ++i) {
        const Site& s = *kAll[i];
        CHECKF(s.name && s.name[0], "site %zu has no name", i);
        CHECKF(s.feature && s.feature[0], "site %zu (%s) has no feature", i, s.name);
        CHECKF(names.insert(s.name).second, "name used twice: %s", s.name);
        CHECKF(s.off > 0 && s.off < 0x10000000, "%s: offset 0x%llx out of the image", s.name,
               static_cast<unsigned long long>(s.off));
        switch (s.kind) {
        case Kind::Prologue:
        case Kind::Replace:
            CHECKF(s.orig.n >= 5 && s.orig.n <= kMaxBytes, "%s: a %d-byte prologue cannot be relocated", s.name, s.orig.n);
            break;
        case Kind::Patch:
            CHECKF(s.orig.n > 0 && s.orig.n == s.patched.n, "%s: patch needs equal original and patched bytes", s.name);
            CHECKF(std::memcmp(s.orig.b, s.patched.b, s.orig.n) != 0, "%s: patch changes nothing", s.name);
            break;
        case Kind::Filter:
            CHECKF(s.orig.n >= 5 && s.patched.n > 0 && s.target > 0, "%s: a filter needs 5+ bytes, argument code and a resume", s.name);
            break;
        case Kind::Call:
        case Kind::TailJump:
            CHECKF(s.target > 0 && s.target < 0x10000000, "%s: no target", s.name);
            CHECKF(s.orig.n == 0, "%s: a call site has no original bytes (the target decides)", s.name);
            break;
        }
        features.insert(s.feature);
        if (s.required) ++required_per_feature[s.feature];
    }
    for (const std::string& f : features)
        CHECKF(f == "diagnostics" || required_per_feature[f] > 0, "feature %s has no required site", f.c_str());
    // No two writes overlap: the table says which feature stops working, not which one wins.
    for (std::size_t i = 0; i < kCount; ++i)
        for (std::size_t j = i + 1; j < kCount; ++j) {
            const Site &a = *kAll[i], &b = *kAll[j];
            const bool overlap = a.off < b.off + b.span() && b.off < a.off + a.span();
            if ((a.alternate || b.alternate) && a.off == b.off) continue;
            CHECKF(!overlap, "%s (0x%llx +%zu) overlaps %s (0x%llx +%zu)", a.name, static_cast<unsigned long long>(a.off),
                   a.span(), b.name, static_cast<unsigned long long>(b.off), b.span());
        }
    std::printf("  %zu sites, %zu features\n", kCount, features.size());
}

static bool read_file(const std::string& path, std::string* out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    *out = ss.str();
    return true;
}

static void test_json() {
    const char* path = COOP_SITES_JSON;
    std::string have;
    if (!read_file(path, &have)) {
        CHECKF(false, "%s cannot be read (generate it: coop-sites-test --write-json %s)", path, path);
        return;
    }
    have.erase(std::remove(have.begin(), have.end(), '\r'), have.end());
    CHECKF(have == table_json(), "%s does not match the table (regenerate: coop-sites-test --write-json %s)", path, path);
}

static void test_eboot(const char* path) {
    std::vector<std::uint8_t> img;
    if (!bbparty::eboot_image_stream(path, [&](const void* d, std::size_t n) {
            const auto* p = static_cast<const std::uint8_t*>(d);
            img.insert(img.end(), p, p + n);
        })) {
        CHECKF(false, "BB_TEST_EBOOT=%s is neither a SELF nor an ELF game executable", path);
        return;
    }
    int bad = 0;
    for (std::size_t i = 0; i < kCount; ++i) {
        const Site& s = *kAll[i];
        if (s.off + s.span() > img.size()) {
            CHECKF(false, "%s: offset 0x%llx is outside the %zu-byte image", s.name, static_cast<unsigned long long>(s.off),
                   img.size());
            ++bad;
            continue;
        }
        const std::uint8_t* at = img.data() + s.off;
        if (s.kind == Kind::Call || s.kind == Kind::TailJump) {
            const std::uint8_t op = s.kind == Kind::Call ? 0xe8 : 0xe9;
            std::int32_t rel;
            std::memcpy(&rel, at + 1, 4);
            const std::int64_t to = static_cast<std::int64_t>(s.off) + 5 + rel;
            CHECKF(at[0] == op && to == static_cast<std::int64_t>(s.target),
                   "%s: guest +0x%llx is not a %s to +0x%llx (opcode %02x, goes to +0x%llx)", s.name,
                   static_cast<unsigned long long>(s.off), kind_name(s.kind), static_cast<unsigned long long>(s.target), at[0],
                   static_cast<unsigned long long>(to));
            if (at[0] != op || to != static_cast<std::int64_t>(s.target)) ++bad;
        } else {
            const bool ok = std::memcmp(at, s.orig.b, s.orig.n) == 0;
            CHECKF(ok, "%s: guest +0x%llx does not hold the table's original bytes", s.name,
                   static_cast<unsigned long long>(s.off));
            if (!ok) ++bad;
        }
    }
    std::printf("  game image %s: %zu sites, %d wrong\n", path, kCount, bad);
}

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "--write-json") == 0) {
        std::ofstream f(argv[2], std::ios::binary);
        f << table_json();
        std::printf("wrote %s\n", argv[2]);
        return f ? 0 : 1;
    }
    std::printf("site table\n");
    test_table();
    std::printf("coop-sites.json\n");
    test_json();
    const char* eboot = std::getenv("BB_TEST_EBOOT");
    if (eboot && eboot[0]) {
        std::printf("game executable\n");
        test_eboot(eboot);
    } else {
        std::printf("game executable: skipped (BB_TEST_EBOOT not set)\n");
    }
    if (g_fail) std::printf("coop-sites-test: %d FAILED\n", g_fail);
    else std::printf("coop-sites-test: all passed\n");
    return g_fail ? 1 : 0;
}
