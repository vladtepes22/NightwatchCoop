// SPDX-License-Identifier: GPL-2.0-or-later
#include "assets.h"
#include "common.h"
#include "elf.h"
#include "mods.h"
#include "online.h"
#include "party.h"
#include "patches.h"
#include "prepare.h"
#include "restart_cover.h"
#include "shader_progress.h"

#include <windows.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <map>


namespace start {
namespace {

fs::path SelfPath() {
    wchar_t buffer[32768];
    const DWORD n = GetModuleFileNameW(nullptr, buffer, DWORD(std::size(buffer)));
    return fs::path(std::wstring(buffer, n));
}

struct Folders {
    fs::path engine;
    fs::path package;
    fs::path out;
};

Folders Locate() {
    Folders f;
    f.out = SelfPath().parent_path();
    f.engine = f.out.parent_path();
    std::error_code error;
    f.package = Lower(Utf8(f.engine.filename())) == "engine" && fs::is_regular_file(f.engine.parent_path() / "package.json", error)
                    ? f.engine.parent_path()
                    : f.engine;
    return f;
}

std::optional<std::string> SettingValue(const fs::path& config, const std::string& key) {
    return Setting(ReadSettings(config), key);
}

/// bb-shader-lab with its count passed on to the launcher as it works (shader_progress.h). One that hangs is
/// ended: the game then starts with the shaders compiled so far, and the others compile in play.
int RunShaderLab(const fs::path& lab, const std::vector<std::wstring>& arguments, std::string* output) {
    if (!shaderprogress::Wanted()) return RunProgram(lab, arguments, output);
    shaderprogress::Lines lines;
    shaderprogress::Relay relay([](const std::string& line) {
        std::fwrite(line.data(), 1, line.size(), stdout);
        std::fflush(stdout);
    });
    const unsigned long long quiet_ms = std::strtoull(Env("BB_SHADER_QUIET_MS", std::to_string(shaderprogress::QuietLimitMs)).c_str(), nullptr, 10);
    const int code = RunProgram(lab, arguments, output, nullptr, [&](std::string_view piece) {
        lines.Feed(piece, [&](std::string_view line) { relay.Take(line, GetTickCount64()); });
    }, quiet_ms);
    if (code == kQuietExit) Log("GPU cache: the shader compiler said nothing for %llu s and was ended", quiet_ms / 1000);
    relay.End();
    return code;
}

bool RecompileGpuCache(const fs::path& cache, const fs::path& recompiler) {
    std::error_code error;
    if (Env("BB_SHADER_STATES", "1") == "0" || !fs::is_regular_file(recompiler, error)) return false;
    bool all = true;
    for (const auto& entry : fs::directory_iterator(cache, error)) {
        std::error_code e;
        if (!entry.is_directory(e) || !fs::is_regular_file(entry.path() / "profile.bin", e)) continue;
        std::string output;
        const auto start = std::chrono::steady_clock::now();
        const int code = RunShaderLab(recompiler, {L"--recompile-cache", entry.path().native()}, &output);
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        const auto line = output.rfind("Shader cache:");
        if (code == 0 && line != std::string::npos) {
            Log("GPU cache %s: %s (%.1f s)", Utf8(entry.path().filename()).c_str(),
                Trim(output.substr(line + 14, output.find('\n', line) - line - 14)).c_str(), seconds);
        } else {
            fs::remove_all(entry.path(), e);
            Log("GPU cache %s: not recompiled (exit %d); its shaders compile again in play",
                Utf8(entry.path().filename()).c_str(), code);
            all = false;
        }
    }
    return all;
}

unsigned CatalogGpuVendor(const fs::path& catalog) {
    std::string text;
    try {
        text = ReadText(catalog / "gpu.txt");
    } catch (const Error&) {
        return 0;
    }
    unsigned vendor = 0;
    return std::sscanf(text.c_str(), "vendor %x", &vendor) == 1 ? vendor : 0;
}

bool HasGpuVendor(unsigned vendor) {
    char wanted[16];
    std::snprintf(wanted, sizeof(wanted), "VEN_%04X", vendor);
    DISPLAY_DEVICEW device{};
    device.cb = sizeof(device);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &device, 0); ++i) {
        if (Lower(Utf8(device.DeviceID)).find(Lower(wanted)) != std::string::npos) return true;
    }
    return false;
}

