// SPDX-License-Identifier: GPL-3.0-or-later
#include "patches.h"
#include "elf.h"
#include "game_heaps.h"
#include "light_grid.h"
#include "party.h"
#include "physics_hints.h"
#include "party_wins.h"
#include "xml.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <set>

namespace start {
namespace {

constexpr std::uint64_t kBase = 0x400000;
const Size kOutput{1920, 1080};
const double kPresetScales[] = {1.0, 1.5, 1.7, 2.0, 3.0};
const char* const kResolutionTemplate = "Resolution Patch 1280x720 (16:9)";
const char* const kScaledBase = "90 FPS++";
const char* const kSprint = "Sprint Fix (High FPS)";
const char* const kIntelTonemap = "Intel Black Tonemap Fix";
const char* const kSfxWorkaround = "Intel 12th Gen+ SFX workaround";
const char* const kHeapPatch = "Increased Graphics Heap Sizes";
// The game's MAIN heap size (heap budget table 0x4736d40, row 1, entry 0). See where it is written.
constexpr std::uint64_t kMainHeap = 0x4736dc0;
constexpr std::uint64_t kMainHeapPs4 = 0x20c00000, kMainHeapGrown = 0x40000000;
constexpr std::uint64_t kGxRegion = 0x1d9933d;
constexpr unsigned kGxRegionGame = 160, kGxRegionDefault = 288, kGxRegionMax = 416;

using Write = std::pair<std::uint64_t, Bytes>;
using Writes = std::vector<Write>;

// Live FPS (visy 0.7.8 18907808, from Mrsuss60's Windows port): the Deltatime base and the clock in the
// engine (gpu/shim/engine/live_clock.cpp) instead of the FPS++ code. These patches write the same
// timers and frame constants and are left out with it (Mrsuss60's LIVE_FPS_CONFLICTS), and so are
// external patches whose name says fps++, no deltatime or performance patch.
const char* const kLiveBase = "60 FPS++ (Deltatime)";
const std::set<std::string> kLiveConflicts{"30 FPS++",   "60FPS (no deltatime)",  "60 FPS++",
                                           "90 FPS++",   "Uncap FPS++",           "Sprint Fix (High FPS)",
                                           "Performance Patch (perf increase)"};
bool LiveExternalConflict(const std::string& name) {
    const std::string n = Lower(name);
    return n.find("fps++") != std::string::npos || n.find("no deltatime") != std::string::npos ||
           n.find("performance patch") != std::string::npos;
}

// Live FPS wanted for this start: BB_LIVE_FPS wins over bbport.ini live_fps (on by default, as in
// visy's tree); never at the game's own 30 FPS or with BB_FPS_PATCH=0. Must agree with
// LiveWanted in gpu/shim/engine/live_clock_rules.h.
bool LiveFpsWanted(const std::map<std::string, std::string>& settings, const std::string& fps) {
    const auto off = [](std::string v) {
        v = Lower(Trim(v));
        return v.empty() || v == "0" || v == "off" || v == "false" || v == "no";
    };
    const std::string patch = Env("BB_FPS_PATCH", "");
    if (fps == "30" || (!patch.empty() && off(patch))) return false;
    const std::string env = Env("BB_LIVE_FPS", "");
    return !off(!env.empty() ? env : Setting(settings, "live_fps").value_or("1"));
}

const std::map<std::string, std::vector<std::string>>& FpsPresets() {
    static const std::map<std::string, std::vector<std::string>> presets{
        {"30", {}}, {"60", {"60 FPS++"}}, {"90", {"90 FPS++", kSprint}}, {"uncap", {"Uncap FPS++", kSprint}}};
    return presets;
}

const std::vector<std::tuple<std::string, const char*, const char*>>& Effects() {
    static const std::vector<std::tuple<std::string, const char*, const char*>> effects{
        {"effect_chromatic_aberration", "Disable Chromatic Aberration", nullptr},
        {"effect_dof", "Disable DoF", nullptr},
        {"effect_motion_blur", "Disable Motion Blur (perf increase)", nullptr},
        {"effect_ssao", "Disable SSAO", nullptr},
        {"effect_game_aa", "Disable AA", nullptr},
        {"effect_dynamic_shadows", "Disable Dynamic Light Shadows (perf increase)", nullptr},
        {"effect_ssr", nullptr, "Enable Screen Space Reflections (READ NOTE)"},
        {"skip_intro", nullptr, "Skip Intro"},
        {"debug_camera", nullptr, "Restore Debug Camera"},
        {"debug_menu", nullptr, "Restore Debug Menu (READ NOTES)"},
    };
    return effects;
}
// model_lod: 0 the game's, 1 lower (visy 0.7.2). 2 applies the Lower patch: with the lowest level
// the game draws nothing for a model without a third level of detail (the Lecture Building's
// floor). -2 is an opt-in: its bias reaches one of the game's three model draw paths only, and many
// objects past their nearest level were not drawn at all (Central Yharnam's corpses). A -2 saved
// before settings_rev 2 applies nothing: the game turns it into 0 at its first start.
const std::map<std::string, std::string> kModelLod{
    {"-2", "Model LOD -2 (Highest)"}, {"1", "Model LOD 1 (Lower)"}, {"2", "Model LOD 1 (Lower)"}};
// Every model LOD patch stays the engine's to set, so a patch file cannot turn -2 or 2 on.
const char* const kModelLodPatches[] = {"Model LOD -2 (Highest)", "Model LOD 1 (Lower)", "Model LOD 2 (Lowest)"};
const std::set<std::string> kDefaultOff{"effect_chromatic_aberration", "effect_dof", "effect_motion_blur", "effect_game_aa"};
const std::set<std::string> kBloodborneIds{"CUSA00207", "CUSA00208", "CUSA00299", "CUSA00900", "CUSA01363",
                                           "CUSA03014", "CUSA03023", "CUSA03173", "CUSA03179"};

Bytes F32(double value) {
    Bytes out(4);
    Store<float>(out.data(), float(value));
    return out;
}
Bytes Concat(std::initializer_list<Bytes> parts) {
    Bytes out;
    for (const Bytes& p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}
template <typename T> Bytes Le(T value) {
    Bytes out(sizeof value);
    Store<T>(out.data(), value);
    return out;
}

std::string Repr(const std::vector<std::string>& names) {
    std::string out = "[";
    for (std::size_t i = 0; i < names.size(); ++i) {
        const std::string& n = names[i];
        const char quote = (n.find('\'') != std::string::npos && n.find('"') == std::string::npos) ? '"' : '\'';
        out += (i ? ", " : "") + std::string(1, quote);
        for (char c : n) {
            if (c == '\\' || c == quote) out += '\\';
            out += c;
        }
        out += quote;
    }
    return out + "]";
}

std::optional<std::int64_t> ParseInt(std::string_view text, bool allow_negative = false) {
    std::string t = Trim(text);
    std::erase(t, '_');
    bool negative = false;
    if (!t.empty() && (t[0] == '+' || t[0] == '-')) {
        negative = t[0] == '-';
        t.erase(0, 1);
    }
    if (t.empty()) return std::nullopt;
    int base = 10;
    if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) base = 16, t.erase(0, 2);
    else if (t.size() > 2 && t[0] == '0' && (t[1] == 'o' || t[1] == 'O')) base = 8, t.erase(0, 2);
    else if (t.size() > 2 && t[0] == '0' && (t[1] == 'b' || t[1] == 'B')) base = 2, t.erase(0, 2);
    else if (t.size() > 1 && t[0] == '0' && t.find_first_not_of('0') != std::string::npos) return std::nullopt;
    std::uint64_t value = 0;
    for (char c : t) {
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'z' ? c - 'a' + 10 : c >= 'A' && c <= 'Z' ? c - 'A' + 10 : 99;
        if (d >= base) return std::nullopt;
        value = value * std::uint64_t(base) + std::uint64_t(d);
    }
    if (negative && !allow_negative) return std::nullopt;
    return negative ? -std::int64_t(value) : std::int64_t(value);
}

Bytes Encode(const XmlElement& line) {
    const std::string kind = line.Get("Type", ""), value = line.Get("Value", "");
    if (kind == "bytes") return FromHex(value);
    if (kind == "bytes16" || kind == "bytes32" || kind == "bytes64") {
        const auto number = ParseInt(value);
        if (!number) throw Error("invalid literal for int(): '" + value + "'");
        const int n = std::stoi(kind.substr(5)) / 8;
        if (n < 8 && std::uint64_t(*number) >> (n * 8)) throw Error("int too big to convert");
        Bytes out(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) out[std::size_t(i)] = std::uint8_t(std::uint64_t(*number) >> (8 * i));
        return out;
    }
    if (kind == "float32" || kind == "float64") {
        char* end = nullptr;
        const std::string t = Trim(value);
        const double v = std::strtod(t.c_str(), &end);
        if (t.empty() || *end) throw Error("could not convert string to float: '" + value + "'");
        if (kind == "float32") return F32(v);
        return Le<double>(v);
    }
    if (kind == "utf8") {
        Bytes out(value.begin(), value.end());
        out.push_back(0);
        return out;
    }
    if (kind == "utf16") {
        const std::wstring w = Wide(value);
        Bytes out;
        for (wchar_t c : w) Append<std::uint16_t>(out, std::uint16_t(c));
        out.push_back(0);
        out.push_back(0);
        return out;
    }
    throw Error("unsupported patch type '" + kind + "'");
}

struct Segments {
    std::vector<std::pair<std::uint64_t, std::uint64_t>> ranges;
    bool Contains(std::uint64_t offset, std::size_t size) const {
        return std::any_of(ranges.begin(), ranges.end(),
                           [&](const auto& r) { return r.first <= offset && offset + size <= r.second; });
    }
};

Segments EbootSegments(const Bytes& elf) {
    Segments s;
    for (const Ph& p : ProgramHeaders(elf))
        if (p.type == 1) s.ranges.emplace_back(p.vaddr, p.vaddr + p.memsz);
    return s;
}

class PatchFile {
public:
    explicit PatchFile(const fs::path& path) : path_(path), root_(ParseXml(path)) {}
    const fs::path& FilePath() const { return path_; }
    const XmlElement& Root() const { return *root_; }
    /// The Metadata of patch `name` for this app version (nullptr: none).
    const XmlElement* Meta(const std::string& name, const std::string& app_version) const {
        for (const XmlElement* meta : root_->Iter("Metadata"))
            if (meta->Get("Name") == name && meta->Get("AppVer") == app_version && meta->Get("AppElf", "eboot.bin") == "eboot.bin")
                return meta;
        return nullptr;
    }

