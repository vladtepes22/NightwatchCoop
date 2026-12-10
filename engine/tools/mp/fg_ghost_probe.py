#!/usr/bin/env python3
"""Frame-generation ghosting probe (issue #42): one game with FSR frame generation 2x at a lamp;
the left stick is pulled back, so the character turns to the camera and runs toward it while the
camera retreats. During the run the game dumps several generated frames with their guides
(BB_FG_CAPTURE_DIR / BB_FG_CAPTURE_TRIGGER); each dump becomes PNGs: the two rendered frames
around the generated one would need two dumps, so a dump holds the rendered frame, the generated
frame, the motion vectors (hue = direction, brightness = length) and depth, plus an enlarged crop.

  python tools/mp/fg_ghost_probe.py --root E:\\...\\fg1 [--lamp 2102950] [--tag base]
         [--env KEY=VAL ...] [--pad "lx=128 ly=255"] [--shots 6] [--crop X,Y,W,H]

The game is started by tools/mp/instances.py (the shared game queue) and quits by itself.
Prints per dump: the mean |motion| of the frame, and of the crop.
"""
import argparse, json, os, subprocess, sys, time
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
REST = "lx=128 ly=128 rx=128 ry=128\n"


def convert(folder: Path, crop):
    """PNG views of one dump; returns (mean |mv| of the frame, of the crop) or None."""
    import numpy as np
    from PIL import Image
    manifest = folder / "guides_manifest.json"
    if not manifest.is_file():
        return None
    m = json.loads(manifest.read_text())
    w, h, ow, oh = m["width"], m["height"], m["output_width"], m["output_height"]
    for name in ("color_rgba8", "full_rgba8", "generated_1_rgba8"):
        raw = folder / (name + ".raw")
        if raw.is_file() and raw.stat().st_size == ow * oh * 4:
            im = Image.frombytes("RGBA", (ow, oh), raw.read_bytes()).convert("RGB")
            im.save(folder / (name + ".png"))
            if crop:
                x, y, cw, ch = crop
                im.crop((x, y, x + cw, y + ch)).resize((cw * 4, ch * 4), Image.LANCZOS).save(
                    folder / (name + "_crop.png"))
    mv = np.frombuffer((folder / "motion.bin").read_bytes(), dtype=np.float16).reshape(h, w, 2).astype(np.float32)
    bad = ~np.isfinite(mv).all(axis=2)
    mv = np.where(bad[..., None], 0.0, mv)
    length = np.hypot(mv[..., 0], mv[..., 1])
    # Hue = direction, brightness = length (12 px = full); non-finite vectors magenta.
    hue = (np.arctan2(mv[..., 1], mv[..., 0]) / (2 * np.pi)) % 1.0
    hsv = np.stack([hue, np.ones_like(hue), np.minimum(1.0, length / 12.0)], axis=2)
    rgb = np.asarray(Image.fromarray((hsv * 255).astype(np.uint8), "HSV").convert("RGB")).copy()
    rgb[bad] = (255, 0, 255)
    im = Image.fromarray(rgb, "RGB")
    im.save(folder / "motion.png")
    crop_mean = None
    if crop:
        sx, sy = w / ow, h / oh
        x, y, cw, ch = (int(crop[0] * sx), int(crop[1] * sy), int(crop[2] * sx), int(crop[3] * sy))
        im.crop((x, y, x + cw, y + ch)).resize((cw * 4, ch * 4), Image.NEAREST).save(folder / "motion_crop.png")
        crop_mean = float(length[y:y + ch, x:x + cw].mean())
    depth = np.frombuffer((folder / "depth.bin").read_bytes(), dtype=np.float32).reshape(h, w)
    near = depth[depth < 1.0]
    lo, hi = (float(near.min()), float(near.max())) if near.size else (0.0, 1.0)
    Image.fromarray((np.clip((depth - lo) / max(hi - lo, 1e-9), 0, 1) * 255).astype(np.uint8), "L").save(
        folder / "depth.png")
    return float(length.mean()), crop_mean


