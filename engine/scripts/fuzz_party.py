#!/usr/bin/env python3
"""Run every libFuzzer party target for a while and say which ones failed (docs/party/fuzzing.md).

  python scripts/fuzz_party.py [--build out/gpu] [--seconds 300] [target...]

Build first: cmake -DBB_PARTY_LIBFUZZER=ON ... && ninja -C out/gpu party-lf (clang).
Corpora stay in <build>/fuzz-corpus/<target> and grow from run to run; a crashing input is written to
<build>/fuzz-crashes/. Exit code 0 only when every target ran and none failed.
"""
import argparse
import subprocess
import sys
from pathlib import Path


def targets_in(build):
    found = {}
    for p in sorted(build.glob("party-lf-*")):
        if p.is_file() and p.suffix in ("", ".exe"):
            found[p.stem[len("party-lf-"):]] = p
    return found


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--build", type=Path, default=Path("out/gpu"))
    ap.add_argument("--seconds", type=int, default=300, help="per target")
    ap.add_argument("targets", nargs="*")
    args = ap.parse_args(argv)

    build = args.build.resolve()
    found = targets_in(build)
    if not found:
        print(f"no party-lf-* binaries in {build}: build them first (ninja party-lf)")
        return 2
    unknown = [t for t in args.targets if t not in found]
    if unknown:
        print("no such target: " + " ".join(unknown) + "; there are: " + " ".join(found))
        return 2

    crashes = build / "fuzz-crashes"
    crashes.mkdir(exist_ok=True)
    failed = []
    names = args.targets or list(found)
    for name in names:
        exe = found[name]
        corpus = build / "fuzz-corpus" / name
        corpus.mkdir(parents=True, exist_ok=True)
        log = crashes / f"{name}.log"
        print(f"{name}: {args.seconds} s ... ", end="", flush=True)
        with open(log, "wb") as out:
            if not any(corpus.iterdir()):
                subprocess.run([str(exe), f"-seeds={corpus}"], cwd=build, stdout=out, stderr=out, check=False)
            rc = subprocess.run([str(exe), f"-max_total_time={args.seconds}", "-timeout=20", "-rss_limit_mb=2048",
                                 "-malloc_limit_mb=160", f"-artifact_prefix={crashes.as_posix()}/{name}-",
                                 str(corpus)], cwd=build, stdout=out, stderr=out, check=False).returncode
        if rc:
            failed.append(name)
            print(f"FAILED (exit {rc}), see {log}")
        else:
            print("ok")
            log.unlink()
    print(f"{len(names) - len(failed)} of {len(names)} targets passed" +
          (": failed " + " ".join(failed) if failed else ""))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
