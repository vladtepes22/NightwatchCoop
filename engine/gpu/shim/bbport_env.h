// SPDX-License-Identifier: GPL-3.0-or-later
// How the engine's own BB_* switches are read (not the party code's, which has its own rules, nor BB_PARTY:
// gpu/party_env.h). Test: bbport-env-test (tests/test_bbport_env.cpp).
#pragma once

#include <cstdlib>
#include <cstring>

namespace bbenv {

/// The word is exactly "0", "off" or "false" (lower case): a switch that is on unless set to one of them.
inline bool IsOffWord(const char* v) {
    return v && (!std::strcmp(v, "0") || !std::strcmp(v, "off") || !std::strcmp(v, "false"));
}

/// IsOffWord of the environment variable `name`; unset is false.
inline bool EnvOffWord(const char* name) { return IsOffWord(std::getenv(name)); }

/// A switch with a default: off when the variable starts with '0', on with anything else, `fallback` unset or empty.
inline bool EnvOn(const char* name, bool fallback) {
    const char* v = std::getenv(name);
    return v && v[0] ? v[0] != '0' : fallback;
}

}  // namespace bbenv