def scene_shaders(record: str):
    """Vertex shader hashes of the passes with a colour target and depth in a frame analyzer record (the
    G-buffer and the forward passes), in draw order."""
    out, colors, depth = [], 0, False
    for line in record.splitlines():
        if line.startswith("#"):
            colors, depth = 0, False
        elif line.startswith("  color") and not line.rstrip().endswith("-"):
            colors += 1
        elif line.startswith("  depth"):
            depth = not line.rstrip().endswith("-")
        elif line.startswith("  group vs ") and colors >= 1 and depth:
            vs = line.split()[2]
            if vs not in out:
                out.append(vs)
    return out


def pick_report(dumps: Path, crop):
    """Per left-out shader: how much the crop of the scene colour and of the motion vectors changed."""
    import numpy as np
    from PIL import Image
    base = dumps / "pick_none"
    if not crop or not (base / "color_rgba8.png").is_file():
        return
    x, y, cw, ch = crop
    def views(folder):
        m = json.loads((folder / "guides_manifest.json").read_text())
        color = np.asarray(Image.open(folder / "color_rgba8.png").crop((x, y, x + cw, y + ch)), dtype=np.float32)
        mv = np.frombuffer((folder / "motion.bin").read_bytes(), dtype=np.float16).reshape(
            m["height"], m["width"], 2).astype(np.float32)
        sx, sy = m["width"] / m["output_width"], m["height"] / m["output_height"]
        return color, mv[int(y * sy):int((y + ch) * sy), int(x * sx):int((x + cw) * sx)]
    color0, mv0 = views(base)
    rows = []
    for folder in sorted(dumps.glob("pick_*")):
        if folder.name == "pick_none" or not (folder / "guides_manifest.json").is_file():
            continue
        color, mv = views(folder)
        rows.append((float(np.abs(color - color0).mean()), float(np.abs(np.nan_to_num(mv - mv0)).mean()), folder.name))
    for dc, dm, name in sorted(rows, reverse=True):
        print("[fgprobe] %s: crop colour change %.2f, motion change %.2f" % (name, dc, dm))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", required=True)
    ap.add_argument("--build", default=str(REPO))
    ap.add_argument("--game", default=os.environ.get("BB_GAME_DIR", ""))
    ap.add_argument("--lamp", default="2102950")
    ap.add_argument("--tag", default="base")
    ap.add_argument("--fps", default="60fg")
    ap.add_argument("--settle", type=float, default=25, help="s in the world before the run")
    ap.add_argument("--pad", default="lx=128 ly=255", help="pad file tokens of the run (rx/ry rest)")
    ap.add_argument("--run", type=float, default=1.2, help="s of running before the first dump")
    ap.add_argument("--shots", type=int, default=6)
    ap.add_argument("--gap", type=float, default=0.35, help="s between dumps")
    ap.add_argument("--crop", default="", help="X,Y,W,H in output pixels: enlarged crops and the crop's mean motion")
    ap.add_argument("--director", default="")
    ap.add_argument("--env", action="append", default=[])
    ap.add_argument("--pick", action="store_true", help="find the vertex shaders that draw the --crop region: "
                    "each scene shader's draws are left out in turn while the character faces the camera")
    ap.add_argument("--convert-only", action="store_true")
    a = ap.parse_args()
    root = Path(a.root).resolve()
    root.mkdir(parents=True, exist_ok=True)
    dumps = root / ("fgcap_" + a.tag)
    crop = tuple(int(x) for x in a.crop.split(",")) if a.crop else None
    if not a.convert_only:
        if dumps.exists():
            for old in dumps.glob("*/*"):
                old.unlink()
        dumps.mkdir(exist_ok=True)
        pad = root / "pad0.txt"
        pad.write_text(REST)
        trigger = root / "fgcap.trigger"
        trigger.unlink(missing_ok=True)
        sweep = 180 if a.pick else 0
        seconds = int(a.settle + a.run + a.shots * (a.gap + 1.5) + sweep + 150)
        director = "god,log_pos=1" + ("," + a.director if a.director else "")
        cmd = [sys.executable, str(HERE / "instances.py"), "run", "--count", "1", "--headless", "0", "--party",
               "--fresh-saves", "--timestamps", "--idle", "0", "--seconds", str(seconds), "--fps", a.fps,
               "--root", str(root), "--build", a.build, "--label", "fg ghost probe " + a.tag]
        if a.game:
            cmd += ["--game", a.game]
        envs = ["BB_PARTY_TEST_START_LAMP=" + a.lamp, "BB_TEST_REMO_SKIP_AFTER=5", "BB_PAD_FILE=" + str(pad),
                "BB_PARTY_DIRECTOR_TEST=" + director, "BB_FG_CAPTURE_DIR=" + str(dumps),
                "BB_FG_CAPTURE_TRIGGER=" + str(trigger)]
        skip_file = root / "draw_skip.txt"
        skip_file.unlink(missing_ok=True)
        if a.pick:
            envs += ["BB_DRAW_SKIP_FILE=" + str(skip_file), "BB_CAPTURE_TRIGGER=" + str(root / "capture.trigger"),
                     "BB_CAPTURE_DIR=" + str(dumps)]
        for e in envs + a.env:
            cmd += ["--env", e]
        env = dict(os.environ, BB_MP_LEASE=str(seconds + 300), BB_MP_PARENT_PID=str(os.getpid()))
        (root / "noreap").write_text(str(seconds + 120))
        print("[fgprobe]", " ".join(cmd), flush=True)
        log = root / "inst0" / "run.log"
        log.unlink(missing_ok=True)
        game = subprocess.Popen(cmd, env=env)
        t_wait = time.time()
        up = False
        while game.poll() is None and time.time() - t_wait < 1800:
            try:
                if "test: start lamp" in log.read_text(encoding="utf-8", errors="replace"):
                    up = True
                    break
            except OSError:
                pass
            time.sleep(1)
        if up:
            time.sleep(a.settle)

            def dump(tag):
                trigger.write_text(tag + "\n")
                t0 = time.time()
                while trigger.exists() and time.time() - t0 < 5:
                    time.sleep(0.02)
                return not trigger.exists()

            subprocess.run([sys.executable, str(HERE / "shot.py"), "--root", str(root), "--out", str(dumps),
                            "--tag", "still"])
            if a.pick:
                # Which draws put the --crop region on screen: the character turns to the camera and stands,
                # one frame analyzer record lists the scene passes' vertex shaders (2+ colour targets),
                # then each one's draws are left out in turn (BB_DRAW_SKIP_FILE) with a guide dump.
                pad.write_text(a.pad + " rx=128 ry=128\n")
                time.sleep(1.5)
                pad.write_text(REST)
                time.sleep(1.5)
                print("[fgprobe] pick dump none", dump("pick_none"), flush=True)
                (root / "capture.trigger").write_text("go\n")
                record, t_rec = None, time.time()
                while record is None and time.time() - t_rec < 10:
                    record = next(iter(sorted(dumps.glob("frame_*.txt"))), None)
                    time.sleep(0.2)
                time.sleep(0.5)
                shaders = scene_shaders(record.read_text(errors="replace")) if record else []
                print("[fgprobe] pick: %d vertex shaders in the scene passes" % len(shaders), flush=True)
                for vs in shaders:
                    skip_file.write_text(vs + "\n")
                    time.sleep(0.8)
                    print("[fgprobe] pick dump", vs, dump("pick_" + vs), flush=True)
                skip_file.unlink(missing_ok=True)
                time.sleep(2.5)
            print("[fgprobe] still dump", dump("still"), flush=True)
            pad.write_text(a.pad + " rx=128 ry=128\n")
            time.sleep(a.run)
            for i in range(a.shots):
                print("[fgprobe] run dump %d %s" % (i, dump("run%d" % i)), flush=True)
                time.sleep(a.gap)
            subprocess.run([sys.executable, str(HERE / "shot.py"), "--root", str(root), "--out", str(dumps),
                            "--tag", "run"])
            pad.write_text(REST)
            time.sleep(3)  # the deferred file writes
        subprocess.run([sys.executable, str(HERE / "instances.py"), "kill", "--root", str(root)])
        try:
            game.wait(timeout=120)
        except subprocess.TimeoutExpired:
            game.kill()
        try:  # the next run overwrites the instance's log
            (dumps / "run.log").write_bytes(log.read_bytes())
        except OSError:
            pass
    for folder in sorted(p for p in dumps.iterdir() if p.is_dir()):
        result = convert(folder, crop)
        if result is None:
            print("[fgprobe] %s: incomplete dump" % folder.name)
        else:
            print("[fgprobe] %s: mean |motion| %.2f px%s" % (
                folder.name, result[0], "" if result[1] is None else ", crop %.2f px" % result[1]))
    pick_report(dumps, crop)
    return 0


if __name__ == "__main__":
    sys.exit(main())
