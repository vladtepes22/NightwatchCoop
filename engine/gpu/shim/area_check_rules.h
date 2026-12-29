// SPDX-License-Identifier: GPL-3.0-or-later
// The area check (area_check.h): the pure rules. Header only, no game dependency (tests/test_area_check.cpp).
//
// A hands-off GPU benchmark: the same places, the same standpoints and facings on every run, nobody at the pad.
// The places are bbhost's area check's (github.com/droogie/bbhost, tools/area_check.py, GPL-3.0: the lamps,
// standpoints and fog-wall positions are game data it measured; no code is taken), so the two engines can be
// measured at the same views. Each place: the lamp travel (ReturnPointParam row), then the player put at the
// view (a fog wall's: 1 m behind the wall facing in; or a standpoint), the enemies within 40 m switched off (not drawn, no AI), the camera
// reset behind the player, a settle (streaming, first compiles: SettleRule), then the measured window. A window counts only
// when the player stayed at the view (3 m across, 5 m up or down) with no loading screen in it.
//
//   BB_AREA_CHECK = all | <place>+<place>... , then ",key=value" items: settle=S (15), window=S (20),
//                   passes=N (1: the whole list N times in one session), quiet=S (0): 0 waits the whole
//                   settle; else it ends once everything has been quiet for S seconds, settle= at the latest. For
//                   warm-up runs: one-off slow frames about 10 s after an arrival then fall into the window, which
//                   lowers its 1% and 0.1% lows
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <string>
#include <vector>

