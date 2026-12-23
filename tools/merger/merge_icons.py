"""Icon sheets (MENU_Icon_GGSSS in menu\\common.tpf): merged per icon, not per compressed block.

A sheet is one BC7 picture, 1024 wide without smaller mip levels, of 80 x 80 icons, 12 a row and 144 a sheet; group GG
and sheet SSS (from 1) hold the icon ids GG * 1000 + (SSS - 1) * 144 + cell. A mod that adds one icon often saves the
whole sheet anew, and the encoder then writes other bytes for pictures nobody touched. So where two mods change one
icon, the blocks are decoded and the icon goes whole to the last mod that redraws it.

The limits were measured on the game's sheets and two released mods, one of which re-encoded four sheets (389 icons).
The difference of a block is the largest one of its 16 points, in 255ths, colour weighted by alpha. In icons that were
only re-encoded half the blocks are off by 2 at most and 99 % by 14 at most; an icon has at most 9 blocks off by 16 or
more. In redrawn icons, a mere recolouring included, 63 blocks or more are, after the edges below are taken out."""
import importlib.util
import os
import re

CELL, PER_ROW, PER_SHEET = 20, 12, 144  # an icon is 20 x 20 blocks
STRONG = 16   # a block that differs this much is more than re-encoding
REDRAWN = 16  # an icon with this many such blocks is redrawn
EDGE = 4      # an icon drawn over its border reaches at most this many blocks into the next one

_decode = None
_pixels, _apart = {}, {}  # decoded blocks and differences of two: move_icons.py and the merge look at the same ones


def _decoder():
    """The save editor's BC7 decoder: engine\\scripts\\saveedit in the repo, seamless\\scripts\\saveedit in a package."""
    global _decode
    if _decode is None:
        here = os.path.dirname(os.path.abspath(__file__))
        for up in (("..", "..", "engine"), ("..", "..", "seamless")):
            path = os.path.normpath(os.path.join(here, *up, "scripts", "saveedit", "bc7.py"))
            if os.path.isfile(path):
                spec = importlib.util.spec_from_file_location("saveedit_bc7", path)
                module = importlib.util.module_from_spec(spec)
                spec.loader.exec_module(module)
                _decode = module.decode_block
                return _decode
        raise ValueError("the BC7 decoder (scripts\\saveedit\\bc7.py) is missing")
    return _decode


def is_icon_sheet(name, row, size):
    """`row`: the texture's 0x24-byte TPF entry; `size`: its data's length."""
    width, height = int.from_bytes(row[12:14], "little"), int.from_bytes(row[14:16], "little")
    return bool(re.fullmatch(r"menu_icon_\d{5}", name.lower())) and row[8] == 0x66 and row[10] == 1 \
        and width == 1024 and height % 32 == 0 and size == width * height


