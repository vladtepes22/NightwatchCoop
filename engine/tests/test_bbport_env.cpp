// bbenv: the shim's BB_* off-switch rules (gpu/shim/bbport_env.h). ninja -C out/gpu bbport-env-test
#include "bbport_env.h"

#include <cstdio>
#include <cstdlib>
#include <string>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

static void SetEnv(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
    if (!value) _putenv((std::string(name) + "=").c_str());
#else
    if (value) setenv(name, value, 1); else unsetenv(name);
#endif
}

int main() {
    CHECK(!bbenv::IsOffWord(nullptr));
    CHECK(bbenv::IsOffWord("0"));
    CHECK(bbenv::IsOffWord("off"));
    CHECK(bbenv::IsOffWord("false"));
    CHECK(!bbenv::IsOffWord(""));
    CHECK(!bbenv::IsOffWord("OFF"));
    CHECK(!bbenv::IsOffWord("no"));
    CHECK(!bbenv::IsOffWord("1"));

    // unset (and, on Windows, empty) reads as not off
    SetEnv("BB_ENV_TEST_FLAG", nullptr);
    CHECK(!bbenv::EnvOffWord("BB_ENV_TEST_FLAG"));
    CHECK(bbenv::EnvOn("BB_ENV_TEST_FLAG", true) && !bbenv::EnvOn("BB_ENV_TEST_FLAG", false));
    SetEnv("BB_ENV_TEST_FLAG", "0");
    CHECK(bbenv::EnvOffWord("BB_ENV_TEST_FLAG"));
    CHECK(!bbenv::EnvOn("BB_ENV_TEST_FLAG", true));
    SetEnv("BB_ENV_TEST_FLAG", "false");
    CHECK(bbenv::EnvOffWord("BB_ENV_TEST_FLAG"));
    SetEnv("BB_ENV_TEST_FLAG", "1");
    CHECK(!bbenv::EnvOffWord("BB_ENV_TEST_FLAG"));
    CHECK(bbenv::EnvOn("BB_ENV_TEST_FLAG", false));

    if (g_fail) return 1;
    std::printf("bbport-env-test: ok\n");
    return 0;
}