namespace coop::areacheck {

struct Place {
    const char* id;
    const char* name;
    std::uint32_t return_point;    ///< ReturnPointParam row the lamp travel takes; 0: no travel (the save's spot)
    bool dlc;                      ///< needs The Old Hunters
    bool has_view;                 ///< false: stay where the travel puts the player
    bool fog;                      ///< the view is a fog wall's (x, y, z, deg: the wall); else a standpoint
    float x, y, z, deg;            ///< MSB frame, degrees
    std::uint32_t flags[2];        ///< event flags turned on before the travel's load (0: none)
};

// bbhost's AREAS, in its order, without "cainhurst-roof" (a cutscene, not play).
inline constexpr Place kPlaces[] = {
    {"hunters-dream", "Hunter's Dream", 2102950, false, false, false, 0, 0, 0, 0, {0, 0}},
    {"central-yharnam", "Central Yharnam", 2412951, false, false, false, 0, 0, 0, 0, {0, 0}},
    {"cathedral-ward", "Cathedral Ward", 2402950, false, false, false, 0, 0, 0, 0, {0, 0}},
    {"old-yharnam", "Old Yharnam", 2302950, false, false, false, 0, 0, 0, 0, {0, 0}},
    {"forbidden-woods", "Forbidden Woods", 2702950, false, false, false, 0, 0, 0, 0, {0, 0}},
    {"moonside-lake", "Byrgenwerth: Moonside Lake", 3202952, false, false, false, 0, 0, 0, 0, {0, 0}},
    {"nightmare-of-mensis", "Nightmare of Mensis: Mergo's Loft from the north path", 2602950, false, true, false,
     15.0f, 1020.2f, 95.0f, -85.0f, {0, 0}},
    {"fishing-hamlet", "Fishing Hamlet: Orphan of Kos's fog wall", 3602950, true, true, true, -700.2f, 1580.5f, -906.2f,
     0.0f, {0, 0}},
    {"astral-clocktower", "Astral Clocktower: Lady Maria's fog wall", 3502950, true, true, true, -452.0f, 1595.51f,
     -824.41f, 90.0f, {0, 0}},
    {"lumenwood-garden", "Research Hall: Lumenwood Garden", 3502950, true, true, true, -378.54f, 1592.9f, -824.55f,
     90.0f, {13501200, 13504220}},
    {"hunters-nightmare", "Hunter's Nightmare: Ludwig's fog wall", 3402950, true, true, true, -407.93f, 1503.8f,
     -716.45f, 0.0f, {0, 0}},
    {"laurence-staircase", "Hunter's Nightmare: the staircase to the Grand Cathedral", 3402950, true, true, false,
     -462.9f, 1530.7f, -313.47f, -150.0f, {0, 0}},
    {"vicar-amelia", "Grand Cathedral: Vicar Amelia's fog wall", 2402950, false, true, true, 51.51f, 35.71f, 311.57f,
     -150.0f, {0, 0}},
    {"cleric-beast", "Central Yharnam bridge: the Cleric Beast's fog wall", 2412951, false, true, true, -154.14f,
     -27.02f, 35.16f, -135.0f, {0, 0}},
    {"cainhurst-courtyard", "Forsaken Cainhurst Castle: the courtyard", 2502950, false, false, false, 0, 0, 0, 0,
     {12500000, 0}},
    // No travel (return point 0): the spot the continued save stands at, facing as the save loads. A bench save
    // made where a player sees a drop measures exactly that spot (user's sickroom save, 4 Dec).
    {"save-spot", "Where the save stands (no travel)", 0, false, false, false, 0, 0, 0, 0, {0, 0}},
};

inline constexpr float kFogStandoff = 1.0f;  ///< behind a fog wall (m)
inline constexpr float kQuietRadius = 40.0f; ///< enemies switched off around the view (m)
inline constexpr float kStayAcross = 3.0f;   ///< a window counts while the player stays this close (m, flat)
inline constexpr float kStayUp = 5.0f;       ///< ... and this close up or down (m)
inline constexpr float kViewReach = 3.0f;    ///< at the window's start the player must be this close to the view

/// The view: x, y, z and yaw (radians), as bbhost's Area.view(): a wall at yaw t faces (-sin t, -cos t) into its
/// arena, so the view stands 1 m behind it, facing as it does. False: no view (stay at the travel's spot).
inline bool View(const Place& p, float out[4]) {
    if (!p.has_view) return false;
    const float t = p.deg * 3.14159265358979f / 180.0f;
    if (p.fog) {
        out[0] = p.x + std::sin(t) * kFogStandoff;
        out[1] = p.y + 0.05f;
        out[2] = p.z + std::cos(t) * kFogStandoff;
    } else {
        out[0] = p.x, out[1] = p.y, out[2] = p.z;
    }
    out[3] = t;
    return true;
}

struct Options {
    bool on = false;
    std::vector<int> places;  ///< indexes into kPlaces, in run order
    double settle = 15.0, window = 20.0, quiet = 0.0;
    int passes = 1;
    std::string error;        ///< an unknown place name (the run does not start)
};

inline int PlaceIndex(const std::string& id) {
    for (std::size_t i = 0; i < sizeof kPlaces / sizeof kPlaces[0]; ++i) {
        if (id == kPlaces[i].id) return static_cast<int>(i);
    }
    return -1;
}

inline Options ParseOptions(const char* env) {
    Options o;
    if (!env || !env[0]) return o;
    const std::string s = env;
    if (s == "0" || s == "off") return o;
    std::size_t at = 0;
    bool first = true;
    while (at <= s.size()) {
        std::size_t end = s.find(',', at);
        if (end == std::string::npos) end = s.size();
        const std::string item = s.substr(at, end - at);
        at = end + 1;
        if (first) {
            first = false;
            if (item == "all" || item == "1" || item == "on") {
                for (std::size_t i = 0; i < sizeof kPlaces / sizeof kPlaces[0]; ++i) o.places.push_back(int(i));
            } else {
                std::size_t a = 0;
                while (a <= item.size()) {
                    std::size_t e = item.find('+', a);
                    if (e == std::string::npos) e = item.size();
                    const std::string id = item.substr(a, e - a);
                    a = e + 1;
                    if (id.empty()) continue;
                    const int i = PlaceIndex(id);
                    if (i < 0) o.error = "unknown place '" + id + "'";
                    else o.places.push_back(i);
                }
            }
            continue;
        }
        if (item.rfind("settle=", 0) == 0) o.settle = std::max(3.0, std::atof(item.c_str() + 7));
        else if (item.rfind("quiet=", 0) == 0) o.quiet = std::clamp(std::atof(item.c_str() + 6), 0.0, 60.0);
        else if (item.rfind("window=", 0) == 0) o.window = std::max(5.0, std::atof(item.c_str() + 7));
        else if (item.rfind("passes=", 0) == 0) o.passes = std::max(1, std::atoi(item.c_str() + 7));
        else if (!item.empty()) o.error = "unknown option '" + item + "'";
    }
    o.on = o.error.empty() && !o.places.empty();
    return o;
}

/// Whether the player at `p` is still where the window started (`start`).
inline bool Stayed(const float start[3], const float p[3]) {
    const float dx = p[0] - start[0], dz = p[2] - start[2];
    return dx * dx + dz * dz <= kStayAcross * kStayAcross && std::fabs(p[1] - start[1]) <= kStayUp;
}

/// Whether the player at `p` is at the view `v` (x, y, z).
inline bool AtView(const float v[3], const float p[3]) {
    const float dx = p[0] - v[0], dy = p[1] - v[1], dz = p[2] - v[2];
    return dx * dx + dy * dy + dz * dz <= kViewReach * kViewReach;
}

/// When a place has settled: nothing compiled, nothing streamed in and an even frame time for `quiet` seconds, or the
/// whole settle at the latest (only with quiet=; the default waits the whole settle). It only looks at the run itself, so both sides of an A/B wait by the same rule. The
/// counters are totals since the game started.
struct SettleSample {
    double t = 0, frame_ms = 0;
    std::uint64_t compiles = 0;  ///< shaders and pipelines made
    std::uint32_t compiling = 0; ///< pipelines still in the compile threads
    std::uint64_t read = 0;      ///< bytes read from the game's files
    std::uint64_t images = 0;    ///< textures registered (new ones; not the upload bytes: a place may upload the same
                                 ///< textures again every frame for good, 780 MB/s at the Cleric Beast's bridge)
};

class SettleRule {
public:
    static constexpr double kMinimum = 4.0;                         ///< never shorter (s): the camera, fades, first frames
    static constexpr std::uint64_t kReadBytes = 4u << 20;           ///< more than this read in a second is streaming (music reads less) ...
    static constexpr std::uint64_t kNewImages = 32;                 ///< ... and so are more new textures than this
    static constexpr double kHitch = 2.0;                           ///< a frame this many times the median is a hitch ...
    static constexpr double kHitchMs = 10.0;                        ///< ... when it is also this much longer (ms)
    static constexpr double kEven = 0.05;                           ///< the median of the two halves of the quiet time agree

