# Fuzzing the party parsers

`tests/party_fuzz.cpp` fuzzes everything that parses a peer's bytes. No game files are needed.

| Build | What it adds |
|---|---|
| `party-security-test` | the regressions and a short run (in ctest) |
| `party-fuzz` | all targets with a built-in mutator |
| `party-fuzz-ubsan` | UBSan in trap mode and standard library bounds checks |
| `party-lf-<target>` | libFuzzer (coverage-guided) with AddressSanitizer and UBSan, clang only |

## libFuzzer targets

    cmake -S gpu -B out/gpu -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
        -DBB_LTO=OFF -DBB_PARTY_LIBFUZZER=ON
    ninja -C out/gpu party-lf
    out/gpu/party-lf-udp -seeds=corpus          # write the seed corpus once
    out/gpu/party-lf-udp -max_total_time=60 -timeout=20 -rss_limit_mb=2048 -malloc_limit_mb=160 corpus

On Windows use an MSYS2 CLANG64 shell. clang refuses `-fsanitize=fuzzer` for windows-gnu, so the
build asks for the coverage instrumentation itself and links the shipped libFuzzer library.

Targets: json code lan addr rules rdv stun udp travel story items phantom lamp peerev balance
progress hostsvc b2ops. `linkhost` and `linkguest` drive real sockets and threads and run only in
`party-fuzz`. `udp`, `travel`, `story` and `hostsvc` keep state between inputs (as in
`party-fuzz`), so a crash there may need more than its last input to reproduce.

All targets in one go (a nightly or pre-release run):

    python scripts/fuzz_party.py --build out/gpu --seconds 300

## Unit tests

    python scripts/run_party_tests.py --build out/gpu

There is no CI workflow in this repository: run both scripts by hand before a release.

## A crash

libFuzzer writes `crash-<hash>`. Run the same binary with that file to reproduce it. After the fix,
save it as `tests/fuzz/regressions/<target>/<name>`: `party-fuzz` and `party-security-test` replay
that tree on every run. Those builds have no AddressSanitizer, so a pure out-of-bounds read only
fails again in `party-lf-<target>`.

## Input format

`[n][n bytes: choices][payload]`. The choices drive the target's random decisions (the generator,
seeded from them, takes over when they run out); the payload is the first input the target decodes.