unsigned CacheGpuVendor(const fs::path& cache_folder) {
    fs::path driver_cache = cache_folder;
    driver_cache += ".vkcache";
    std::ifstream in(driver_cache, std::ios::binary);
    char header[12]{};
    if (!in.read(header, sizeof header) || std::memcmp(header, "BPBC", 4) != 0) return 0;
    std::uint32_t vendor = 0;
    std::memcpy(&vendor, header + 8, 4);
    return vendor;
}

void SeedGpuCache(const fs::path& cache, const fs::path& catalogs, const fs::path& game, const fs::path& eboot,
                  const fs::path& recompiler) {
    std::error_code error;
    if (Env("BB_SHADER_CATALOG", "1") == "0" || !fs::is_regular_file(recompiler, error)) return;
    std::map<fs::path, std::vector<fs::path>> by_game;
    for (const auto& entry : fs::directory_iterator(catalogs, error)) {
        std::error_code e;
        if (!entry.is_directory(e)) continue;
        if (fs::is_regular_file(entry.path() / "profile.bin", e)) {
            by_game[entry.path().filename()].push_back(entry.path());
            continue;
        }
        for (const auto& sub : fs::directory_iterator(entry.path(), e))
            if (sub.is_directory(e) && fs::is_regular_file(sub.path() / "profile.bin", e))
                by_game[sub.path().filename()].push_back(sub.path());
    }
    for (const auto& [game_name, candidates] : by_game) {
        std::error_code e;
        const fs::path target = cache / game_name;
        unsigned vendor = CacheGpuVendor(target);
        if (!vendor) {
            for (const unsigned preferred : {0x10DEu, 0x1002u, 0x8086u}) {
                if (HasGpuVendor(preferred)) {
                    vendor = preferred;
                    break;
                }
            }
        }
        const auto chosen = std::find_if(candidates.begin(), candidates.end(),
                                         [&](const fs::path& c) { return vendor && CatalogGpuVendor(c) == vendor; });
        if (chosen == candidates.end()) continue;
        const fs::path& catalog = *chosen;
        if (!fs::exists(target, e)) {
            fs::create_directories(target, e);
            fs::copy_file(catalog / "profile.bin", target / "profile.bin", e);
            Log("GPU cache %s: first start; the shader catalog's GPU profile used until the engine checks it",
                Utf8(game_name).c_str());
        }
        if (!fs::is_regular_file(target / "profile.bin", e)) continue;
        std::uint64_t files = 0, bytes = 0;
        for (const auto& file : fs::directory_iterator(catalog, e)) {
            ++files;
            bytes += file.file_size(e);
        }
        const fs::path marker = target / ("catalog-" + std::to_string(files) + "-" + std::to_string(bytes) + ".applied");
        if (fs::exists(marker, e)) continue;
        std::string output;
        const auto start = std::chrono::steady_clock::now();
        const int code = RunShaderLab(recompiler, {L"--seed-cache", catalog.native(), target.native(),
                                                   game.native(), eboot.native()}, &output);
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        const auto first = output.find("Shader catalog:");
        const auto last = output.rfind("Shader cache:");
        if (first != std::string::npos)
            Log("GPU cache %s: %s", Utf8(game_name).c_str(),
                Trim(output.substr(first + 16, output.find('\n', first) - first - 16)).c_str());
        if (code == 0 && last != std::string::npos)
            Log("GPU cache %s: %s (%.1f s)", Utf8(game_name).c_str(),
                Trim(output.substr(last + 14, output.find('\n', last) - last - 14)).c_str(), seconds);
        WriteText(marker, std::to_string(code) + "\n");
    }
}

void ResetStaleGpuCache(const fs::path& cache, const std::string& identity, const std::string& legacy,
                        const fs::path& recompiler) {
    const fs::path stamp = cache / "engine.txt";
    std::error_code error;
    try {
        const std::string stamped = Trim(ReadText(stamp));
        if (identity.empty() || stamped == identity) return;
        if (!legacy.empty() && stamped == legacy) {
            WriteText(stamp, identity + "\n");
            return;
        }
    } catch (const Error&) {
    }
    if (fs::is_directory(cache, error) && RecompileGpuCache(cache, recompiler)) {
        WriteText(stamp, identity + "\n");
        Log("GPU cache: the shader compiler changed (%s); recompiled before the start", identity.c_str());
        return;
    }
    bool removed = false;
    if (fs::is_directory(cache, error)) {
        for (const auto& entry : fs::directory_iterator(cache, error)) {
            if (entry.path() == stamp || Lower(Utf8(entry.path().extension())) == ".vkcache") continue;
            std::error_code e;
            if (entry.is_directory(e) && !entry.is_symlink(e)) fs::remove_all(entry.path(), e);
            else fs::remove(entry.path(), e);
            if (e) {
                Log("GPU cache: cannot remove %s: %s", Utf8(entry.path().filename()).c_str(), e.message().c_str());
                return;
            }
            removed = true;
        }
    }
    fs::create_directories(cache, error);
    WriteText(stamp, identity + "\n");
    if (removed)
        Log("GPU cache: cleared (%s: the shader compiler changed); shaders compile again on this start", identity.c_str());
}