    void Start(double now, double settle, double quiet) {
        *this = SettleRule{};
        began_ = busy_at_ = now;
        settle_ = settle;
        quiet_ = quiet;
    }

    /// Why the settle is over ("quiet", or "cap: <what still went on>"), nullptr while it goes on.
    const char* Step(const SettleSample& s) {
        if (!samples_.empty()) {
            const SettleSample& last = samples_.back();
            if (s.compiles != last.compiles || s.compiling > 0) Busy(s.t, "cap: shaders or pipelines still compiled");
            const SettleSample* second = &samples_.front();  // the newest sample at least a second old, else the oldest
            for (const SettleSample& x : samples_) {
                if (s.t - x.t < 1.0) break;
                second = &x;
            }
            if (s.read - second->read > kReadBytes || s.images - second->images > kNewImages) {
                Busy(s.t, "cap: files or textures still streamed in");
            }
        }
        samples_.push_back(s);
        while (samples_.size() > 2 && s.t - samples_[1].t >= std::max(quiet_, 1.0)) samples_.pop_front();
        const double waited = s.t - began_;
        const bool still = s.t - busy_at_ >= quiet_;
        if (quiet_ > 0 && waited >= std::max(kMinimum, quiet_) && still && Even(s.t)) return "quiet";
        if (waited < settle_) return nullptr;
        return quiet_ <= 0 ? "fixed" : still ? "cap: the frame time was not even" : why_;
    }

private:
    void Busy(double t, const char* why) {
        busy_at_ = t;
        why_ = why;
    }

    static double Median(std::vector<double>& v) {
        std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
        return v[v.size() / 2];
    }

    /// The quiet time's two halves have the same median frame time and no frame in it is a hitch.
    bool Even(double now) const {
        std::vector<double> half[2], all;
        for (const SettleSample& x : samples_) {
            if (now - x.t > quiet_) continue;
            half[now - x.t < quiet_ / 2].push_back(x.frame_ms);
            all.push_back(x.frame_ms);
        }
        if (half[0].size() < 5 || half[1].size() < 5) return false;
        const double worst = *std::max_element(all.begin(), all.end()), m = Median(all);
        if (worst > m * kHitch && worst > m + kHitchMs) return false;
        const double a = Median(half[0]), b = Median(half[1]);
        return std::fabs(a - b) <= kEven * std::max(a, b);
    }

    std::deque<SettleSample> samples_;
    double began_ = 0, busy_at_ = 0, settle_ = 0, quiet_ = 0;
    const char* why_ = "cap: no quiet time";
};

/// Frame-time summary of a window (ms per frame): fps, percentiles, the 1% / 0.1% lows (the fps of the average of
/// the slowest 1% / 0.1% of frames, as PresentMon-based tools report them).
struct Summary {
    std::size_t frames = 0;
    double seconds = 0, fps = 0, p50_ms = 0, p99_ms = 0, max_ms = 0, low1_fps = 0, low01_fps = 0;
};

inline Summary Summarize(std::vector<double> ms) {
    Summary s;
    if (ms.empty()) return s;
    double total = 0;
    for (double v : ms) total += v;
    std::sort(ms.begin(), ms.end());
    s.frames = ms.size();
    s.seconds = total / 1000.0;
    s.fps = s.frames / s.seconds;
    auto at = [&](double q) { return ms[std::min(ms.size() - 1, static_cast<std::size_t>(q * (ms.size() - 1) + 0.5))]; };
    s.p50_ms = at(0.50);
    s.p99_ms = at(0.99);
    s.max_ms = ms.back();
    auto low = [&](double frac) {
        const std::size_t n = std::max<std::size_t>(1, static_cast<std::size_t>(ms.size() * frac));
        double sum = 0;
        for (std::size_t i = ms.size() - n; i < ms.size(); ++i) sum += ms[i];
        return 1000.0 / (sum / n);
    };
    s.low1_fps = low(0.01);
    s.low01_fps = low(0.001);
    return s;
}

} // namespace coop::areacheck
