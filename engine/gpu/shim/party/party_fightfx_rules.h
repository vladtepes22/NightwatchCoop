// SPDX-License-Identifier: GPL-3.0-or-later
// Boss fight effects the whole party carries (wetnurse083, NW-00a8167). Pure logic, header only (unit test
// tests/test_party_fightfx.cpp, ninja -C out/gpu party-fightfx-test); the game side is party_fightfx.cpp.
//
// Some boss scripts read the boss's state from an effect on the LOCAL player: the event waits until the player
// (entity 10000) has SpEffect X, then gives the boss an AI command, waits until X is gone and gives the next
// command (Mergo's Wet Nurse's darkness; its Chalice copy). X comes from a hit of the boss's cast (a bullet that
// lives a tenth of a second), which every game works out for its own player. In a party that splits the fight:
//   * a member the cast misses (a quickstep's invincible frames, a hunter lying dead in the boss limbo) gets no X:
//     its screen stays bright while the others' is dark;
//   * when that member is the host, the host's event never passes its wait, so the boss (its AI runs on the host)
//     never gets the command: the phase the others see never starts for the boss.
// In single player the one player and the boss cannot disagree. The fix makes the party one player in this
// respect: the game whose player gets X from the boss tells the party once, and every member in that fight
// applies X to its own player (its own script then runs as in single player).
//
// Nothing here names an effect. Which effects count is read from the scripts the game runs (the player's own game
// files, mods included): an EMEVD "has SpEffect" wait in the main condition group (4[5], group 0) on entity 10000
// for "has it", followed within kLookAhead records by an AI command request (2004[17]). A member applies only an
// effect its OWN scripts named that way, only while its own boss bar is up: an EVENT cannot hand a game an
// arbitrary effect.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace coop::fightfx {

constexpr const char* kEventName = "fight_fx";
constexpr int kLocalPlayerEntity = 10000;  // the EMEVD entity id of "this game's player"
constexpr int kLookAhead = 3;              // records after the wait in which the AI command must come
constexpr int kMaxKnown = 8;
constexpr double kOwnApplyS = 3.0;         // an effect coming on this soon after our own apply is not a new cast
constexpr double kRepeatS = 10.0;          // one shared apply per effect in this time (a relay echo, a resend)
constexpr double kStateS = 4.0;            // the game whose player got the effect from the boss repeats it this often

struct Record {
    int bank = -1, id = -1;
};

/// The effect of a script wait the boss's state follows, or 0. `args` are the 4[5] record's arguments (s8 group,
/// s32 entity at +4, s32 effect at +8, u8 "has it" at +12), `next` the records after it in the same event.
inline int FollowEffectOf(const std::uint8_t* args, std::size_t n, const Record* next, int n_next) {
    if (!args || n < 13) return 0;
    std::int32_t entity = 0, effect = 0;
    std::memcpy(&entity, args + 4, 4);
    std::memcpy(&effect, args + 8, 4);
    if (static_cast<std::int8_t>(args[0]) != 0 || entity != kLocalPlayerEntity || effect <= 0 || args[12] != 1) return 0;
    for (int k = 0; k < n_next && k < kLookAhead; ++k) {
        if (next[k].bank == 2004 && next[k].id == 17) return effect;
    }
    return 0;
}

/// The effects this game's scripts named (a handful at most; the oldest gives way).
class Known {
public:
    /// true when it is new.
    bool Add(int fx) {
        if (fx <= 0 || Has(fx)) return false;
        fx_[next_] = fx;
        next_ = (next_ + 1) % kMaxKnown;
        return true;
    }
    bool Has(int fx) const {
        for (int v : fx_) {
            if (fx > 0 && v == fx) return true;
        }
        return false;
    }
    int At(int i) const { return i >= 0 && i < kMaxKnown ? fx_[i] : 0; }

private:
    int fx_[kMaxKnown] = {};
    int next_ = 0;
};

/// This game's player just got the effect from the boss: tell the party. Not when it came from our own shared
/// apply, and not outside a boss fight.
inline bool ShouldAnnounce(bool enabled, bool has, bool had, bool boss_bar, double since_own_apply_s) {
    return enabled && has && !had && boss_bar && since_own_apply_s > kOwnApplyS;
}

/// While this game's player carries an effect the boss's cast put on it (not one a notice gave it), repeat the state
/// to the party at a low rate: a member that came in later (joined, got up, came through the fog) and lacks it takes
/// it, so every game converges and the script's loop stops. Receivers that have it ignore it; copies made by a
/// notice never repeat, so two games do not send to each other forever.
inline bool ShouldResendState(bool enabled, bool has, bool origin, bool boss_bar, double since_sent_s) {
    return enabled && has && origin && boss_bar && since_sent_s >= kStateS;
}

/// The effect on this game's player that the boss's cast put there just ended: tell the party, so the copies a
/// notice made (they last their full time from the moment they were made, longer than the original) end with it
/// and the games do not disagree, and loop, in between.
inline bool ShouldAnnounceEnd(bool enabled, bool has, bool had, bool origin) {
    return enabled && !has && had && origin;
}

/// The end notice: take off the copy this game made from a notice, once the original ended.
inline bool ShouldRemoveCopy(bool enabled, bool known, bool copy, bool has) {
    return enabled && known && copy && has;
}

/// A member's cast notice: apply the effect to this game's player. Only an effect this game's own scripts named,
/// only in a boss fight here, and not when the player has it or got it from us a moment ago.
inline bool ShouldApply(bool enabled, bool known, bool boss_bar, bool has, double since_own_apply_s) {
    return enabled && known && boss_bar && !has && since_own_apply_s > kRepeatS;
}

/// `state`: a repeat of the standing state, not a new cast (a receiver only logs a refusal of a cast).
inline std::string Encode(int fx, int slot, bool state = false, bool end = false) {
    char b[96];
    std::snprintf(b, sizeof b, "{\"fx\":%d,\"slot\":%d%s%s}", fx, slot, state ? ",\"st\":1" : "", end ? ",\"off\":1" : "");
    return b;
}

/// false: not a fight_fx body. `slot` is -1 when the body has none.
inline bool Decode(const std::string& body, int* fx, int* slot, bool* state = nullptr, bool* end = nullptr) {
    const char* p = std::strstr(body.c_str(), "\"fx\":");
    int v = 0;
    if (!p || std::sscanf(p, "\"fx\":%d", &v) != 1 || v <= 0 || v > 99999999) return false;
    *fx = v;
    *slot = -1;
    if (end) *end = std::strstr(body.c_str(), "\"off\":1") != nullptr;
    if (state) *state = std::strstr(body.c_str(), "\"st\":1") != nullptr;
    const char* q = std::strstr(body.c_str(), "\"slot\":");
    int s = -1;
    if (q && std::sscanf(q, "\"slot\":%d", &s) == 1 && s >= 0 && s < 16) *slot = s;
    return true;
}

/// BB_PARTY_FIGHT_FX=0 turns the sharing off (A/B); anything else, or unset, leaves it on.
inline bool EnabledFromEnv(const char* v) {
    return !(v && v[0] == '0');
}

}  // namespace coop::fightfx
