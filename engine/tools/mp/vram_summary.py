#!/usr/bin/env python3
"""Summary of a tools/mp/vram_route.sh run (or any perf_route output folder), for before/after on a small card:
  python tools/mp/vram_summary.py OUT_DIR [OUT_DIR ...]
Per run: FPS p50 / p1 / min over the 5 s Frame stats windows, worst frame p99, buffer data read in place
(MB/frame, mean and max: the PCIe reads of a full card), Vulkan memory allocated (max), GPU shared (system-memory)
memory max from soak.csv, and the 'video memory full' lines."""
import csv, re, statistics, sys
from pathlib import Path


def pct(v, p):
    v = sorted(v)
    return v[min(len(v) - 1, max(0, int(round(p / 100 * (len(v) - 1)))))] if v else float("nan")


def summarize(d):
    d = Path(d)
    log = (d / "inst0.log").read_text(encoding="utf-8", errors="replace").splitlines()
    fps, worst, inplace, vk, full, over = [], [], [], [], 0, 0
    for l in log:
        m = re.search(r"Frame stats: ([\d.]+) FPS, worst frame ([\d.]+) ms", l)
        if m:
            fps.append(float(m.group(1)))
            worst.append(float(m.group(2)))
        m = re.search(r"Buffer bindings: ([\d.]+) MB/frame in place", l)
        if m:
            inplace.append(float(m.group(1)))
        m = re.search(r"Vulkan memory (\d+) MiB allocated", l)
        if m:
            vk.append(int(m.group(1)))
        if "video memory full" in l:
            full += 1
        if "goes past the budget" in l or "memory allocated past the driver" in l:
            over += 1
    shared = ded = 0.0
    sp = d / "soak.csv"
    if sp.exists():
        rows = list(csv.DictReader(open(sp)))
        shared = max((float(r["gpu_shared_mb"]) for r in rows), default=0)
        ded = max((float(r["gpu_dedicated_mb"]) for r in rows), default=0)
    ft = [1000 / f for f in fps if f > 0]
    print("%-28s FPS p50 %.1f p1 %.1f min %.1f | frame ms p50 %.1f p99 %.1f | worst-frame p99 %.0f ms | in place MB/frame mean %.0f max %.0f "
          "| Vulkan MiB max %s | GPU ded max %.0f shared max %.0f MB | 'full' lines %d, past-budget %d | windows %d" % (
              d.name, pct(fps, 50), pct(fps, 1), min(fps, default=0), pct(ft, 50), pct(ft, 99), pct(worst, 99),
              statistics.mean(inplace) if inplace else 0, max(inplace, default=0), max(vk, default="-"), ded, shared, full, over, len(fps)))


for a in sys.argv[1:]:
    summarize(a)