std::string ConfigureFrameRate() {
    std::string fps = Env("BB_FPS", "60");
    if (fps == "120" || fps == "144") {
        SetEnv("BB_FPS", fps);
        SetEnv("BB_FPS_LIMIT", fps);
        SetEnv("BB_VBLANK_HZ", fps);
        return fps;
    }
    const bool digits = !fps.empty() && fps.find_first_not_of("0123456789") == std::string::npos && fps.size() < 6;
    if (fps == "uncap" || (digits && std::stoi(fps) > 90)) {
        std::string limit = digits ? fps : Env("BB_FPS_LIMIT", "240");
        if (limit.empty() || limit.find_first_not_of("0123456789") != std::string::npos) limit = "0";
        SetEnv("BB_FPS", "uncap");
        SetEnv("BB_FPS_LIMIT", limit);
        SetEnv("BB_VBLANK_HZ", "0");
        return "uncap";
    }
    if (fps != "30" && fps != "60" && fps != "90") {
        Log("Unsupported Windows FPS preset '%s'; using 60 FPS.", fps.c_str());
        fps = "60";
    }
    SetEnv("BB_FPS", fps);
    SetEnv("BB_FPS_LIMIT", fps);
    SetEnv("BB_VBLANK_HZ", fps == "90" ? "90" : "60");
    return fps;
}

std::optional<Size> DisplaySize() {
    SetProcessDPIAware();
    const int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
    if (w < 640 || h < 360) return std::nullopt;
    return Size{w - w % 2, h - h % 2};
}

// Set once RunProbe has started the game (RunPartyLoop restarts only a game that ran).
static bool g_probe_started = false;

int RunProbe(const fs::path& probe, const std::vector<std::wstring>& arguments, const fs::path& cwd) {
    HANDLE log = static_cast<HANDLE>(LogHandle());
    STARTUPINFOW startup{sizeof startup};
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = log ? log : GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = log ? log : GetStdHandle(STD_ERROR_HANDLE);
    std::fflush(stdout);
    std::wstring line = CommandLine(probe, arguments);
    std::string shown;
    for (const auto& a : arguments) shown += " '" + Utf8(a) + "'";
    Log("Starting: '%s'%s", Utf8(probe).c_str(), shown.c_str());
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(probe.c_str(), line.data(), nullptr, nullptr, TRUE, 0, nullptr, cwd.c_str(), &startup, &process))
        throw Error("cannot start " + Utf8(probe));
    g_probe_started = true;
    cover::GameStarted(process.dwProcessId);
    WaitForSingleObject(process.hProcess, INFINITE);
    cover::GameEnded();
    DWORD code = 0;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    CloseHandle(process.hThread);
    Log("bb-probe exited with code %u", unsigned(code));
    return int(code);
}

