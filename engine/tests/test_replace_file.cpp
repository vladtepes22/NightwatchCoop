// The party's side files (src/replace_file.h, shim/party/party_async_io.cpp): a write that fails anywhere leaves the file that
// is there as it was. Temporary folder only. ninja -C out/gpu replace-file-test && out/gpu/replace-file-test
#include <cstdio>
#include <cstdlib>
#include <cstring>

// A full disk: the write, the flush or the close reports it.
enum { kNone, kWrite, kFlush, kClose };
static int g_fault = kNone;
static size_t test_fwrite(const void* p, size_t one, size_t n, FILE* f) {
    return std::fwrite(p, one, g_fault == kWrite ? n / 2 : n, f);
}
static int test_fflush(FILE* f) { return std::fflush(f) || g_fault == kFlush ? EOF : 0; }
static int test_fclose(FILE* f) { return std::fclose(f) || g_fault == kClose ? EOF : 0; }
#define fwrite test_fwrite
#define fflush test_fflush
#define fclose test_fclose
#include "../src/replace_file.h"
#undef fwrite
#undef fflush
#undef fclose

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "party/party_async_io.h"

namespace fs = std::filesystem;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

static std::string Read(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}
static void Put(const fs::path& p, const std::string& text) { std::ofstream(p, std::ios::binary | std::ios::trunc) << text; }

int main() {
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path() / ("bb-replace-file-" + std::to_string(std::rand()) + "-test");
    fs::remove_all(dir, ec);
    CHECK(fs::create_directories(dir));
    const fs::path file = dir / "party_story.json", tmp = dir / "party_story.json.tmp";
    const std::string path = file.string(), old = "{\"queue\":[1,2,3]}", next = "{\"queue\":[4]}";

    CHECK(bb_replace_file(path.c_str(), old.data(), old.size()) == 0 && Read(file) == old);  // no file yet
    for (int fault : {kWrite, kFlush, kClose}) {
        g_fault = fault;
        CHECK(bb_replace_file(path.c_str(), next.data(), next.size()) == -1);
        g_fault = kNone;
        CHECK(Read(file) == old && !fs::exists(tmp));
    }
    CHECK(bb_replace_file(path.c_str(), next.data(), next.size()) == 0 && Read(file) == next && !fs::exists(tmp));

    // The writer thread's Replace: the copy cannot be opened (a folder has its name), then it can.
    Put(file, old);
    CHECK(fs::create_directory(tmp));
    coop::asyncio::Replace(path, next);
    CHECK(coop::asyncio::Drain(5000));
    CHECK(Read(file) == old);
    CHECK(fs::remove(tmp));
    coop::asyncio::Replace(path, next);
    CHECK(coop::asyncio::Drain(5000));
    CHECK(Read(file) == next && !fs::exists(tmp));

    fs::remove_all(dir, ec);
    std::puts("PASS: a side file that cannot be replaced is left as it was");
    return 0;
}
