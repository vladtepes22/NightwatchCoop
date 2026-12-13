# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes friends_tab_weights.h from the Friends tab's Photoshop file (kept private: it holds the game's whole menu
sheet, MENU_Common_00100, as its background layer; only the weights below go in the repo).

    python make_friends_tab.py friends-icon.psd friends_tab_weights.h [export.png]

The picture is the game's tab icons 24 and 25 (the sheet's cells (0, 160) and (80, 160)) cut out over the empty
ornament cell (720, 160) with Hue/Saturation +139 / -83 on it, a drop shadow under the second figure and a darkened
edge on it. Per pixel that is a sum: out = g * ground + w24 * icon24(p + (14, 0)) + w25 * icon25(p - (15, 3)); the
weights come from the layers' alpha, masks and opacities and the second figure's darkening, and the game's pixels are
read from the player's own common.tpf.dcx at start (tools/engine/menu_assets.cpp FriendsTabPicture). With an export
of the PSD it prints how far the sum lands from it. Needs psd-tools, numpy, Pillow.
"""
import colorsys
import sys

import numpy as np
from PIL import Image
from psd_tools import PSDImage

ICON24_AT, ICON25_AT = (-14, 0), (15, 3)  # where each icon's cell sits on the canvas
SCALE = 4096  # weights in 1/4096 steps (Friend-2's brightened edge needs some above 1)


def canvas(layer):
    out = np.zeros((80, 80, 4))
    im = np.asarray(layer.topil().convert("RGBA")).astype(float)
    x0, y0 = layer.offset
    for y in range(im.shape[0]):
        for x in range(im.shape[1]):
            if 0 <= x0 + x < 80 and 0 <= y0 + y < 80:
                out[y0 + y, x0 + x] = im[y, x]
    return out


def mask_of(layer):
    m = np.full((80, 80), layer.mask.background_color / 255.0)
    mi = np.asarray(layer.mask.topil()).astype(float) / 255.0
    x0, y0 = layer.mask.bbox[:2]
    for y in range(mi.shape[0]):
        for x in range(mi.shape[1]):
            if 0 <= x0 + x < 80 and 0 <= y0 + y < 80:
                m[y0 + y, x0 + x] = mi[y, x]
    return m


def shifted(sheet, cx, cy, at):
    out = np.zeros((80, 80, 3))
    for y in range(80):
        for x in range(80):
            sx, sy = x - at[0], y - at[1]
            if 0 <= sx < 80 and 0 <= sy < 80:
                out[y, x] = sheet[cy + sy, cx + sx]
    return out


def huesat(rgb):  # Photoshop Hue/Saturation, master: hue +139, saturation -83, lightness 0 (HLS)
    out = np.zeros_like(rgb)
    for y in range(80):
        for x in range(80):
            h, l, s = colorsys.rgb_to_hls(*(rgb[y, x] / 255.0))
            out[y, x] = np.array(colorsys.hls_to_rgb((h + 139 / 360.0) % 1.0, l, s * 0.17)) * 255
    return out


def main():
    psd = PSDImage.open(sys.argv[1])
    layers = {l.name: l for l in psd}
    sheet = np.asarray(layers["Background_Unaltered"].topil().convert("RGB")).astype(float)
    i24 = shifted(sheet, 0, 160, ICON24_AT)
    i25 = shifted(sheet, 80, 160, ICON25_AT)
    f1, shadow, f2 = canvas(layers["Friend-1"]), canvas(layers["Friend-2_Drop-Shadow"]), canvas(layers["Friend-2"])
    a1 = f1[..., 3] / 255.0
    a_s = shadow[..., 3] / 255.0 * layers["Friend-2_Drop-Shadow"].opacity / 255.0  # black
    a2 = f2[..., 3] / 255.0 * mask_of(layers["Friend-2"])
    # Friend-2's colour as icon 25 times a factor (least squares over the channels); outside its cell it is black
    den = (i25 * i25).sum(-1)
    m = np.where(den > 0, (f2[..., :3] * i25).sum(-1) / np.maximum(den, 1e-9), 0.0)
    weights = [(1 - a1) * (1 - a_s) * (1 - a2), a1 * (1 - a_s) * (1 - a2), a2 * m]
    q = [np.clip(np.round(w * SCALE), 0, 65535).astype(np.uint16) for w in weights]
    if len(sys.argv) > 3:
        ref = np.asarray(Image.open(sys.argv[3]).convert("RGB")).astype(float)
        ground = huesat(sheet[160:240, 720:800])
        out = sum(w.astype(float)[..., None] / SCALE * src for w, src in zip(q, (ground, i24, i25)))
        err = np.abs(np.clip(np.floor(out + 0.5), 0, 255) - ref)
        print(f"against the export: max {err.max():.0f}, mean {err.mean():.3f}")
    rows = []
    for name, w in zip(("kFriendsTabGround", "kFriendsTabIcon24", "kFriendsTabIcon25"), q):
        flat = w.reshape(-1)
        body = "\n".join("    " + ", ".join(str(int(v)) for v in flat[i:i + 20]) + "," for i in range(0, flat.size, 20))
        rows.append(f"inline constexpr std::uint16_t {name}[80 * 80] = {{\n{body}\n}};")
    text = (
        "// SPDX-License-Identifier: GPL-3.0-or-later\n"
        "// The in-game Settings screen's Friends tab picture as weights over the game's own pictures (user, 13 Dec 2026),\n"
        "// written by make_friends_tab.py beside this file (how they are used: there and menu_assets.cpp\n"
        "// FriendsTabPicture). 80 x 80 rows, in 1/4096 steps. No game pixels here.\n"
        "#pragma once\n\n#include <cstdint>\n\nnamespace menu_assets {\n"
        f"inline constexpr int kFriendsTabScale = {SCALE};\n"
        f"inline constexpr int kFriendsTabIcon24At[2] = {{{ICON24_AT[0]}, {ICON24_AT[1]}}}, "
        f"kFriendsTabIcon25At[2] = {{{ICON25_AT[0]}, {ICON25_AT[1]}}};\n"
        + "\n".join(rows) + "\n}  // namespace menu_assets\n"
    )
    open(sys.argv[2], "w", newline="\n").write(text)


if __name__ == "__main__":
    main()