def tiled(x, y, across):
    """The place in the file of block (x, y) of a picture `across` blocks wide: PS4 tiles of 8 x 8 blocks in Morton order."""
    k = 0
    for b in range(3):
        k |= ((x >> b) & 1) << (2 * b) | ((y >> b) & 1) << (2 * b + 1)
    return ((y // 8) * ((across + 7) // 8) + x // 8) * 64 + k


def difference(a, b):
    """How far apart two decoded blocks look: the largest difference of alpha or of alpha-weighted colour."""
    worst = 0
    for i in range(0, 64, 4):
        alpha, beta = a[i + 3], b[i + 3]
        worst = max(worst, abs(alpha - beta) * 255, abs(a[i] * alpha - b[i] * beta),
                    abs(a[i + 1] * alpha - b[i + 1] * beta), abs(a[i + 2] * alpha - b[i + 2] * beta))
    return worst / 255


class _Sheet:
    def __init__(self, original, row):
        self.original = original
        self.across = int.from_bytes(row[12:14], "little") // 4
        self.down = int.from_bytes(row[14:16], "little") // 4

    def at(self, x, y):
        return tiled(x, y, self.across) * 16

    def decoded(self, block):
        if block not in _pixels:
            _pixels[block] = _decoder()(block)
        return _pixels[block]

    def block_off(self, data, x, y, base=None):
        """How far block (x, y) of `data` is from the one of `base` (the game's sheet)."""
        if not (0 <= x < self.across and 0 <= y < self.down):
            return 0
        at = self.at(x, y)
        old, new = (self.original if base is None else base)[at:at + 16], data[at:at + 16]
        if old == new:
            return 0
        if (old, new) not in _apart:
            _apart[old, new] = difference(self.decoded(old), self.decoded(new))
        return _apart[old, new]

    def cell(self, data, column, line, base=None):
        """(largest difference, strong blocks, strong blocks without what runs over from the next icons)."""
        x0, y0, last = column * CELL, line * CELL, CELL - 1
        off = [[self.block_off(data, x0 + x, y0 + y, base) for x in range(CELL)] for y in range(CELL)]
        strong = {(x, y) for y in range(CELL) for x in range(CELL) if off[y][x] >= STRONG}

        def runs_over(inside, outside):
            """A strong block on this border has a strong neighbour across it."""
            return any(inside(i) in strong and any(self.block_off(data, x0 + x, y0 + y, base) >= STRONG
                                                   for x, y in (outside(j) for j in (i - 1, i, i + 1)))
                       for i in range(CELL))

        inner = set(strong)
        if runs_over(lambda i: (i, 0), lambda i: (i, -1)):
            inner = {p for p in inner if p[1] >= EDGE}
        if runs_over(lambda i: (i, last), lambda i: (i, CELL)):
            inner = {p for p in inner if p[1] <= last - EDGE}
        if runs_over(lambda i: (0, i), lambda i: (-1, i)):
            inner = {p for p in inner if p[0] >= EDGE}
        if runs_over(lambda i: (last, i), lambda i: (CELL, i)):
            inner = {p for p in inner if p[0] <= last - EDGE}
        return max(map(max, off)), len(strong), len(inner)


def merge_icons(sheet_name, original, row, values):
    """`values`: [(mod, the sheet's data)]. Returns (data with every icon settled that at least two mods change and one
    redraws, the places in it that are settled, conflicts, notes): conflicts [(mods, icon ids)], notes [text]. The rest
    is left to the merge per block."""
    sheet = _Sheet(original, row)
    group, number = int(sheet_name[-5:-3]), int(sheet_name[-3:])
    result, settled = bytearray(original), set()
    conflicts, encoded, small = {}, {}, {}
    for index in range(min(PER_SHEET, sheet.down // CELL * PER_ROW)):
        line, column = divmod(index, PER_ROW)
        places = [sheet.at(column * CELL + x, line * CELL + y) for y in range(CELL) for x in range(CELL)]
        changed = [(mod, data) for mod, data in values
                   if any(data[at:at + 16] != original[at:at + 16] for at in places)]
        first = changed[0][1] if changed else original
        if all(data[at:at + 16] == first[at:at + 16] for _, data in changed[1:] for at in places):
            continue
        seen = [(mod, data, sheet.cell(data, column, line)) for mod, data in changed]
        redrawn = [(mod, data) for mod, data, (_, _, inner) in seen if inner >= REDRAWN]
        if not redrawn:
            continue
        icon = group * 1000 + (number - 1) * PER_SHEET + index
        winner, picture = redrawn[-1]
        for at in places:
            result[at:at + 16] = picture[at:at + 16]
        settled.update(places)
        # The same new picture from two mods, encoded twice, is no conflict.
        if any(sheet.cell(data, column, line, picture)[2] >= REDRAWN for _, data in redrawn[:-1]):
            conflicts.setdefault(tuple(mod for mod, _ in redrawn), []).append(icon)
        for mod, _, (worst, strong, inner) in seen:
            if inner >= REDRAWN or not worst:
                continue
            if strong:
                small.setdefault((winner, mod), []).append("%d (%d blocks)" % (icon, strong))
            else:
                encoded.setdefault((winner, mod), []).append((icon, worst))
    notes = []
    for (winner, mod), icons in encoded.items():
        one = len(icons) == 1
        notes.append("%s: %s %s %s's; %s changes %s no more than re-encoding does (at most %d of 255)" % (
            sheet_name, icon_list([i for i, _ in icons]), "stays" if one else "stay", winner, mod,
            "it" if one else "them", round(max(w for _, w in icons))))
    for (winner, mod), icons in small.items():
        notes.append("%s: %s %s %s's; what %s has there is left out, a few blocks that run over from its other icons or "
                     "are a small retouch" % (sheet_name, icon_list(icons), "stays" if len(icons) == 1 else "stay",
                                              winner, mod))
    return result, settled, list(conflicts.items()), notes


def icon_list(icons):
    return "icon%s %s" % ("" if len(icons) == 1 else "s", ", ".join(map(str, icons)))