int Main(std::vector<std::wstring> arguments) {
    const Folders folders = Locate();
    std::optional<std::string> game = Env("BB_GAME_DIR");
    if (arguments.size() > 1 && arguments[0] == L"--game-dir") {
        game = Utf8(arguments[1]);
        arguments.erase(arguments.begin(), arguments.begin() + 2);
    }
    const fs::path data = Path(Env("BB_DATA_DIR", Utf8(folders.package)));
    const fs::path& out = folders.out;
    // bb-probe takes its shader cache's folder from this at its start, before it reads its
    // arguments; without it the folder was %APPDATA%\shadPS4 (bb-probe runs in engine\,
    // which has no user folder): shared with the shadPS4 emulator, never reset with an
    // engine update nor by the launcher's Clear, so a damaged or outdated shader stayed.
    // A party game keeps its state (party.json, saves, the launcher's commands) in the player's user
    // folder, which the party layer reads as BB_GPU_USER_DIR (the seamless fork's run_windows.py).
    if (PartyEnabled()) SetEnv("BB_GPU_USER_DIR", Env("BB_USER_DIR", Utf8(data / "user")));
    if (Env("BB_GPU_USER_DIR", "").empty()) SetEnv("BB_GPU_USER_DIR", Utf8(folders.package / "user"));
    // Where patches.bin and the party identity files are (party_runtime.cpp out_dir).
    SetEnv("BB_OUT_DIR", Utf8(out));
    {
        std::error_code error;
        fs::create_directories(Path(Env("BB_GPU_USER_DIR", "")), error); // bb-probe falls back without it
        // A command the launcher posted while the previous game was closing belongs to that game.
        fs::remove(Path(Env("BB_GPU_USER_DIR", "")) / "party_command.json", error);
    }
    // Which build this log is from (regressions: the co-op version and the exact commit).
    try {
        const auto package = nlohmann::json::parse(ReadText(folders.package / "package.json"));
        Log("Nightwatch Co-op %s: co-op %s, base %s, source %s", package.value("version", "?").c_str(),
            package.value("seamless", "?").c_str(), package.value("base", "?").c_str(),
            package.value("source", "?").substr(0, 12).c_str());
    } catch (const std::exception&) {
        Log("Nightwatch Co-op: development build (no package.json beside the engine)");
    }
    try {
        const auto package = nlohmann::json::parse(ReadText(folders.package / "package.json"));
        const std::string engine = package.value("engine", "");
        std::string identity = engine, legacy;
        try {
            const std::string id = Trim(ReadText(out / "gpu-cache.id"));
            if (!id.empty()) identity = "gpu " + id;
            const std::string old = Trim(ReadText(out / "gpu-cache.legacy.id"));
            if (!old.empty()) legacy = "gpu " + old;
        } catch (const Error&) {
        }
        ResetStaleGpuCache(Path(Env("BB_GPU_USER_DIR", "")) / "cache", identity, legacy, out / "bb-shader-lab.exe");
    } catch (const std::exception&) {
    }
    fs::create_directories(out);
    if (Lower(Utf8(folders.package)).find("onedrive") != std::string::npos)
        Log("Performance: this folder is synced by OneDrive (%s); OneDrive uploads its logs and "
            "shader cache while you play. A folder outside OneDrive (C:\\Games, for example) avoids that",
            Utf8(folders.package).c_str());
    // Steam adds its Vulkan layers to every program it starts. Its shader capture layer (Fossilize) cannot record
    // this renderer's pipelines ("Cannot copy unknown pNext sType") and a game started from Steam crashed inside the
    // AMD driver with it loaded. The renderer keeps its own pipeline cache, so the layer stays out of the game; the
    // Steam overlay is another layer and is not touched. A value the user set (0 included) is left as it is.
    if (const auto layer = Env("DISABLE_VK_LAYER_VALVE_steam_fossilize_1"))
        Log("Vulkan: Steam's shader capture layer left as set (DISABLE_VK_LAYER_VALVE_steam_fossilize_1=%s)", layer->c_str());
    else {
        SetEnv("DISABLE_VK_LAYER_VALVE_steam_fossilize_1", "1");
        Log("Vulkan: Steam's shader capture layer off for the game (DISABLE_VK_LAYER_VALVE_steam_fossilize_1=1)");
    }
    // AMD's switchable graphics layer hides every GPU but the one its profile picks. On laptops with an AMD processor
    // and an NVIDIA GPU a broken profile left a Vulkan program with no graphics card at all (Supermedo ec6f5b3ca,
    // their forum #927). The renderer ranks the GPUs itself (discrete first), so the game runs without the layer.
    // The Vulkan loader turns the layer off whenever the variable exists, whatever its value, so a 0 the user set is
    // taken out of the game's environment: DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1=0 loads the layer as before. Any
    // other value the user set is left as it is.
    if (const auto layer = Env("DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1"); layer && *layer == "0") {
        UnsetEnv("DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1");
        Log("Vulkan: AMD's switchable graphics layer left on (DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1=0)");
    } else if (layer)
        Log("Vulkan: AMD's switchable graphics layer left as set (DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1=%s)", layer->c_str());
    else {
        SetEnv("DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1", "1");
        Log("Vulkan: AMD's switchable graphics layer off for the game (DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1=1)");
    }
    if (!Env("BB_CONFIG")) SetEnv("BB_CONFIG", Utf8(data / "bbport.ini"));
    const fs::path config = Path(*Env("BB_CONFIG"));
    const auto settings = ReadSettings(config);
    // Legacy CPU (prepare.cpp): legacy_cpu=1/0 in bbport.ini forces the translations on or off;
    // without it (or with "auto") the CPU decides. The environment wins over the file.
    if (const auto legacy = Setting(settings, "legacy_cpu"); legacy && !Env("BB_LEGACY_CPU") && (*legacy == "0" || *legacy == "1"))
        SetEnv("BB_LEGACY_CPU", *legacy);
    // Jump on L3 (mods.cpp JumpL3Layer): jump_l3=1 in bbport.ini, the environment wins over the file.
    if (const auto jump = Setting(settings, "jump_l3"); jump && !Env("BB_JUMP_L3") && (*jump == "0" || *jump == "1"))
        SetEnv("BB_JUMP_L3", *jump);
    try {
        Log(ConfigureOnline(settings, data) ? "Online: configured server profile and automatic game redirect"
                                            : "Online: offline mode");
    } catch (const Error& error) {
        Log("Online configuration: %s", error.what());
        return 1;
    }
    std::error_code error;
    if (!Env("BB_FSR411_DIR") && !fs::is_directory(folders.engine / "fsr4_411", error) && fs::is_directory(data / "fsr4_411", error))
        SetEnv("BB_FSR411_DIR", Utf8(data / "fsr4_411"));
    if (!Env("BB_FSR4VK_DIR") && fs::is_regular_file(folders.engine / "fsr4vk" / "amd_fidelityfx_upscaler_vk.dll", error))
        SetEnv("BB_FSR4VK_DIR", Utf8(folders.engine / "fsr4vk"));
    if (!Env("BB_FSR_SDK_DIR") && fs::is_regular_file(folders.engine / "fsr_sdk" / "amd_fidelityfx_loader_vk.dll", error))
        SetEnv("BB_FSR_SDK_DIR", Utf8(folders.engine / "fsr_sdk"));
    const fs::path remembered = out / "game_dir.txt";
    if ((!game || game->empty()) && fs::is_regular_file(remembered, error)) game = Trim(ReadText(remembered));
    const fs::path game_dir = game && !game->empty() ? Path(*game) : folders.package.parent_path() / "CUSA03173";
    if (!fs::is_regular_file(game_dir / "eboot.bin", error)) {
        Log("No eboot.bin in %s (pass --game-dir or set BB_GAME_DIR).", Utf8(game_dir).c_str());
        return 1;
    }
    const fs::path original = fs::canonical(game_dir);
    WriteText(remembered, Utf8(original));
    SetEnv("BB_GAME_DIR", Utf8(original));
    {
        std::vector<std::wstring> all(arguments);
        all.insert(all.begin(), {L"--game-dir", original.native()});
        SetEnv("BB_RESTART_COMMAND", Utf8(CommandLine(SelfPath(), all)));
    }

    fs::path merged;
    try {
        merged = BuildModsOverlay(original, out, Path(Env("BB_MODS_DIR", Utf8(data / "mods"))),
                                  Path(Env("BB_MODS_CONFIG", Utf8(data / "mods.json"))), Env("BB_MODS_ENABLED", "1") == "1");
    } catch (const std::exception& e) {
        Log("Mods: %s", e.what());
        return 1;
    }
    std::optional<fs::path> overlay;
    if (fs::canonical(merged) != original) overlay = merged;
    struct Cleanup {
        std::optional<fs::path>& overlay;
        ~Cleanup() {
            if (overlay) try {
                    RemoveOverlay(*overlay);
                } catch (...) {
                }
        }
    } cleanup{overlay};
    const char* const core[] = {"dvdroot_ps4/shader/gxshader.shaderbnd.dcx", "dvdroot_ps4/other/systex.tpf.dcx"};
    std::string missing;
    for (const char* name : core)
        if (!fs::is_regular_file(merged / Path(name), error)) missing += (missing.empty() ? "" : ", ") + std::string(name);
    if (!missing.empty() && overlay &&
        std::all_of(std::begin(core), std::end(core), [&](const char* n) { return fs::is_regular_file(original / Path(n), error); })) {
        Log("Mods: the merged game lost its own files; starting without mods");
        RemoveOverlay(*overlay);
        overlay.reset();
        merged = original;
        missing.clear();
    }
    if (!missing.empty()) {
        Log("The game folder %s is incomplete: %s missing. Dump or extract the game again (base game plus the 1.09 update).",
            Utf8(original).c_str(), missing.c_str());
        return 1;
    }
    // Lantern 0.9.41: a map archive's data half (.tpfbdt and the like) missing or empty beside its header: the
    // area loads without textures or never finishes loading. Logged only (players' logs showed endless loads).
    // Clinic NW-9c4f91d: any empty file in the map folder too (a complete dump has none): the game reopens it
    // every frame behind an endless loading screen (an empty m24 .tpf.dcx did so in a test copy).
    {
        int lost = 0;
        std::error_code walk;
        for (fs::recursive_directory_iterator it(merged / "dvdroot_ps4" / "map", fs::directory_options::skip_permission_denied, walk), end;
             !walk && it != end; it.increment(walk)) {
            const std::string ext = it->path().extension().string();
            std::error_code none;
            if (ext.size() < 4 || ext.compare(ext.size() - 3, 3, "bhd")) {
                const bool data_half = ext.size() >= 4 && !ext.compare(ext.size() - 3, 3, "bdt");  // named beside its header below
                if (!data_half && it->is_regular_file(none) && it->file_size(none) == 0 && ++lost <= 8)
                    Log("Game check: %s is empty: the game copy is incomplete. Its area loads without it or never "
                        "finishes loading. Copy the game again from your dump (base game plus the 1.09 update).",
                        Utf8(it->path()).c_str());
                continue;
            }
            fs::path data = it->path();
            data.replace_extension(ext.substr(0, ext.size() - 3) + "bdt");
            if (fs::is_regular_file(data, none) && fs::file_size(data, none) > 0) continue;
            if (++lost <= 8)
                Log("Game check: %s is missing or empty: the game copy is incomplete. Its area loads without textures or "
                    "never finishes loading. Copy the game again from your dump (base game plus the 1.09 update).",
                    Utf8(data).c_str());
        }
        if (lost > 8) Log("Game check: %d of the game's map files are missing or empty in all", lost);
    }
    SetEnv("BB_GAME_MERGED", Utf8(merged));

    try {
        PrepareImage(merged, out, folders.engine);
    } catch (const GameCheckError& e) {
        Log("\nUnsupported game files: %s\nSet BB_SKIP_GAME_CHECK=1 to start anyway.", e.what());
        return 2;
    } catch (const std::exception& e) {
        Log("prepare failed: %s", e.what());
        return 1;
    }
    for (const char* key : {"BB_DREAM_MIRROR_ASSET", "BB_ENGINE_IMAGE_SHA256", "BB_PC_MENU_ASSETS", "BB_REBIRTH_ASSETS"})
        UnsetEnv(key);
    bool other_edition = false;
    try {
        (void)VerifyExecutable(out / "eboot.elf");
    } catch (const std::exception&) {
        std::string code;
        try {
            code = Trim(ReadText(out / "game-code.txt"));
        } catch (const std::exception&) {
        }
        std::string title;
        try {
            title = SfoText(ParseSfo(ReadFile(merged / "sce_sys" / "param.sfo")), "TITLE_ID");
        } catch (const std::exception&) {
        }
        other_edition = code == "unchecked" ? title != "CUSA03173" : code != "1.09";
    }
    if (other_edition) SetEnv("BB_OTHER_EDITION", "1");
    else UnsetEnv("BB_OTHER_EDITION");
    try {
        SetEnv("BB_ENGINE_IMAGE_SHA256", VerifyExecutable(out / "eboot.elf"));
        // the Dream mirror and Rebirth are prepared whatever their settings: the game mounts them while they are on
        {
            try {
                const fs::path asset = PrepareMirror(merged, out / "eboot.elf", data / "engine-assets");
                SetEnv("BB_DREAM_MIRROR_ASSET", Utf8(asset));
                Log("Engine: Dream mirror prepared locally: %s", Utf8(asset).c_str());
            } catch (const std::exception& e) {
                Log("Engine: Dream mirror skipped: %s", e.what());
            }
        }
        {
            try {
                const fs::path menus = PrepareMenuAssets(merged, out / "eboot.elf", data / "engine-assets",
                                                         out / "bb-engine-assets.exe", true);
                SetEnv("BB_PC_MENU_ASSETS", Utf8(menus));
                Log("Engine: native PC menus prepared locally: %s", Utf8(menus).c_str());
                SetEnv("BB_REBIRTH_ASSETS", Utf8(menus));
            } catch (const std::exception& e) {
                Log("Engine: native PC menus disabled: %s", e.what());
            }
        }
    } catch (const std::exception& e) {
        Log("Engine: enhancement preparation skipped: %s", e.what());
    }
    UnsetEnv("BB_FILE_FIXES");
    if (Env("BB_EFFECT_FIXES", "") != "0") {
        try {
            std::vector<std::string> notes;
            const auto fixed = PrepareEffectFixes(merged, data / "engine-assets", notes);
            for (const std::string& note : notes) Log("Engine: Ebrietas effect fix: %s", note.c_str());
            if (!fixed.empty()) {
                std::string list;
                for (const auto& [relative, file] : fixed) list += relative + "\t" + Utf8(file) + "\n";
                WriteText(out / "file-fixes.txt", list);
                SetEnv("BB_FILE_FIXES", Utf8(out / "file-fixes.txt"));
                Log("Engine: Ebrietas' trail effect replaced as Nexus mod 41 does, in %zu effect files "
                    "(BB_EFFECT_FIXES=0 keeps the game's)", fixed.size());
            }
        } catch (const std::exception& e) {
            Log("Engine: Ebrietas effect fix skipped: %s", e.what());
        }
    }
    if (!Env("BB_DISPLAY_SIZE") || Env("BB_DISPLAY_SIZE", "").empty()) {
        if (const auto size = DisplaySize()) {
            SetEnv("BB_DISPLAY_SIZE", std::to_string(size->w) + "x" + std::to_string(size->h));
            if (Lower(Setting(settings, "output_res").value_or("")) == "auto")
                Log("Output resolution: the display's own, %dx%d", size->w, size->h);
        }
    }
    if (Env("BB_AUTO_RENDER_RES", "") == "1")
        for (const char* key : {"BB_RENDER_RES", "BB_OUTPUT_RES", "BB_AUTO_RENDER_RES"}) UnsetEnv(key);
    const std::string fps = ConfigureFrameRate();
    std::optional<std::pair<Size, Size>> scaled;
    if (Env("BB_RENDER_RES", "").empty() && !other_edition) {
        try {
            scaled = ScaledSizes(ReadSettings(config));
        } catch (const Error&) {
        }
    }
    std::string live = "0";
    if (scaled) {
        live = Env("BB_LIVE_RES", "");
        if (live.empty()) live = SettingValue(config, "live_resolution").value_or("0");
        if (live.empty()) live = "0";
        if (live == "auto") {
            std::string answer;
            try {
                RunProgram(out / "bb-gpu-capabilities.exe", {L"--live-resolution"}, &answer);
            } catch (const Error&) {
            }
            live = Trim(answer).empty() ? "0" : Trim(answer);
        }
        live = live == "1" ? "1" : "0";
    }
    const auto size_text = [](Size s) { return std::to_string(s.w) + "x" + std::to_string(s.h); };
    if (live == "1") {
        Log("Output %s: live resolution changes (live_resolution=0: startup patch)", size_text(scaled->second).c_str());
    } else if (scaled) {
        SetEnv("BB_RENDER_RES", size_text(scaled->first));
        SetEnv("BB_OUTPUT_RES", size_text(scaled->second));
        SetEnv("BB_AUTO_RENDER_RES", "1");
        if (std::int64_t(scaled->first.w) * scaled->first.h > 1920ll * 1080 && !Env("BB_DMEM_MB")) {
            if (const unsigned long error = PoolRefused(9152))
                Log("Memory: Windows refused the 9152 MiB pool a scene above 1080p uses (error %lu); 5056 MiB, "
                    "some models may not show at this resolution", error);
            else
                SetEnv("BB_DMEM_MB", "9152");
        }
        Log("Output %s: scene %s, direct memory %s MiB (live_resolution=1: live changes)", size_text(scaled->second).c_str(),
            size_text(scaled->first).c_str(), Env("BB_DMEM_MB", "5056").c_str());
    }
    PatchResult patches;
    try {
        patches = CompilePatches(PatchRequest{
            .out = out,
            .xml = folders.engine / "patches" / "Bloodborne.xml",
            .settings = config,
            .game = merged,
            .patches_dir = Path(Env("BB_PATCHES_DIR", Utf8(data / "patches"))),
            .patches_config = Path(Env("BB_PATCHES_CONFIG", Utf8(data / "patches.json"))),
            .fps = fps,
            .extra = Env("BB_PATCHES", ""),
            .render_res = Env("BB_RENDER_RES", ""),
            .output_res = Env("BB_OUTPUT_RES", ""),
            .game_mods = overlay.has_value(),
        });
    } catch (const std::exception& e) {
        Log("Patches: %s", e.what());
        return 1;
    }
    if (Env("BB_PARTY_HASH_ONLY", "") == "1") {
        // bb-start --party-hashes (the launcher's lobby check): the start up to here wrote the party
        // identity files exactly as a game start does; print their hashes and stop before the game.
        const auto hash_of = [&](const char* file) {
            std::string found = "-";
            try {
                const std::string text = ReadText(out / file);
                for (std::size_t pos = 0; pos < text.size();) {
                    std::size_t end = text.find('\n', pos);
                    if (end == std::string::npos) end = text.size();
                    const std::string line = Trim(std::string_view(text).substr(pos, end - pos));
                    if (line.rfind("hash ", 0) == 0) found = line.substr(5);
                    pos = end + 1;
                }
            } catch (const std::exception&) {
            }
            return found;
        };
        std::printf("party-hashes mods %s patches %s\n", hash_of("party_mods.txt").c_str(),
                    hash_of("party_patch_hash.txt").c_str());
        std::fflush(stdout);
        return 0;
    }
    if (!(patches.ui == Size{1920, 1080})) {
        SetEnv("BB_UI_SIZE", size_text(patches.ui));
        Log("Widescreen: UI viewport %s (the 16:9 stage centred in it)", size_text(patches.ui).c_str());
    } else {
        UnsetEnv("BB_UI_SIZE");
    }
    if ((patches.heap_patch || patches.main_heap) && !Env("BB_DMEM_MB")) {
        SetEnv("BB_DMEM_MB", "9152");
        Log("Patches: the game's heaps are enlarged; direct memory 9152 MiB");
    }
    if (const auto dmem = Env("BB_DMEM_MB"); dmem && *dmem == "9152") {
        if (const unsigned long error = PoolRefused(9152))
            Log("Memory: Windows refused the 9152 MiB pool before the start (error %lu)", error);
        PoolHandOff(9152);
    } else if (!dmem) {
        if (const unsigned long error = PoolRefused(5056))
            Log("Memory: Windows refused the 5056 MiB pool before the start (error %lu)", error);
        PoolHandOff(5056);
    } else {
        PoolHandOff(0);
    }
    try {
        SeedGpuCache(Path(Env("BB_GPU_USER_DIR", "")) / "cache", folders.engine / "shader-catalog", merged,
                     out / "eboot.elf", out / "bb-shader-lab.exe");
    } catch (const std::exception&) {
    }
    const fs::path probe = out / "bb-probe.exe";
    std::vector<std::wstring> command{(out / "boot-linked.bin").native(), L"--content-profile", (out / "content.bin").native(),
                                      L"--patches", (out / "patches.bin").native(), L"--app0", merged.native(), L"--user",
                                      Path(Env("BB_USER_DIR", Utf8(data / "user"))).native(), L"--timeout",
                                      Wide(Env("BB_TIMEOUT", "0"))};
    command.insert(command.end(), arguments.begin(), arguments.end());
    return RunProbe(probe, command, folders.engine);
}

}
}