    Writes Compile(const std::vector<std::string>& names, const std::string& app_version, const Segments& segments) const {
        std::map<std::string, const XmlElement*> found;
        for (const XmlElement* meta : root_->Iter("Metadata")) {
            const auto name = meta->Get("Name");
            if (name && std::find(names.begin(), names.end(), *name) != names.end() &&
                meta->Get("AppVer") == app_version && meta->Get("AppElf", "eboot.bin") == "eboot.bin")
                found[*name] = meta;
        }
        std::vector<std::string> missing;
        for (const std::string& n : names)
            if (!found.count(n)) missing.push_back(n);
        if (!missing.empty()) throw Error("patches not found for app version " + app_version + ": " + Repr(missing));
        Writes writes;
        for (const std::string& name : names) {
            for (const XmlElement* line : found[name]->Iter("Line")) {
                const std::string address = line->Get("Address", "");
                const auto value = ParseInt(address);
                if (!value) throw Error(name + ": invalid literal for int(): '" + address + "'");
                const std::uint64_t offset = std::uint64_t(*value) - kBase;
                Bytes data = Encode(*line);
                if (!segments.Contains(offset, data.size()))
                    throw Error(name + ": address " + address + " is outside the eboot");
                writes.emplace_back(offset, std::move(data));
            }
        }
        return writes;
    }

private:
    fs::path path_;
    std::unique_ptr<XmlElement> root_;
};


std::map<std::uint64_t, Bytes> ScaledRateValues(int fps) {
    const Bytes frame = Concat({FromHex("41c7442418"), F32(1.0 / fps)});
    const std::uint32_t cap = fps == 90 ? 10000 : fps == 120 ? 8000 : 6500;
    Bytes four = Concat({F32(3.0 / fps), F32(3.0 / fps), F32(3.0 / fps), F32(3.0 / fps)});
    return {
        {0x0F383CA, F32(1.0 / fps)},
        {0x1CBDB42, Concat({FromHex("c7857cffffff"), F32(0.0125 * 90 / fps), FromHex("909090909090")})},
        {0x1929676, Le<std::int32_t>(fps / 6)},
        {0x192C405, Le<std::int32_t>(fps / 3)},
        {0x2434840, frame}, {0x243485A, frame}, {0x243487E, frame}, {0x24348B3, frame},
        {0x25629F0, Concat({Bytes{0xbf}, Le<std::uint32_t>(990000 / fps)})},
        {0x2C012CC, Concat({Bytes{0x81, 0xff}, Le(cap), Bytes{0x7e, 0x05, 0xbf}, Le(cap), FromHex("e98aeb3b00")})},
        {0x4CF6420, four},
        {0x4D27FD4, F32(-3.0 / fps)}, {0x4D27FE0, F32(3.0 / fps)},
        {0x4D29170, F32(1.0 / fps)},
    };
}

constexpr std::uint64_t kEffectSecondStep = 0x4D27C4C;

Writes RateScaled(const Writes& writes, int fps) {
    auto values = ScaledRateValues(fps);
    const Bytes sixtieth = F32(1.0 / 60), step = F32(1.0 / fps);
    const bool step_fix = Env("BB_FRAME_STEP_FIX", "1") != "0";
    Writes out;
    std::set<std::uint64_t> seen;
    for (const auto& [offset, data] : writes) {
        const auto it = values.find(offset + kBase);
        if (step_fix && it == values.end() && data == sixtieth && offset + kBase != kEffectSecondStep) {
            out.emplace_back(offset, step);
            continue;
        }
        if (it != values.end()) {
            if (it->second.size() != data.size())
                throw Error(std::string(kScaledBase) + ": " + Hex(offset + kBase) + " changed size");
            out.emplace_back(offset, it->second);
            seen.insert(offset + kBase);
        } else {
            out.emplace_back(offset, data);
        }
    }
    std::string missing;
    for (const auto& [address, _] : values)
        if (!seen.count(address)) missing += (missing.empty() ? "" : ", ") + Hex(address);
    if (!missing.empty()) throw Error(std::string(kScaledBase) + ": no write at " + missing);
    return out;
}

const std::set<std::uint64_t> kEffectDataRate{0x26FB39F, 0x4CAD7FC};
const std::map<std::uint64_t, std::uint32_t> kCameraDefaults{
    {0x183a4c3, 0x19c}, {0x183a4cd, 0x1a0}, {0x183a4d7, 0x1a4}, {0x183a4e1, 0x1a8}, {0x183a4f5, 0x1b0},
    {0x183a4ff, 0x1b4}, {0x183a509, 0x1b8}, {0x183a527, 0x1c4}, {0x183a531, 0x1c8}, {0x183a53b, 0x1cc},
    {0x183a649, 0x238}, {0x183a653, 0x23c}, {0x183a65d, 0x240}, {0x183a8c1, 0x19c}, {0x183a8cb, 0x1a0},
    {0x183a8d5, 0x1a4}, {0x183a8df, 0x1a8}, {0x183a8f3, 0x1b0}, {0x183a8fd, 0x1b4}, {0x183a907, 0x1b8},
    {0x183a925, 0x1c4}, {0x183a92f, 0x1c8}, {0x183a939, 0x1cc}, {0x183aa47, 0x238}, {0x183aa51, 0x23c},
    {0x183aa5b, 0x240}};
const std::pair<std::uint64_t, std::uint64_t> kCameraParameterBlocks[] = {{0x183FF29, 0x183FF70},
                                                                          {0x1840799, 0x18407EB}};
constexpr std::uint32_t kPitchAngle = 0x238, kPitchKept = 0x1a8;
const std::map<std::uint64_t, double> kCameraGameEases{{0x4D25E68, 0.1}, {0x4D25E94, 1.0 / 30}};
constexpr std::uint64_t kCameraLockBlend = 0x183A7DE;
const Bytes kCameraLockBlendGame{0xcd, 0xcc, 0x4c, 0x3d};
constexpr std::uint64_t kStatusStepFirst = 0x1CBC4FB, kStatusStepSecond = 0x1CBC511;
const Bytes kStatusStepGame{0x37, 0xb7, 0x06, 0x03}, kStatusStepFrameTime{0xf3, 0xe3, 0xa9, 0x03};

constexpr std::uint64_t kCameraJump = 0x183DC96, kCameraWallEscape = 0x183DCFE;

double PerFrame(double weight, double frames, std::optional<std::uint32_t> field = std::nullopt) {
    if (field == kPitchAngle || !(0 < weight && weight < 1)) return weight;
    if (field == kPitchKept) return std::pow(weight, frames);
    return 1 - std::pow(1 - weight, frames);
}

bool InCameraBlock(std::uint64_t at) {
    return std::any_of(std::begin(kCameraParameterBlocks), std::end(kCameraParameterBlocks),
                       [&](const auto& block) { return block.first <= at && at < block.second; });
}

bool CameraRetune(std::uint64_t at, std::size_t size) {
    if (kCameraDefaults.count(at) || at == kCameraJump || at == kCameraWallEscape) return true;
    return std::any_of(std::begin(kCameraParameterBlocks), std::end(kCameraParameterBlocks),
                       [&](const auto& block) { return at < block.second && at + size > block.first; });
}

Bytes FollowCameraWrite(std::uint64_t at, Bytes data, int fps) {
    if (const auto field = kCameraDefaults.find(at); field != kCameraDefaults.end())
        return F32(PerFrame(Load<float>(data.data()), 60.0 / fps, field->second));
    if (data.size() == 11 && data[0] == 0x41 && data[1] == 0xc7 && data[2] == 0x85 && InCameraBlock(at)) {
        const Bytes weight = F32(PerFrame(Load<float>(data.data() + 7), 60.0 / fps, Load<std::uint32_t>(data.data() + 3)));
        std::copy(weight.begin(), weight.end(), data.begin() + 7);
        return data;
    }
    if (const auto ease = kCameraGameEases.find(at); ease != kCameraGameEases.end())
        return F32(PerFrame(ease->second, 30.0 / fps));
    return data;
}

Writes CorrectFrameRate(const Writes& writes, std::optional<int> fps, const Bytes& elf, bool game_camera) {
    const bool convert_camera = !game_camera && fps && Env("BB_CAMERA_FIX", "0") == "1";
    game_camera = game_camera && fps;
    Writes out;
    for (const auto& [offset, listed] : writes) {
        const std::uint64_t at = offset + kBase;
        Bytes data = listed;
        if (kEffectDataRate.count(at)) continue;
        if (game_camera) {
            if (CameraRetune(at, data.size())) continue;
            if (const auto ease = kCameraGameEases.find(at); ease != kCameraGameEases.end()) {
                out.emplace_back(offset, F32(PerFrame(ease->second, 30.0 / *fps)));
                continue;
            }
        }
        if (convert_camera) data = FollowCameraWrite(at, std::move(data), *fps);
        out.emplace_back(offset, std::move(data));
    }
    const auto game_has = [&](std::uint64_t at, const Bytes& bytes) {
        return OriginalBytes(elf, at - kBase, bytes.size()) == bytes;
    };
    if (std::any_of(out.begin(), out.end(), [](const Write& w) { return w.first + kBase == kStatusStepFirst; }) &&
        game_has(kStatusStepSecond, kStatusStepGame))
        out.emplace_back(kStatusStepSecond - kBase, kStatusStepFrameTime);
    if (convert_camera && game_has(kCameraLockBlend, kCameraLockBlendGame))
        out.emplace_back(kCameraLockBlend - kBase, F32(PerFrame(Load<float>(kCameraLockBlendGame.data()), 30.0 / *fps)));
    return out;
}

// The port's frame-time code (scripts/cloth_time.py, cloth.py, foliage_time.py, air_drag.py; their
// bytes in frame_time_code.inc): the cloth steps with a steady time (a stutter is no kick to capes
// and dresses) and as on PS4, plants sway by the frame's time, and the air drag of a jump is the
// one per second of 30 FPS. On by default; BB_CLOTH_TIME / BB_STEADY_CLOTH (bbport.ini steady_cloth)
// / BB_FOLIAGE_TIME / BB_AIR_DRAG = 0 leave one out. Its code lives in the code segment's last page
// past the segment's end (src/probe.c lets patches write there). Applied after the FPS preset: the
// air drag replaces the FPS++ patches' jump to their own drag code at the same spot.
struct FrameTimeSite {
    std::uint64_t at;
    const char* hex;
};
struct FrameTimeGroup {
    const char* name;
    const char* env;
    const char* setting;
    bool needs_cloth_time;
    std::vector<FrameTimeSite> originals, writes;
};
#include "frame_time_code.inc"

void FrameTimeCode(const Bytes& elf, const Segments& segments, const std::map<std::string, std::string>& settings,
                   Writes& writes, std::vector<std::string>& names, bool live) {
    if (live) {
        // The Deltatime base reads the measured frame time in the cloth, plant and motion code itself
        // (it rewrites the jump drag's site too): ours on top would correct the same steps twice.
        Log("Patches: steady cloth, plant sway and jump drag left out: the Live FPS base steps them");
        return;
    }
    const bool page_free =
        std::any_of(segments.ranges.begin(), segments.ranges.end(), [](const auto& r) { return r.second == kPatchCodeEnd; }) &&
        std::none_of(segments.ranges.begin(), segments.ranges.end(), [](const auto& r) {
            return r.second != kPatchCodeEnd && r.first < kPatchCodePageEnd && r.second > kPatchCodeEnd;
        });
    if (!page_free) {
        Log("Patches: steady cloth, plant sway and jump drag left out: unexpected code segment layout");
        return;
    }
    bool cloth_time = false;
    for (const FrameTimeGroup& group : kFrameTimeGroups) {
        if (Env(group.env, "") == "0" || (group.setting && Setting(settings, group.setting).value_or("1") == "0")) {
            Log("Patches: %s off (%s=0)", group.name, group.setting ? group.setting : group.env);
            continue;
        }
        if (group.needs_cloth_time && !cloth_time) {
            Log("Patches: %s left out: it steps with Steady cloth time, which is off", group.name);
            continue;
        }
        const auto differs = std::find_if(group.originals.begin(), group.originals.end(), [&](const FrameTimeSite& s) {
            const Bytes original = FromHex(s.hex);
            return OriginalBytes(elf, s.at, original.size()) != original;
        });
        if (differs != group.originals.end()) {
            Log("Patches: %s left out: this executable differs at %#llx", group.name,
                (unsigned long long)(differs->at + kBase));
            continue;
        }
        for (const FrameTimeSite& w : group.writes) writes.emplace_back(w.at, FromHex(w.hex));
        names.push_back(group.name);
        if (std::string_view(group.env) == "BB_CLOTH_TIME") cloth_time = true;
    }
}

void OldHuntersEdition(const Bytes& elf, Writes& writes) {
    constexpr std::uint64_t kEditionCall = 0x1fb6d20;
    const Bytes call = FromHex("e8bb210000");
    if (OriginalBytes(elf, kEditionCall, call.size()) == call)
        writes.emplace_back(kEditionCall, FromHex("b801000000"));
    else
        Log("Patches: The Old Hunters edition left alone: this executable differs there");
}

// Portuguese (Brazil): the game maps its language through tables per sales region, and this
// content's region (param.sfo USER_DEFINED_PARAM_1 = 13: Europe) has no pt-BR. Its text table turns
// pt-BR (game language 7, porBR) into pt-PT (17, porPT), and its voice table (a separate one, read
// at 0x1fb98f8) turns it into English (1, engb). Entry 7 of both keeps pt-BR, so msg/porbr and the
// *_ptb voices (on the disc) load as on a Brazilian console. Other languages are untouched.
void BrazilianPortuguese(const Bytes& elf, Writes& writes) {
    constexpr std::uint64_t kEuropeText = 0x47367c0 + 7 * 4, kEuropeVoice = 0x4736a80 + 7 * 4;
    if (OriginalBytes(elf, kEuropeText, 4) == Le<std::uint32_t>(17) &&
        OriginalBytes(elf, kEuropeVoice, 4) == Le<std::uint32_t>(1)) {
        writes.emplace_back(kEuropeText, Le<std::uint32_t>(7));
        writes.emplace_back(kEuropeVoice, Le<std::uint32_t>(7));
    } else {
        Log("Patches: Portuguese (Brazil) left alone: this executable differs there");
    }
}

// ---- The game's graphics heaps (game_heaps.h) ----
bool HeapsArePs4(const Bytes& elf) {
    return OriginalBytes(elf, game_heaps::kGraphicsPrivateAt, game_heaps::kHeapWord) ==
               Le<std::uint64_t>(game_heaps::kGraphicsPrivatePs4) &&
           OriginalBytes(elf, game_heaps::kGraphicsPrivateBAt, game_heaps::kHeapWord) ==
               Le<std::uint64_t>(game_heaps::kGraphicsPrivateBPs4);
}

// The enlarged heaps' own refusals (BB_GAME_HEAPS=0, BB_DMEM_MB, commit limit, a refused pool), for growing them only
// to make room for the sun shadow atlas.
bool EnlargeAllowed() {
    const auto dmem = Env("BB_DMEM_MB");
    const std::uint64_t commit = CommitLimitMb();
    return Env("BB_GAME_HEAPS", "") != "0" &&
           !(dmem && std::strtoull(dmem->c_str(), nullptr, 10) < game_heaps::kPoolEnlargedMib) &&
           !(commit && commit < 16384) && !PoolRefused(game_heaps::kPoolEnlargedMib);
}

std::uint64_t PoolFor(game_heaps::Base base) {
    const auto dmem = Env("BB_DMEM_MB");
    return game_heaps::PoolMib(dmem.has_value(), dmem ? std::strtoull(dmem->c_str(), nullptr, 10) : 0, base);
}

unsigned long long Mib(std::uint64_t bytes) {
    return (unsigned long long)(bytes / game_heaps::kMiB);
}

game_heaps::Decision DecideHeaps(game_heaps::Inputs in) {
    in.pool_ps4_mib = PoolFor(game_heaps::Base::Ps4);
    in.pool_enlarged_mib = PoolFor(game_heaps::Base::Enlarged);
    game_heaps::Decision d = game_heaps::Decide(in);
    // The large pool is probed only when the PS4 one has no room for the chosen atlas.
    if (d.outcome == game_heaps::Outcome::Sized && d.base == game_heaps::Base::Ps4 && (d.sun_room_reduced || !d.fits) &&
        !in.enlarge_allowed && EnlargeAllowed()) {
        in.enlarge_allowed = true;
        d = game_heaps::Decide(in);
    }
    return d;
}

Writes HeapWrites(const game_heaps::Decision& d, int chosen_sun, std::uint64_t gx_region_extra) {
    using game_heaps::Outcome;
    if (d.outcome == Outcome::PatchOwnsTable) {
        if (chosen_sun > game_heaps::kSunShadowGame)
            Log("Patches: the game's graphics heaps are set by a patch, which wins: no room added for the %llux%llu "
                "sun shadow atlas",
                (unsigned long long)game_heaps::SunAtlasSide(chosen_sun),
                (unsigned long long)game_heaps::SunAtlasSide(chosen_sun));
        return {};
    }
    if (d.outcome == Outcome::TableDiffers) {
        Log("Patches: the game's graphics heaps left at their size: this executable differs there");
        return {};
    }
    if (d.sun_room_reduced)
        Log("Patches: the %llu MiB memory pool has no room for the %llux%llu sun shadow atlas; the heaps hold a "
            "%llux%llu one, so a lower sun shadow resolution is safer",
            (unsigned long long)PoolFor(d.base), (unsigned long long)game_heaps::SunAtlasSide(chosen_sun),
            (unsigned long long)game_heaps::SunAtlasSide(chosen_sun),
            (unsigned long long)game_heaps::SunAtlasSide(d.sun_quality),
            (unsigned long long)game_heaps::SunAtlasSide(d.sun_quality));
    if (d.enlarged_for_room) Log("Patches: the game's graphics heaps enlarged to make room for the sun shadow atlas");
    Writes out;
    if (d.write_private) out.emplace_back(game_heaps::kGraphicsPrivateAt, Le<std::uint64_t>(d.sizes.graphics_private));
    if (d.write_private_b)
        out.emplace_back(game_heaps::kGraphicsPrivateBAt, Le<std::uint64_t>(d.sizes.graphics_private_b));
    if (!out.empty())
        Log("Patches: the game's graphics heaps %llu and %llu MiB (the PS4's %llu and %llu): GX range +%llu MiB, sun "
            "shadow atlas %llux%llu +%llu MiB; %llu of %llu MiB direct memory",
            Mib(d.sizes.graphics_private), Mib(d.sizes.graphics_private_b), Mib(game_heaps::kGraphicsPrivatePs4),
            Mib(game_heaps::kGraphicsPrivateBPs4), Mib(d.base == game_heaps::Base::Ps4 ? gx_region_extra : 0),
            (unsigned long long)game_heaps::SunAtlasSide(d.sun_quality),
            (unsigned long long)game_heaps::SunAtlasSide(d.sun_quality),
            Mib(game_heaps::SunShadowExtraBytes(d.sun_quality)), Mib(game_heaps::DirectMemoryNeed(d.sizes)),
            (unsigned long long)PoolFor(d.base));
    return out;
}


int Round(double v) {
    return int(std::nearbyint(v));
}

double PresetScale(const std::map<std::string, std::string>& settings) {
    int preset = 0;
    try {
        const std::string text = Setting(settings, "preset").value_or("0");
        preset = text.empty() ? 0 : std::stoi(text);
    } catch (const std::exception&) {
        throw Error("invalid preset");
    }
    if (preset == int(std::size(kPresetScales))) {
        double scale = 1.3;
        try {
            const std::string value = Setting(settings, "render_scale").value_or("1.3");
            scale = value.empty() ? 1.3 : std::stod(value);
        } catch (const std::exception&) {
            scale = 1.3;
        }
        return std::clamp(std::isfinite(scale) ? scale : 1.3, 1.0, 3.0);
    }
    return kPresetScales[std::clamp(preset, 0, int(std::size(kPresetScales)) - 1)];
}

std::optional<Size> RenderSize(const std::map<std::string, std::string>& settings, const std::string& override_size) {
    if (!override_size.empty()) {
        const auto size = ParseSize(override_size);
        if (!size) throw Error("invalid render resolution " + override_size);
        return size;
    }
    if (Setting(settings, "upscaler").value_or("fsr3") == "off") return std::nullopt;
    const double scale = PresetScale(settings);
    if (scale == 1.0) return std::nullopt;
    return Size{std::max(4, Round(kOutput.w / scale / 4) * 4), std::max(4, Round(kOutput.h / scale / 4) * 4)};
}

Size OutputSize(const std::map<std::string, std::string>& settings) {
    std::string value = Lower(Setting(settings, "output_res").value_or(""));
    if (value == "auto") value = Env("BB_DISPLAY_SIZE", "");
    if (const auto size = ParseSize(value); size && size->w > 0 && size->h > 0) return *size;
    return kOutput;
}

Size UiSize(const std::map<std::string, std::string>& settings, Size out) {
    Size ui = kOutput;
    if (Setting(settings, "widescreen").value_or("1") == "0" || std::int64_t(out.w) * kOutput.h == std::int64_t(out.h) * kOutput.w)
        ui = kOutput;
    else if (std::int64_t(out.w) * kOutput.h > std::int64_t(out.h) * kOutput.w)
        ui = {std::min(8192, Round(double(kOutput.h) * out.w / out.h / 2) * 2), kOutput.h};
    else
        ui = {kOutput.w, std::min(8192, Round(double(kOutput.w) * out.h / out.w / 2) * 2)};
    if (Env("BB_SHARP_UI", "") == "1") {
        const double k = std::min(double(out.w) / ui.w, double(out.h) / ui.h);
        if (k > 1.0) ui = {std::min(8192, Round(ui.w * k / 2) * 2), std::min(8192, Round(ui.h * k / 2) * 2)};
    }
    return ui;
}


std::vector<std::string> EffectPatches(const std::map<std::string, std::string>& settings) {
    std::vector<std::string> names;
    for (const auto& [key, off, on] : Effects()) {
        const auto value = Setting(settings, key);
        if (!value) {
            if (kDefaultOff.count(key) && off) names.push_back(off);
            continue;
        }
        const char* name = *value == "1" ? on : off;
        if (name) names.push_back(name);
    }
    const std::string lod_value = Setting(settings, "model_lod").value_or("0");
    const bool lod_migrated = std::atoi(Setting(settings, "settings_rev").value_or("0").c_str()) >= 2;
    if (const auto lod = kModelLod.find(lod_value); lod != kModelLod.end() && (lod_value != "-2" || lod_migrated))
        names.push_back(lod->second);
    return names;
}

nlohmann::json ReadConfig(const fs::path& config) {
    std::error_code error;
    if (config.empty() || !fs::is_regular_file(config, error)) return nlohmann::json::object();
    return nlohmann::json::parse(ReadText(config));
}

bool BreaksOnline(const Writes& writes) {
    constexpr std::uint64_t start = 0x1fb9190, end = 0x1fb91e3;
    if (Env("BB_ONLINE", "") != "1" || Env("BB_REGION_PATCH_ONLINE", "") == "keep") return false;
    return std::any_of(writes.begin(), writes.end(),
                       [](const Write& w) { return w.first < end && start < w.first + w.second.size(); });
}

void SkipForOnline(const std::string& key) {
    Log("Patches: skipped %s while online is on: it moves the game to a region with no Bloodborne server (Play "
        "online would fail); it applies again with online off",
        key.c_str());
}

// A patch whose sites differ from the standard 1.09 is left out, never written over the other
// code. Reports of the FPS preset left out "at 8 of its 180 spots (first: image offset 0x203487e)"
// come from an eboot.bin with its own SprjFlipper::Update pacer changes (ours matches all 180):
// the player needs an unmodified dump; not worked around here.
std::vector<std::string> CheckedPatches(const PatchFile& xml, const std::vector<std::string>& names,
                                        const std::string& app_version, const Segments& segments, const Bytes& elf,
                                        const std::vector<std::string>& group) {
    nlohmann::json table;
    try {
        table = nlohmann::json::parse(ReadText(xml.FilePath().parent_path() / "Bloodborne-1.09-sites.json"));
    } catch (const std::exception&) {
        return names;
    }
    std::map<std::string, std::vector<std::uint64_t>> bad;
    std::vector<std::string> bad_order;
    for (const std::string& name : names) {
        if (!table.contains(name)) continue;
        const Writes writes = xml.Compile({name}, app_version, segments);
        const auto& expected = table.at(name);
        std::vector<std::uint64_t> diff;
        if (expected.size() != writes.size()) {
            for (const auto& w : writes) diff.push_back(w.first);
        } else {
            for (std::size_t i = 0; i < writes.size(); ++i) {
                const auto original = OriginalBytes(elf, writes[i].first, writes[i].second.size());
                const std::uint32_t crc = original ? Crc32(original->data(), original->size()) : Crc32(nullptr, 0);
                if (crc != expected[i].get<std::uint32_t>()) diff.push_back(writes[i].first);
            }
        }
        if (!diff.empty() && !bad.count(name)) bad_order.push_back(name);
        if (!diff.empty()) bad[name] = diff;
    }
    if (std::any_of(group.begin(), group.end(), [&](const std::string& n) { return bad.count(n); }))
        for (const std::string& name : group)
            if (std::find(names.begin(), names.end(), name) != names.end() && !bad.count(name)) {
                bad[name] = {};
                bad_order.push_back(name);
            }
    for (const std::string& name : bad_order) {
        const auto& diff = bad[name];
        const std::string where =
            !diff.empty() ? "at " + std::to_string(diff.size()) + " of its " + std::to_string(table.at(name).size()) +
                                " spots (first: image offset " + Hex(diff[0]) + ")"
                          : "with the FPS patch above";
        Log("Patches: \"%s\" left out: this game executable is not the standard 1.09 %s", name.c_str(), where.c_str());
    }
    std::vector<std::string> out;
    for (const std::string& name : names)
        if (!bad.count(name)) out.push_back(name);
    return out;
}

// False (with a message) when a line of patch `name` carries Original="hex" (the 1.09 bytes it
// replaces, as the Party: patches do) and the executable holds something else there.
bool OriginalsMatch(const PatchFile& xml, const std::string& name, const std::string& app_version, const Bytes& elf) {
    for (const XmlElement* meta : xml.Root().Iter("Metadata")) {
        if (meta->Get("Name") != name || meta->Get("AppVer") != app_version) continue;
        for (const XmlElement* line : meta->Iter("Line")) {
            const auto original = line->Get("Original");
            if (!original || original->empty()) continue;
            std::string hex;
            for (char c : *original)
                if (c != ' ') hex += c;
            const Bytes want = FromHex(hex);
            const std::string address = line->Get("Address", "");
            const auto value = ParseInt(address);
            const auto have = value ? OriginalBytes(elf, std::uint64_t(*value) - kBase, want.size()) : std::nullopt;
            if (want.size() != Encode(*line).size() || have != want) {
                Log("Patches: \"%s\" left out: %s holds %s, not %s (another eboot?)", name.c_str(), address.c_str(),
                    have ? ToHex(have->data(), have->size()).c_str() : "nothing", ToHex(want.data(), want.size()).c_str());
                return false;
            }
        }
    }
    return true;
}

bool SameAppVersion(const std::optional<std::string>& value, const std::string& app_version) {
    if (!value) return false;
    const auto parse = [](const std::string& text) -> std::optional<std::vector<int>> {
        std::vector<int> parts;
        for (const std::string& p : Split(Trim(text), '.')) {
            const auto v = ParseInt(p);
            if (!v && Trim(p).find_first_not_of('0') == std::string::npos && !Trim(p).empty()) {
                parts.push_back(0);
                continue;
            }
            if (!v) {
                const std::string t = Trim(p);
                if (t.empty() || t.find_first_not_of("0123456789") != std::string::npos) return std::nullopt;
                parts.push_back(std::stoi(t));
                continue;
            }
            parts.push_back(int(*v));
        }
        return parts;
    };
    const auto a = parse(*value), b = parse(app_version);
    return a && b && *a == *b;
}

struct External {
    std::string key;
    const XmlElement* meta;
};

void ExternalPatches(const fs::path& directory, const std::string& app_version, const fs::path& builtin,
                     std::vector<std::unique_ptr<PatchFile>>& files, std::vector<External>& found) {
    std::error_code error;
    if (!fs::is_directory(directory, error)) return;
    std::vector<fs::path> paths;
    for (const auto& entry : fs::directory_iterator(directory, error))
        if (entry.is_regular_file(error) && Lower(Utf8(entry.path().extension())) == ".xml") paths.push_back(entry.path());
    std::sort(paths.begin(), paths.end(), [](const fs::path& a, const fs::path& b) {
        return Lower(Utf8(a.filename())) < Lower(Utf8(b.filename()));
    });
    const std::string builtin_name = Lower(Utf8(builtin.filename()));
    for (const fs::path& path : paths) {
        if (fs::equivalent(path, builtin, error) || Lower(Utf8(path.filename())) == builtin_name) continue;
        std::unique_ptr<PatchFile> file;
        try {
            file = std::make_unique<PatchFile>(path);
        } catch (const Error& e) {
            Log("Patches: %s: %s", Utf8(path.filename()).c_str(), e.what());
            continue;
        }
        std::set<std::string> ids;
        for (const XmlElement* id : file->Root().Iter("ID"))
            if (!id->text.empty()) ids.insert(Trim(id->text));
        if (!ids.empty() && std::none_of(ids.begin(), ids.end(), [](const std::string& i) { return kBloodborneIds.count(i); }))
            continue;
        for (const XmlElement* meta : file->Root().Iter("Metadata"))
            if (SameAppVersion(meta->Get("AppVer"), app_version) && meta->Get("AppElf", "eboot.bin") == "eboot.bin")
                found.push_back({Utf8(path.filename()) + "/" + meta->Get("Name", "None"), meta});
        files.push_back(std::move(file));
    }
}

Writes CompileExternal(const std::vector<External>& selected, const Segments& segments,
                       const std::optional<std::pair<std::set<std::uint64_t>, Size>>& resolution,
                       std::vector<PartyPatch>* applied = nullptr) {
    Writes writes;
    for (const External& patch : selected) {
        // The party's FROM API runs over the game's HTTP calls.
        if (PartyEnabled() && patch.meta->Get("Name") == kDisableHttp) {
            Log("Patches: %s disabled in party mode", patch.key.c_str());
            continue;
        }
        Writes ours;
        try {
            for (const XmlElement* line : patch.meta->Iter("Line")) {
                const std::string address = line->Get("Address", "");
                const auto value = ParseInt(address);
                if (!value) throw Error("invalid literal for int() with base 0: '" + address + "'");
                const std::uint64_t offset = std::uint64_t(*value) - kBase;
                Bytes data = Encode(*line);
                if (!segments.Contains(offset, data.size())) throw Error("address " + address + " is outside the eboot");
                ours.emplace_back(offset, std::move(data));
            }
        } catch (const Error& error) {
            Log("Patches: skipped %s: %s", patch.key.c_str(), error.what());
            continue;
        }
        if (BreaksOnline(ours)) {
            SkipForOnline(patch.key);
            continue;
        }
        if (resolution && Env("BB_RESOLUTION_PATCH", "") != "keep" &&
            std::any_of(ours.begin(), ours.end(), [&](const Write& w) {
                for (std::size_t i = 0; i < w.second.size(); ++i)
                    if (resolution->first.count(w.first + i)) return true;
                return false;
            })) {
            Log("Patches: skipped %s: it sets the game's resolution and UI layout, which the output resolution (%dx%d) "
                "already does; it applies again with a 1920x1080 output",
                patch.key.c_str(), resolution->second.w, resolution->second.h);
            continue;
        }
        writes.insert(writes.end(), ours.begin(), ours.end());
        if (applied) applied->push_back({patch.meta->Get("Name", "None") + " (external)", PartyMark(patch.meta), ours});
        Log("Patches: external %s (%zu writes)", patch.key.c_str(), ours.size());
    }
    return writes;
}

Writes ResolutionWrites(const PatchFile& xml, Size size, const std::string& app_version, const Segments& segments, Size ui) {
    const Writes writes = xml.Compile({kResolutionTemplate}, app_version, segments);
    const std::map<std::uint64_t, std::tuple<std::uint8_t, std::uint32_t, std::uint32_t>> replacements{
        {0x02196A6B - kBase, {0xB8, 0x500, std::uint32_t(size.w)}},
        {0x02196A7A - kBase, {0xB8, 0x2D0, std::uint32_t(size.h)}},
        {0x02358554 - kBase, {0xB8, 0x500, std::uint32_t(ui.w)}},
        {0x0235855D - kBase, {0xB9, 0x2D0, std::uint32_t(ui.h)}}};
    Writes out;
    std::set<std::uint64_t> seen;
    for (const auto& [offset, data] : writes) {
        const auto it = replacements.find(offset);
        if (it == replacements.end()) {
            out.emplace_back(offset, data);
            continue;
        }
        const auto [opcode, old, value] = it->second;
        const Bytes expected{opcode, std::uint8_t(old), std::uint8_t(old >> 8), std::uint8_t(old >> 16)};
        if (data != expected || seen.count(offset))
            throw Error("unexpected resolution patch at " + Hex(offset + kBase));
        out.emplace_back(offset, Bytes{opcode, std::uint8_t(value), std::uint8_t(value >> 8), std::uint8_t(value >> 16)});
        seen.insert(offset);
    }
    if (seen.size() != replacements.size()) throw Error("resolution patch is missing scene/UI viewport instructions");
    return out;
}

}

std::optional<Size> ParseSize(std::string_view text) {
    const auto parts = Split(Lower(std::string(text)), 'x');
    if (parts.size() != 2) return std::nullopt;
    int values[2];
    for (int i = 0; i < 2; ++i) {
        const std::string t = Trim(parts[std::size_t(i)]);
        if (t.empty() || t.size() > 9 || t.find_first_not_of("0123456789") != std::string::npos) return std::nullopt;
        values[i] = std::stoi(t);
    }
    return Size{values[0], values[1]};
}

std::optional<std::pair<Size, Size>> ScaledSizes(const std::map<std::string, std::string>& settings) {
    const Size out = OutputSize(settings);
    if (out == kOutput || Setting(settings, "upscaler") == "taa") return std::nullopt;
    double scale = 1.0;
    if (Setting(settings, "upscaler").value_or("fsr3") != "off") scale = PresetScale(settings);
    scale = std::max(1.0, std::min({scale, out.w / 640.0, out.h / 360.0}));
    Size render{std::max(4, Round(out.w / scale / 4) * 4), std::max(4, Round(out.h / scale / 4) * 4)};
    if (render == kOutput) render = {1916, 1076};
    return std::pair{render, out};
}

PatchResult CompilePatches(const PatchRequest& request) {
    const std::string app_version = "01.09";
    const auto settings = ReadSettings(request.settings);
    const PatchFile xml(request.xml);
    const auto& presets = FpsPresets();
    const std::map<std::string, int> scaled_fps{{"120", 120}, {"144", 144}};
    const auto preset_it = presets.find(request.fps);
    if (preset_it == presets.end() && !scaled_fps.count(request.fps)) throw Error("invalid FPS preset " + request.fps);
    const std::vector<std::string> listed =
        preset_it != presets.end() ? preset_it->second : std::vector<std::string>{kScaledBase, kSprint};
    const Bytes elf = ReadFile(request.out / "eboot.elf");
    const Segments segments = EbootSegments(elf);
    // Live FPS needs the engine (its clock hooks the step block the base leaves) and a standard 1.09
    // executable at every one of the base's sites; else the usual frame rate below, Live FPS off.
    bool live = false;
    if (!listed.empty() && LiveFpsWanted(settings, request.fps)) {
        bool fits = false;
        try {
            fits = !Env("BB_ENGINE_IMAGE_SHA256", "").empty() &&
                   !CheckedPatches(xml, {kLiveBase}, app_version, segments, elf, {}).empty() &&
                   OriginalsMatch(xml, kLiveBase, app_version, elf);
        } catch (const Error&) {
            fits = false;
        }
        if (fits) {
            live = true;
            Log("Patches: Live FPS clock on (the \"%s\" base; the native frame rate and the FPS++ patches are off; "
                "live_fps=0 in bbport.ini or BB_LIVE_FPS=0 turns it off)", kLiveBase);
        } else {
            Log("Patches: Live FPS is on but \"%s\" does not fit this start (engine off or another executable): "
                "the usual %s FPS frame rate", kLiveBase, request.fps.c_str());
        }
    }
    if (live) SetEnv("BB_LIVE_FPS_ACTIVE", "1");
    else UnsetEnv("BB_LIVE_FPS_ACTIVE");
    const bool engine_rate = !live && !listed.empty() && Env("LANTERN_FRAMERATE", "1") != "0" &&
                             !Env("BB_ENGINE_IMAGE_SHA256", "").empty();
    if (engine_rate) {
        SetEnv("LANTERN_FRAMERATE_FROM_ENGINE", "1");
        Log("Patches: %s FPS from the engine's native frame rate (no frame-rate patches)", request.fps.c_str());
    } else {
        UnsetEnv("LANTERN_FRAMERATE_FROM_ENGINE");
    }
    const std::vector<std::string> preset =
        live ? std::vector<std::string>{kLiveBase} : engine_rate ? std::vector<std::string>{} : listed;
    std::vector<std::string> names = preset;
    const auto has = [&](const std::string& n) { return std::find(names.begin(), names.end(), n) != names.end(); };
    for (const std::string& n : Split(request.extra, ';'))
        if (!Trim(n).empty()) names.push_back(Trim(n));
    for (const std::string& n : EffectPatches(settings))
        if (!has(n)) names.push_back(n);
    if (Env("BB_INTEL_TONEMAP_FIX", "") == "1" && !has(kIntelTonemap)) names.push_back(kIntelTonemap);
    if (Env("BB_SFX_WORKAROUND", "") == "1" && !has(kSfxWorkaround)) names.push_back(kSfxWorkaround);
    if (PartyEnabled()) {
        // Party mode boots online through the party's own network layer, with the seamless patches.
        names.erase(std::remove_if(names.begin(), names.end(),
                                   [](const std::string& n) { return n == kDisableHttp || n == kSkipNetworkChoice; }),
                    names.end());
        // The debug camera and menu patches count in the party patch hash (party.cpp kCosmetic): in co-op
        // every player needs the same setting, and a join with a different one is refused naming them.
        for (const char* debug : {"Restore Debug Camera", "Restore Debug Menu (READ NOTES)"})
            if (std::find(names.begin(), names.end(), debug) != names.end())
                Log("Patches: \"%s\" on in co-op: every player in the party needs it on too", debug);
        std::vector<std::string> party = PartyPatchNames();
        party.push_back(kSkipNetworkChoiceOnline);
        for (const std::string& n : party)
            if (!has(n)) names.push_back(n);
    }

    if (has("Restore Debug Camera") && has("Enemy Control"))
        throw Error("Restore Debug Camera conflicts with Enemy Control; enable only one");
    if (has("Restore Debug Menu (READ NOTES)")) {
        const fs::path font = request.game / "dvdroot_ps4" / "font";
        std::string missing;
        std::error_code error;
        for (const char* n : {"DbgFont14h.ccm", "DbgFont14h.tpf"})
            if (!fs::is_regular_file(font / n, error) || fs::file_size(font / n, error) == 0)
                missing += (missing.empty() ? "" : ", ") + std::string(n);
        const bool unpacked = fs::is_directory(font / "DbgFont14h-tpf-dcx", error) ||
                              fs::is_directory(font / "DbgFont14h-tpf", error);
        if (!missing.empty())
            throw Error("Debug menu needs the font files " + missing +
                        " in dvdroot_ps4\\font, in the game folder or in an enabled mod (Mods page)." +
                        (unpacked ? std::string(" The installed mod has the font unpacked (a DbgFont14h-tpf-dcx "
                                                "folder): repack it with WitchyBND, or use the packed files")
                                  : std::string()) +
                        ". The fonts: https://www.nexusmods.com/bloodborne/mods/253; or turn the debug menu off "
                        "(debug_menu in bbport.ini)");
    }

    if (live) {
        const auto conflict = [](const std::string& n) { return kLiveConflicts.count(n) > 0; };
        for (const std::string& n : names)
            if (conflict(n)) Log("Patches: \"%s\" left out: Live FPS writes the same frame timers", n.c_str());
        names.erase(std::remove_if(names.begin(), names.end(), conflict), names.end());
    }
    names = CheckedPatches(xml, names, app_version, segments, elf, preset);
    // The 120/144 preset's 90 FPS++ can be refused (an executable whose frame pacer differs from 1.09's).
    // 60 FPS++ is the next best: the game at 60, and frame generation still shows up to 120. It goes
    // through the same site check; without it the game stays at the native 30.
    std::string fps_key = request.fps;
    if (!live && scaled_fps.count(fps_key) && !has(kScaledBase)) {
        if (!has("60 FPS++")) names.push_back("60 FPS++");
        names = CheckedPatches(xml, names, app_version, segments, elf, {"60 FPS++"});
        if (has("60 FPS++")) {
            fps_key = "60";
            Log("Patches: %s FPS: 90 FPS++ left out, so 60 FPS++ is used: the game at 60, frame generation shows up to %s",
                request.fps.c_str(), request.fps.c_str());
        }
    }
    const bool fell_back = fps_key != request.fps;
    const std::string lead =
        live ? std::string() : fell_back ? std::string("60 FPS++") : preset.empty() ? std::string() : preset[0];
    {
        std::vector<std::string> kept;
        for (const std::string& n : names) {
            if (BreaksOnline(xml.Compile({n}, app_version, segments))) {
                SkipForOnline(n);
                continue;
            }
            kept.push_back(n);
        }
        names = kept;
    }
    names.erase(std::remove_if(names.begin(), names.end(),
                               [&](const std::string& n) { return !OriginalsMatch(xml, n, app_version, elf); }),
                names.end());
    Writes writes = xml.Compile(names, app_version, segments);
    // What the party host compares (party_patch_hash.txt): each patch's own writes, before the
    // frame-rate scaling below changes them.
    std::vector<PartyPatch> party_patches;
    for (const std::string& n : names)
        party_patches.push_back({n, PartyMark(xml.Meta(n, app_version)), xml.Compile({n}, app_version, segments)});
    if (scaled_fps.count(fps_key) && has(kScaledBase)) {
        writes = RateScaled(writes, scaled_fps.at(fps_key));
        Log("Patches: %s FPS: %s with its frame-rate values for %s", fps_key.c_str(), kScaledBase, fps_key.c_str());
    }
    if (!lead.empty() && has(lead)) {
        std::optional<int> fps;
        if (fps_key == "60") fps = 60;
        else if (fps_key == "90") fps = 90;
        else if (scaled_fps.count(fps_key)) fps = scaled_fps.at(fps_key);
        const std::string tuning = Lower(Env("BB_CAMERA_TUNING", Setting(settings, "camera_tuning").value_or("original")));
        writes = CorrectFrameRate(writes, fps, elf, tuning != "fps++");
        if (fps) Log("Patches: follow camera %s", tuning != "fps++" ? "as the game has it, its eases converted from 30 FPS"
                                                                   : "with the FPS++ retune (camera_tuning=fps++)");
    }
    if (live) {
        // The hkp world's expected shortest step stays the game's 1/30 under Live FPS (physics_hints.h).
        const std::uint64_t at = physicshints::kExpectedStepAt - kBase;
        const auto listed = std::find_if(writes.begin(), writes.end(), [&](const Write& w) {
            return w.first == at && w.second.size() == physicshints::kListed.size();
        });
        const std::optional<Bytes> original = OriginalBytes(elf, at, physicshints::kListed.size());
        const physicshints::Plan plan = physicshints::Decide(
            Env("BB_PHYSICS_HINTS", "") == "0", listed == writes.end() ? nullptr : listed->second.data(),
            original ? original->data() : nullptr);
        if (plan == physicshints::Plan::Keep) {
            writes.erase(listed);
            Log("Patches: physics hint: the world's expected shortest step stays the game's 1/30 under Live FPS "
                "(BB_PHYSICS_HINTS=0 writes 1/60)");
        } else if (plan == physicshints::Plan::Differs) {
            Log("Patches: physics hint left as the list has it: this executable differs there");
        }
    }
    if (Env("BB_DLC", "") == "1") OldHuntersEdition(elf, writes);
    BrazilianPortuguese(elf, writes);
    if (Env("BB_RENDER_POOLS", "") == "0") {
        Log("Patches: render pools at the game's 256 KiB (BB_RENDER_POOLS=0)");
    } else {
        const Bytes code = FromHex("ba00000400");
        const std::uint64_t sites[] = {0x2195c09, 0x2195c46};
        if (std::all_of(std::begin(sites), std::end(sites),
                        [&](std::uint64_t s) { return OriginalBytes(elf, s, code.size()) == code; })) {
            for (std::uint64_t s : sites) writes.emplace_back(s + 1, Le<std::uint32_t>(0x100000));
            Log("Patches: render pools 1024 KiB each (the game's 256)");
        } else {
            Log("Patches: render pools left at the game's size: this executable differs there");
        }
    }
    FrameTimeCode(elf, segments, settings, writes, names, live);
    const std::optional<Size> size = request.render_res.empty() ? std::nullopt : RenderSize(settings, request.render_res);
    Size out = OutputSize(settings);
    if (!request.output_res.empty()) {
        const auto parsed = ParseSize(request.output_res);
        if (!parsed) throw Error("invalid output resolution " + request.output_res);
        out = *parsed;
    }
    const Size ui = size ? UiSize(settings, out) : kOutput;
    if (size) {
        const Writes resolution = ResolutionWrites(xml, *size, app_version, segments, ui);
        writes.insert(writes.end(), resolution.begin(), resolution.end());
        Log("Patches: scene %dx%d; UI %dx%d", size->w, size->h, ui.w, ui.h);
    }
    bool enlarge_wanted = false;
    {
        const bool large_scene = size && std::int64_t(size->w) * size->h > std::int64_t(kOutput.w) * kOutput.h;
        // The UI's render targets come from the same heap: a 720p scene with a 2560x1440 UI ran it
        // out in the Forbidden Woods (a texture the game then used as null, guest +0xebc0cb).
        const bool large_ui = std::int64_t(ui.w) * ui.h > std::int64_t(kOutput.w) * kOutput.h;
        // Enabled mods that replace map, character, parts or object models or textures (mods.cpp sets BB_MOD_MODELS
        // to their count): with the PS4's heaps large map mods lost walls and floors. BB_MOD_MODEL_HEAPS=0: not a
        // reason.
        const bool mod_models = Env("BB_MOD_MODEL_HEAPS", "") != "0" &&
                                std::strtoull(Env("BB_MOD_MODELS", "0").c_str(), nullptr, 10) > 0;
        // The player's own choices enlarge the heaps even past a small BB_DMEM_MB or commit limit (as before); mod
        // models alone do not: a PC short of memory keeps the PS4 heaps it started with until now.
        const bool chosen = large_scene || large_ui ||
                            std::find(names.begin(), names.end(), "Model LOD -2 (Highest)") != names.end() ||
                            std::find(names.begin(), names.end(), "Enable Screen Space Reflections (READ NOTE)") != names.end();
        const bool needs = chosen || mod_models;
        const std::uint64_t commit = CommitLimitMb();
        const auto dmem = Env("BB_DMEM_MB");
        std::string keep;
        if (Env("BB_GAME_HEAPS", "") == "0")
            keep = "BB_GAME_HEAPS=0";
        else if (!needs && Env("BB_GAME_HEAPS", "") != "1")
            keep = "a 1080p or smaller scene and UI without highest model detail, screen space reflections or mod "
                   "models fit them; BB_GAME_HEAPS=1 enlarges them";
        else if (dmem && std::strtoull(dmem->c_str(), nullptr, 10) < 9152)
            keep = "BB_DMEM_MB=" + *dmem;
        else if (commit && commit < 16384)
            keep = "commit limit " + std::to_string(commit) + " MiB, RAM plus page file, under 16 GiB";
        bool refused = false;
        if (keep.empty()) {
            if (const unsigned long error = PoolRefused(9152)) {
                keep = "Windows refused the 9152 MiB memory pool they need, error " + std::to_string(error) +
                       "; more page file or free RAM lets them grow";
                refused = true;
            }
        }
        if (!keep.empty() && (!chosen || refused || Env("BB_GAME_HEAPS", "") == "0")) {
            Log("Patches: the game's graphics heaps at their PS4 size (%s)", keep.c_str());
        } else {
            enlarge_wanted = true;  // written after the external patches (HeapWrites), unless one sizes them
        }
    }
    // MAIN holds the loaded maps' resources (map object and character archives). A randomized world
    // (BB_RANDO=1, mods.cpp) can put far more distinct models in a map than the game ships. After two
    // such maps in a row, the next map's load stopped at a 34 MB map object archive: its header read,
    // its body never, every loader thread idle, frames still running. With MAIN larger it loads.
    // Mods that replace or add game files (larger character, animation, parts and effect archives) fill
    // it as well: with Nocturne a chalice dungeon load got a null block from MAIN (the caller at guest
    // +0x1e0e82a does not check it) and wrote to address 0 at +0x518c6d (NW-cdb2308, NW-2c221ea).
    // Only for a randomized world or game-file mods, so every other start keeps the game's memory and
    // commit. Its direct memory comes from the 5056 MiB
    // pool, which the game's heaps fill: the larger MAIN needs the 9152 MiB pool (main.cpp).
    // BB_MAIN_HEAP=0 keeps the PS4's 524 MiB.
    bool main_heap = false;
    const bool rando = Env("BB_RANDO", "") == "1";
    if (rando || request.game_mods) {
        const auto dmem = Env("BB_DMEM_MB");
        if (Env("BB_MAIN_HEAP", "") == "0") {
            Log("Patches: the game's MAIN heap at its PS4 size (BB_MAIN_HEAP=0)");
        } else if (dmem && std::strtoull(dmem->c_str(), nullptr, 10) < 9152) {
            Log("Patches: the game's MAIN heap at its PS4 size (BB_DMEM_MB=%s)", dmem->c_str());
        } else if (!dmem && PoolRefused(9152)) {
            Log("Patches: the game's MAIN heap at its PS4 size: Windows refused the 9152 MiB memory pool it needs");
        } else if (OriginalBytes(elf, kMainHeap, 8) == Le<std::uint64_t>(kMainHeapPs4)) {
            writes.emplace_back(kMainHeap, Le<std::uint64_t>(kMainHeapGrown));
            main_heap = true;
            Log("Patches: the game's MAIN heap %llu MiB for %s (the PS4's 524)",
                static_cast<unsigned long long>(kMainHeapGrown >> 20),
                rando ? "the randomized world" : "mods that replace game files");
        } else {
            Log("Patches: the game's MAIN heap left at its size: this executable differs there");
        }
    }
    if (!request.patches_dir.empty()) {
        std::optional<std::pair<std::set<std::uint64_t>, Size>> resolution;
        if (!(out == kOutput)) {
            std::set<std::uint64_t> footprint;
            for (const auto& [offset, data] : xml.Compile({kResolutionTemplate}, app_version, segments))
                for (std::size_t i = 0; i < data.size(); ++i) footprint.insert(offset + i);
            resolution = std::pair{std::move(footprint), out};
        }
        std::vector<std::unique_ptr<PatchFile>> files;
        std::vector<External> found;
        ExternalPatches(request.patches_dir, app_version, request.xml, files, found);
        nlohmann::json config = nlohmann::json::object();
        try {
            config = ReadConfig(request.patches_config);
        } catch (const std::exception& error) {
            throw Error(std::string("patches.json: ") + error.what());
        }
        std::set<std::string> enabled, disabled;
        for (const char* k : {"enabled", "disabled"})
            if (config.contains(k))
                for (const auto& v : config.at(k))
                    if (v.is_string()) (std::string(k) == "enabled" ? enabled : disabled).insert(v.get<std::string>());
        std::vector<External> chosen;
        for (const External& e : found)
            if (enabled.count(e.key) || (!disabled.count(e.key) && Lower(e.meta->Get("isEnabled", "false")) == "true")) {
                if (live && LiveExternalConflict(e.meta->Get("Name", ""))) {
                    Log("Patches: external \"%s\" left out: Live FPS writes the same frame timers",
                        e.meta->Get("Name", "").c_str());
                    continue;
                }
                chosen.push_back(e);
            }
        const Writes external = CompileExternal(chosen, segments, resolution, &party_patches);
        writes.insert(writes.end(), external.begin(), external.end());
    }
    Writes party_writes;
    for (const PartyPatch& p : party_patches)
        if (p.name.rfind("Party: ", 0) == 0) party_writes.insert(party_writes.end(), p.writes.begin(), p.writes.end());
    if (!party_writes.empty()) {
        for (const PartyPatch& p : party_patches) {
            if (p.name.rfind("Party: ", 0) == 0 || !partywins::Overlaps(party_writes, p.writes)) continue;
            // Name only the party patches it overlaps (60 FPS++ (Deltatime) meets just Party: Fast rejoin's
            // 30 s peer reservation immediates, not every party patch).
            std::string overlapped;
            for (const PartyPatch& q : party_patches)
                if (q.name.rfind("Party: ", 0) == 0 && partywins::Overlaps(q.writes, p.writes))
                    overlapped += (overlapped.empty() ? "" : ", ") + q.name;
            Log("Patches: \"%s\" writes bytes of %s: the party patch wins on those bytes", p.name.c_str(),
                overlapped.c_str());
        }
        writes = partywins::PartyWins(writes, party_writes);
    }
    if (Env("BB_OTHER_EDITION", "") == "1") {
        writes.clear();
        names.clear();
        party_patches.clear();
        Log("Patches: none: this edition's executable is not the one they were made for (CUSA03173 1.09)");
    }
    PatchResult result;
    result.ui = Env("BB_OTHER_EDITION", "") == "1" ? kOutput : ui;
    result.main_heap = main_heap && Env("BB_OTHER_EDITION", "") != "1";
    // A patch (the XML's "Increased Graphics Heap Sizes" or an external one) that writes the heap table owns it.
    const bool table_written_by_patch = std::any_of(writes.begin(), writes.end(), [&](const Write& w) {
        return w.first < game_heaps::kHeapTable + game_heaps::kHeapTableBytes &&
               w.first + w.second.size() > game_heaps::kHeapTable;
    });
    result.heap_patch = table_written_by_patch;
    // The light grid's tile from the scene size (light_grid.h). Off unless BB_LIGHT_GRID asks for it: no light is
    // dropped and nothing else reads the tile, but that the picture is the same is not yet checked in the game.
    // A patch that writes the tile (the XML's "Light Grid" entries or an external one) owns it.
    if (Env("BB_OTHER_EDITION", "") != "1") {
        const std::string asked = Env("BB_LIGHT_GRID", "");
        const std::optional<unsigned> a_side = lightgrid::TilesASide(asked);
        const bool tile_written_by_patch = std::any_of(writes.begin(), writes.end(), [&](const Write& w) {
            return w.first < lightgrid::kSitesEnd && w.first + w.second.size() > lightgrid::kTileWidth;
        });
        const Size scene = size ? *size : kOutput;
        if (!a_side) {
            if (!asked.empty() && asked != "0")
                Log("Patches: light grid as the game has it: BB_LIGHT_GRID=%s is not 1 or a count of tiles a side", asked.c_str());
            else
                Log("Patches: light grid as the game has it, 128x128 tiles (BB_LIGHT_GRID=1 sizes the tiles to a "
                    "quarter of the scene: fewer light draws)");
        } else if (tile_written_by_patch) {
            Log("Patches: light grid left to the patch that sets its tile (BB_LIGHT_GRID=%s not applied)", asked.c_str());
        } else if (OriginalBytes(elf, lightgrid::kTileWidth, 10) != FromHex(lightgrid::kWidthCode) ||
                   OriginalBytes(elf, lightgrid::kTileHeight, 10) != FromHex(lightgrid::kHeightCode)) {
            Log("Patches: light grid left at the game's tiles: this executable differs there");
        } else {
            const lightgrid::Tile tile = lightgrid::TileFor(scene.w, scene.h, *a_side);
            writes.emplace_back(lightgrid::kTileWidth + 6, Le<std::uint32_t>(tile.w));
            writes.emplace_back(lightgrid::kTileHeight + 6, Le<std::uint32_t>(tile.h));
            Log("Patches: light grid tiles %ux%u for the %dx%d scene, %u x %u of them (the game's 128x128: %u x %u; "
                "BB_LIGHT_GRID=0 off)",
                tile.w, tile.h, scene.w, scene.h, lightgrid::TilesAcross(std::uint32_t(scene.w), tile.w),
                lightgrid::TilesAcross(std::uint32_t(scene.h), tile.h),
                lightgrid::TilesAcross(std::uint32_t(scene.w), lightgrid::kGameTile),
                lightgrid::TilesAcross(std::uint32_t(scene.h), lightgrid::kGameTile));
        }
    }
    if (Env("BB_OTHER_EDITION", "") != "1") {
        std::uint64_t gx_region_extra = 0;
        const std::string value = Env("BB_GX_REGION_MB", "");
        unsigned mib = kGxRegionDefault;
        if (!value.empty() && std::all_of(value.begin(), value.end(), [](char c) { return c >= '0' && c <= '9'; }))
            mib = unsigned(std::min<unsigned long long>(std::strtoull(value.c_str(), nullptr, 10), 100000));
        const Bytes code = Concat({FromHex("c78388000000"), Le<std::uint32_t>(0x8000000)});
        if (mib <= kGxRegionGame) {
            Log("Patches: the GX range allocator at the game's %u MiB (BB_GX_REGION_MB)", kGxRegionGame);
        } else if (OriginalBytes(elf, kGxRegion, code.size()) != code || (!table_written_by_patch && !HeapsArePs4(elf))) {
            Log("Patches: the GX range allocator left at the game's size: this executable differs there");
        } else {
            mib = std::min(mib, kGxRegionMax);
            writes.emplace_back(kGxRegion + 6, Le<std::uint32_t>((mib - kGxRegionGame + 128) << 20));
            Log("Patches: the GX range allocator %u MiB (the game's %u)", mib, kGxRegionGame);
            gx_region_extra = std::uint64_t(mib - kGxRegionGame) * game_heaps::kMiB;
        }
        // The sun shadow atlas (graphics_shadow_resolution, drawn by the engine's InstallDirectionalShadowResolution)
        // comes from the first graphics heap: 4096 needs 60 MiB more, 8192 252 MiB, or the shadow is not drawn.
        // BB_SUN_SHADOW_HEAP=0 sizes the heaps for the game's own atlas.
        const std::string chosen = Setting(settings, "graphics_shadow_resolution").value_or("0");
        const int sun = Env("BB_SUN_SHADOW_HEAP", "") == "0"
                            ? game_heaps::kSunShadowGame
                            : game_heaps::SunShadowQuality(std::strtol(chosen.c_str(), nullptr, 10));
        const game_heaps::Decision heaps = DecideHeaps({.table_is_ps4 = HeapsArePs4(elf),
                                                        .table_written_by_patch = table_written_by_patch,
                                                        .enlarge_wanted = enlarge_wanted,
                                                        .gx_region_extra = gx_region_extra,
                                                        .sun_quality = sun});
        result.heap_patch = heaps.heap_patch;
        const Writes heap_writes = HeapWrites(heaps, sun, gx_region_extra);
        writes.insert(writes.end(), heap_writes.begin(), heap_writes.end());
    }
    Bytes blob;
    Append(blob, "BBPATCH2", 8);
    Append<std::uint64_t>(blob, kBase);
    Append<std::uint64_t>(blob, writes.size());
    for (const auto& [offset, data] : writes) {
        Append<std::uint64_t>(blob, offset);
        Append<std::uint64_t>(blob, data.size());
        Append(blob, data.data(), data.size());
    }
    WriteFile(request.out / "patches.bin", blob);
    WritePartyPatchFile(request.out, party_patches);
    Log("Patches: FPS preset %s; %zu writes from %s", request.fps.c_str(), writes.size(),
        names.empty() ? "none" : Repr(names).c_str());
    return result;
}

}
