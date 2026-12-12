// SPDX-License-Identifier: GPL-3.0-or-later
// The mod overlay on a game folder that is a Windows cloud-files (OneDrive) sync root: one chr file is an
// online-only placeholder. A placeholder cannot be hard linked (Windows error 396), so Link copies it, which makes the
// sync provider download it. With the provider running the overlay builds; with it not running (OneDrive closed or
// signed out) the download fails and Start must stop with a message that names the cause and the way out (NW-84654ec).
// The sync root is made with cldapi (CfRegisterSyncRoot / CfCreatePlaceholders) and a minimal provider answers
// FETCH_DATA; a PC without cldapi or an NTFS temp folder skips the test.
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include "start/mods.h"

namespace {
namespace fs = std::filesystem;

struct SyncReg { DWORD size; LPCWSTR name; LPCWSTR version; PVOID id; DWORD idLen; PVOID fid; DWORD fidLen; GUID provider; };
struct SyncPol { DWORD size; USHORT hp, hm, pp, pm; DWORD insync, hard, ph; };
struct FsMeta { FILE_BASIC_INFO basic; LARGE_INTEGER size; };
struct PhInfo { LPCWSTR rel; FsMeta meta; LPCVOID fid; DWORD fidLen; DWORD flags; HRESULT result; LONGLONG usn; };
struct CbInfo {
    DWORD size; LONGLONG conn; PVOID ctx; LPCWSTR guid; LPCWSTR dos; DWORD serial; LARGE_INTEGER rootId; PVOID rootIdent;
    DWORD rootIdentLen; LARGE_INTEGER fileId; LARGE_INTEGER fileSize; PVOID ident; DWORD identLen; LPCWSTR path;
    LARGE_INTEGER transfer; UCHAR prio; PVOID cv; PVOID proc; LARGE_INTEGER request;
};
struct CbParams { ULONG size; ULONG flags; LARGE_INTEGER offset; LARGE_INTEGER length; };
struct OpInfo { DWORD size; DWORD type; LONGLONG conn; LARGE_INTEGER transfer; PVOID cv; PVOID sync; LARGE_INTEGER request; };
struct OpParams { ULONG size; ULONG flags; LONG status; const void* buffer; LARGE_INTEGER offset; LARGE_INTEGER length; };
struct CbReg { DWORD type; void(CALLBACK* fn)(const CbInfo*, const CbParams*); };
using RegFn = HRESULT(WINAPI*)(LPCWSTR, const SyncReg*, const SyncPol*, DWORD);
using UnregFn = HRESULT(WINAPI*)(LPCWSTR);
using CreateFn = HRESULT(WINAPI*)(LPCWSTR, PhInfo*, DWORD, DWORD, PDWORD);
using ConnectFn = HRESULT(WINAPI*)(LPCWSTR, const CbReg*, LPCVOID, DWORD, LONGLONG*);
using DisconnectFn = HRESULT(WINAPI*)(LONGLONG);
using ExecFn = HRESULT(WINAPI*)(const OpInfo*, OpParams*);

constexpr LONGLONG kSize = 4096;
ExecFn execute;

void CALLBACK Fetch(const CbInfo* info, const CbParams* p) {
    static char data[kSize];
    std::memset(data, 'D', sizeof data);
    OpInfo op{};
    op.size = sizeof op;
    op.type = 0;  // CF_OPERATION_TYPE_TRANSFER_DATA
    op.conn = info->conn;
    op.transfer = info->transfer;
    op.request = info->request;
    OpParams pr{};
    pr.size = sizeof pr;
    pr.buffer = data + p->offset.QuadPart;
    pr.offset = p->offset;
    pr.length.QuadPart = kSize - p->offset.QuadPart;
    execute(&op, &pr);
}

void Put(const fs::path& file, const char* text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

int failures = 0;
void Expect(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

}  // namespace

int main() {
    const HMODULE cldapi = LoadLibraryW(L"cldapi.dll");
    if (!cldapi) {
        std::printf("SKIP: no cldapi.dll\n");
        return 0;
    }
    const auto reg = reinterpret_cast<RegFn>(GetProcAddress(cldapi, "CfRegisterSyncRoot"));
    const auto unreg = reinterpret_cast<UnregFn>(GetProcAddress(cldapi, "CfUnregisterSyncRoot"));
    const auto create = reinterpret_cast<CreateFn>(GetProcAddress(cldapi, "CfCreatePlaceholders"));
    const auto connect = reinterpret_cast<ConnectFn>(GetProcAddress(cldapi, "CfConnectSyncRoot"));
    const auto disconnect = reinterpret_cast<DisconnectFn>(GetProcAddress(cldapi, "CfDisconnectSyncRoot"));
    execute = reinterpret_cast<ExecFn>(GetProcAddress(cldapi, "CfExecute"));
    if (!reg || !unreg || !create || !connect || !disconnect || !execute) {
        std::printf("SKIP: cldapi lacks the cloud files functions\n");
        return 0;
    }

    std::error_code ec;
    const fs::path root = fs::temp_directory_path(ec) / ("nw-cloud-overlay-" + std::to_string(GetCurrentProcessId()));
    fs::remove_all(root, ec);
    const fs::path game = root / "game", chr = game / "dvdroot_ps4" / "chr", mods = root / "mods", out = root / "out";
    Put(game / "eboot.bin", "e");
    Put(chr / "plain.dcx", "plain");
    Put(chr / "target.dcx", "game");
    Put(mods / "m" / "dvdroot_ps4" / "chr" / "target.dcx", "mod");
    fs::create_directories(out);

    SyncReg r{};
    r.size = sizeof r;
    r.name = L"NightwatchTest";
    r.version = L"1";
    r.id = const_cast<wchar_t*>(L"id");
    r.idLen = 6;
    r.provider = GUID{0x4e57, 0x0001, 0x0002, {1, 2, 3, 4, 5, 6, 7, 8}};
    SyncPol policy{};
    policy.size = sizeof policy;
    policy.hp = 2;  // full hydration
    policy.pp = 2;  // full population
    // Flag 2: the root is not populated on demand (no provider answer needed to list it).
    if (FAILED(reg(game.c_str(), &r, &policy, 2))) {
        std::printf("SKIP: a cloud files sync root cannot be made in %s (not NTFS?)\n", root.string().c_str());
        fs::remove_all(root, ec);
        return 0;
    }
    PhInfo placeholder{};
    placeholder.rel = L"c5090_2.tpf.dcx";
    placeholder.meta.basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
    placeholder.meta.size.QuadPart = kSize;
    placeholder.fid = L"f";
    placeholder.fidLen = 4;
    placeholder.flags = 2;  // MARK_IN_SYNC
    DWORD processed = 0;
    if (FAILED(create(chr.c_str(), &placeholder, 1, 0, &processed)) || FAILED(placeholder.result)) {
        std::printf("SKIP: no placeholder could be made\n");
        unreg(game.c_str());
        fs::remove_all(root, ec);
        return 0;
    }
    const DWORD attributes = GetFileAttributesW((chr / "c5090_2.tpf.dcx").c_str());
    Expect(attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS),
           "the file is an online-only placeholder");

    // No provider running: the download fails, Start stops with the cause and the way out.
    bool threw = false;
    try {
        start::BuildModsOverlay(game, out, mods, root / "none.json", true);
    } catch (const std::exception& e) {
        threw = true;
        const std::string text = e.what();
        Expect(text.find("c5090_2.tpf.dcx") != std::string::npos, "the message names the file");
        Expect(text.find("cloud-only file (OneDrive)") != std::string::npos, "the message says it is a cloud-only file");
        Expect(text.find("Windows error 362") != std::string::npos, "the message carries the Windows error");
        Expect(text.find("Always keep on this device") != std::string::npos, "the message names the way out");
    }
    Expect(threw, "an undownloadable placeholder stops the overlay");
    int kept = 0;
    for (const auto& entry : fs::directory_iterator(out, ec))
        if (entry.is_directory() && entry.path().filename().string().rfind("mod-game-", 0) == 0) ++kept;
    Expect(kept == 0, "no half-built overlay folder is kept");

    // The provider running (OneDrive signed in): the copy downloads the file and the overlay builds.
    LONGLONG key = 0;
    const CbReg table[2] = {{0, Fetch}, {0xFFFFFFFF, nullptr}};  // FETCH_DATA, end
    if (FAILED(connect(game.c_str(), table, nullptr, 0, &key))) {
        std::printf("SKIP: the test provider could not connect\n");
    } else {
        fs::path overlay;
        try {
            overlay = start::BuildModsOverlay(game, out, mods, root / "none.json", true);
        } catch (const std::exception& e) {
            std::printf("FAIL: with the provider running: %s\n", e.what());
            ++failures;
        }
        if (!overlay.empty()) {
            const fs::path file = overlay / "dvdroot_ps4" / "chr" / "c5090_2.tpf.dcx";
            Expect(fs::exists(file) && fs::file_size(file, ec) == std::uintmax_t(kSize), "the placeholder was downloaded into the overlay");
            std::string text;
            {
                std::ifstream mod(overlay / "dvdroot_ps4" / "chr" / "target.dcx", std::ios::binary);
                mod >> text;
            }
            Expect(text == "mod", "the mod's file still wins");
            start::RemoveOverlay(overlay);
        }
        disconnect(key);
    }
    unreg(game.c_str());
    fs::remove_all(root, ec);
    if (!failures) std::printf("cloud overlay test: ok\n");
    return failures ? 1 : 0;
}