int wmain(int argc, wchar_t** argv) {
    start::InitLog();
    std::vector<std::wstring> arguments(argv + 1, argv + argc);
    try {
        if (arguments.size() == 4 && arguments[0] == L"--test-prepare") {
            start::PrepareImage(arguments[1], arguments[2], arguments[3]);
            return 0;
        }
        if (arguments.size() == 5 && arguments[0] == L"--test-mods") {
            const fs::path overlay = start::BuildModsOverlay(arguments[1], arguments[2], arguments[3], arguments[4], true);
            std::printf("%s\n", start::Utf8(overlay).c_str());
            return 0;
        }
        if (arguments.size() == 10 && arguments[0] == L"--test-patches") {
            const auto result = start::CompilePatches(start::PatchRequest{
                .out = arguments[1],
                .xml = fs::path(arguments[2]) / "patches" / "Bloodborne.xml",
                .settings = arguments[3],
                .game = arguments[4],
                .patches_dir = arguments[8],
                .patches_config = arguments[9],
                .fps = start::Utf8(arguments[5]),
                .extra = start::Env("BB_PATCHES", ""),
                .render_res = start::Utf8(arguments[6]),
                .output_res = start::Utf8(arguments[7]),
            });
            start::Log("heap_patch=%d ui=%dx%d", int(result.heap_patch), result.ui.w, result.ui.h);
            return 0;
        }
        if (!arguments.empty() && arguments[0] == L"--party-hashes") {
            // The launcher's lobby check: the party mods and patches hashes a start would have now,
            // without the game (see Main). Not while a game of this install runs: it rewrites out/.
            arguments.erase(arguments.begin());
            start::SetEnv("BB_PARTY_HASH_ONLY", "1");
            return start::Main(arguments);
        }
        return start::RunPartyLoop([&](bool& game_ran) {
            start::g_probe_started = false;
            const int status = start::Main(arguments);
            game_ran = start::g_probe_started;
            return status;
        });
    } catch (const std::exception& e) {
        start::Log("bb-start: %s", e.what());
        return 1;
    }
}
