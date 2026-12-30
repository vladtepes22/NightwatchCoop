// SPDX-License-Identifier: GPL-3.0-or-later
// Converted game files (gpu/shim/bbport_zstd_files.cpp): which file an open gets. A converted copy is used while the original
// is the one it was made from; one that is missing, not as long as it was written, or was found damaged while it
// unpacked (Drop) gives the original.
#include <sys/stat.h>

#include <cassert>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include "bbport_zstd_files.h"

namespace fs = std::filesystem;

extern "C" {
int (*runtime_file_redirect)(const char*, char*, size_t) = nullptr;
int (*runtime_file_redirect_drop)(const char*) = nullptr;
}

namespace {
fs::path g_game, g_out;
void Put(const fs::path& p, std::size_t n) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << std::string(n, 'x');
}
long long Mtime(const fs::path& p) {
    struct _stat64 st;
    assert(_stat64(p.string().c_str(), &st) == 0);
    return st.st_mtime;
}
/// Whether an open of this game file goes to the converted copy.
bool Converted(const std::string& rel) {
    char host[1024];
    std::snprintf(host, sizeof host, "%s", (g_game / "dvdroot_ps4" / rel).string().c_str());
    const std::string before = host;
    const bool used = runtime_file_redirect(("/dvdroot_ps4/" + rel).c_str(), host, sizeof host) != 0;
    assert(used == (before != host));
    return used;
}
}  // namespace

int main() {
    const fs::path base = fs::temp_directory_path() / ("bbport-zstd-files-" + std::to_string(std::time(nullptr)));
    g_game = base / "game", g_out = base / "out";
    const char* const names[] = {"map/m24/a.flver.dcx", "map/m24/b.flver.dcx", "map/m25/a.flver.dcx", "msg/engus/item.msgbnd.dcx",
                                 "msg/deude/item.msgbnd.dcx", "chr/c0000.chrbnd.dcx"};
    fs::create_directories(g_out);
    std::ofstream man(g_out / "bbzstd.manifest");
    man << "bbzstd 1 level=9 windowlog=0\n";
    for (const char* n : names) {
        Put(g_game / "dvdroot_ps4" / n, 200);
        Put(g_out / "dvdroot_ps4" / n, 150);
        man << "F\t" << n << "\t200\t" << Mtime(g_game / "dvdroot_ps4" / n) << "\t150\n";
    }
    man << "DONE\t6\n";
    man.close();
    assert(BbZstdFiles::Enable(g_out.string()) && runtime_file_redirect && runtime_file_redirect_drop);

    assert(!BbZstdFiles::Drop("map:/m24/a.flver.dcx"));  // not opened yet: the damaged data was not the converted copy's
    for (const char* n : names) assert(Converted(n));
    assert(!Converted("map/m24/unknown.flver.dcx"));

    // damaged while it unpacked: only that file, by the game's own names, once
    std::string original;
    assert(BbZstdFiles::Drop("map:/M24/a.flver.dcx", &original) && original == "/app0/dvdroot_ps4/map/m24/a.flver.dcx");
    assert(!Converted(names[0]) && Converted(names[2]));
    assert(!BbZstdFiles::Drop("map:/m24/a.flver.dcx"));  // the original is damaged too: nothing left to fall back to
    assert(BbZstdFiles::Drop("msg:/engus/item.msgbnd") && !Converted(names[3]) && Converted(names[4]));
    assert(runtime_file_redirect_drop("/app0/dvdroot_ps4/chr/c0000.chrbnd.dcx") && !Converted(names[5]));
    assert(!BbZstdFiles::Drop("chr/c0000.chrbnd.dcx") && !BbZstdFiles::Drop("hkxbnd:/h24/x.hkx") && !BbZstdFiles::Drop(""));

    // cut short, gone, or the original changed
    Put(g_out / "dvdroot_ps4" / names[1], 149);
    assert(!Converted(names[1]));
    fs::remove(g_out / "dvdroot_ps4" / names[2]);
    assert(!Converted(names[2]));
    Put(g_game / "dvdroot_ps4" / names[4], 201);
    assert(!Converted(names[4]));

    fs::remove_all(base);
    std::puts("zstd-files-test: ok");
    return 0;
}
