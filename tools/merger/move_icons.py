"""Two mods' new icons in one slot: runs before the merge and gives the earlier mod's icon a free slot, so both stay.

An icon id names a place on an icon sheet (merge_icons.py) and the large picture menu\\menu_knowledge_<id>.tpf. Only rows of
the item tables name it, so an icon moves together with its large picture and the icon number of its mod's items. Item ids
never change. An id the game's own items use is never moved: there two mods redraw one item's icon and the later one wins.

- Mods that give the id to the same item, or draw the same picture, belong together and move together. The last mod that
  uses the id keeps it.
- A drawing whose mod has no item for it (left over from a removed item) gives way to one that is used.
- A free slot is one on a sheet of the same group that is empty in the game and that no item uses, first one no mod draws
  in, then one that holds only a left-over drawing. The first place of a group is never used: items without an icon name
  it. Without a free slot the later mod's icon wins as before."""
import os
import re

from common import MergeError, PACKED, STORED, dcx_write
from merge_icons import CELL, PER_ROW, PER_SHEET, REDRAWN, _Sheet, is_icon_sheet
from merge_param import param_type, read_param
from merge_tpf import tpf_read, tpf_write
from merge_any import unpack
from together import UNREADABLE, _binder, _packed

SHEETS = "menu/common.tpf.dcx"
PARAMS = "param/gameparam/gameparam.parambnd.dcx"
ITEMS = {"EquipParamGoods": ("iconId",), "EquipParamWeapon": ("iconId",), "EquipParamAccessory": ("iconId",),
         "EquipParamProtector": ("iconIdM", "iconIdF"), "Magic": ("iconId",)}
GROUPS = (0, 1, 2, 5)  # goods, weapons, armour, chalices. Runes and gems (3, 4) are named by an offset: not moved.


class _Tables:
    """The icon numbers in a gameparam."""

    def __init__(self, data, paramdefs):
        self.data, (self.binder, self.files) = data, _binder(data)
        self.items, self.fields = {}, {}  # icon id -> {(table, row id)}, table -> its fields
        self.others = set()  # numbers in the icon fields of other tables (status icons and the like)
        for name, entry in self.files.items():
            table = name.rsplit(".", 1)[0]
            if not name.endswith(".param") or int.from_bytes(entry[3][0x0a:0x0c], "little") == 0:
                continue
            known = next((t for t in ITEMS if t.lower() == table), None)
            param = read_param(entry[3])
            layout = paramdefs.layout(param_type(entry[3]), param.size)
            if known:
                units = [layout.unit(field) for field in ITEMS[known]]
                if None in units:
                    raise MergeError("the icon numbers of %s cannot be read" % known)
                self.fields[name] = units
            else:
                units = [u for u in layout.units if "iconid" in u.name.lower() and "offset" not in u.name.lower()]
            for row_id, body, _ in param.rows if units else ():
                for unit in units:
                    icon = unit.value(int.from_bytes(body, "little"))
                    if known:
                        self.items.setdefault(icon, set()).add((known, row_id))
                    else:
                        self.others.add(icon)

    def renumbered(self, moves):
        for name, units in self.fields.items():
            param, changed = read_param(self.files[name][3]), False
            for i, (row_id, body, text) in enumerate(param.rows):
                value = new = int.from_bytes(body, "little")
                for unit in units:
                    icon = unit.value(value)
                    if icon in moves:
                        new = new & ~unit.mask | moves[icon] << unit.bit
                if new != value:
                    param.rows[i], changed = (row_id, new.to_bytes(len(body), "little"), text), True
            if changed:
                self.files[name][3] = param.write()
        return _packed(self.binder, self.data)


class _Pictures:
    """The icon sheets of a common.tpf."""

    def __init__(self, data):
        self.data, self.tpf = data, tpf_read(unpack(data)[0])
        self.sheets = {e[0].lower(): e for e in self.tpf["entries"] if is_icon_sheet(e[0], e[1], len(e[2]))}

    def packed(self, level):
        header = unpack(self.data)[1]
        payload = tpf_write(self.tpf)
        return dcx_write(payload, header, level) if header else payload


def _slot(icon):
    """(sheet name, column, line) of an icon id."""
    sheet, cell = divmod(icon % 1000, PER_SHEET)
    return "menu_icon_%02d%03d" % (icon // 1000, sheet + 1), cell % PER_ROW, cell // PER_ROW


def _large(icon):
    return "menu/menu_knowledge_%05d.tpf.dcx" % icon


def icon_files(key):
    """Whether moving icons can touch this game file."""
    return key in (SHEETS, PARAMS) or key.startswith("menu/menu_knowledge_")


class _Plan:
    def __init__(self, game, mods, paramdefs, read):
        self.game, self.mods, self.read = game, mods, read
        self.files = dict(mods)
        self.order = [mod for mod, _ in mods]
        self.pictures = {m: _Pictures(read(f[SHEETS][1])) for m, f in mods if SHEETS in f}
        self.moves = {m: {} for m in self.order}   # mod -> {icon id: its new id}
        self.left = {m: set() for m in self.order}  # mod -> ids whose left-over drawing goes
        self.lines, self.taken = [], set()
        self.base = self.tables = None
        if len(self.pictures) > 1 and game.path(SHEETS) and game.path(PARAMS):
            self.base = _Pictures(game.read(SHEETS))
            self.sheets = {n: _Sheet(e[2], e[1]) for n, e in self.base.sheets.items() if int(n[-5:-3]) in GROUPS}
            self.defs = paramdefs

    def data(self, mod, sheet):
        """A mod's sheet when it differs from the game's and has the game's size, else None."""
        entry, old = self.pictures[mod].sheets.get(sheet), self.base.sheets[sheet]
        return entry[2] if entry and entry[2] != old[2] and entry[1][8:16] == old[1][8:16] else None

    def drawn(self, mod, icon, base=None):
        """Whether `mod` draws this icon anew (against the game's sheet, or against the sheet `base`)."""
        sheet, column, line = _slot(icon)
        data = self.data(mod, sheet) if mod in self.pictures and sheet in self.sheets else None
        return data is not None and self.sheets[sheet].cell(data, column, line, base)[2] >= REDRAWN

    def clashes(self):
        """The ids two mods draw differently."""
        for name, sheet in sorted(self.sheets.items()):
            owners = [(m, d) for m in self.pictures for d in [self.data(m, name)] if d is not None]
            if len(owners) < 2:
                continue
            first = int(name[-5:-3]) * 1000 + (int(name[-3:]) - 1) * PER_SHEET
            for cell in range(min(PER_SHEET, sheet.down // CELL * PER_ROW)):
                places = self.places(first + cell)
                own = {m: [d[at:at + 16] for at in places] for m, d in owners}
                old = [sheet.original[at:at + 16] for at in places]
                own = {m: blocks for m, blocks in own.items() if blocks != old}
                if len(own) > 1 and len(set(map(tuple, own.values()))) > 1:
                    mods = [m for m in own if self.drawn(m, first + cell)]
                    if any(self.drawn(m, first + cell, self.data(mods[-1], name)) for m in mods[:-1]):
                        yield first + cell, mods

    def places(self, icon):
        sheet, column, line = _slot(icon)
        return [self.sheets[sheet].at(column * CELL + x, line * CELL + y) for y in range(CELL) for x in range(CELL)]

    def make(self, item_name):
        if self.base is None:
            return
        for icon, mods in self.clashes():
            if self.tables is None:
                self.game_table = _Tables(self.game.read(PARAMS), self.defs)
                self.tables = {m: _Tables(self.read(f[PARAMS][1]), self.defs) for m, f in self.mods if PARAMS in f}
            self.settle(icon, mods, item_name)

    def used(self, icon):
        return any(icon in t.items or icon in t.others for t in [self.game_table, *self.tables.values()])

    def settle(self, icon, drawers, item_name):
        if icon in self.game_table.items or any(icon in t.others for t in [self.game_table, *self.tables.values()]) \
                or any(m not in self.tables for m in drawers):  # a mod without item tables repaints another mod's icon
            return
        users = [m for m in self.order if m in self.tables and icon in self.tables[m].items]
        families = []  # mods that belong together, in the order of their last mod
        for mod in users:
            rows, sheet = self.tables[mod].items[icon], _slot(icon)[0]
            mine = [f for f in families if any(
                rows & self.tables[m].items[icon] or m in drawers and mod in drawers and
                not self.drawn(m, icon, self.data(mod, sheet)) for m in f)]
            families = [f for f in families if f not in mine] + [[m for f in mine for m in f] + [mod]]
        families = [f for f in families if any(m in drawers for m in f)]
        if not families:
            return
        for mod in drawers:
            if mod not in users:
                self.left[mod].add(icon)
                self.lines.append("INFO icon %d: %s's drawing is left out, none of its items uses it (%s's stays)" % (
                    icon, mod, families[-1][-1]))
        for family in families[:-1]:
            slot = self.free(icon)
            if slot is None:
                self.lines.append("INFO icon %d: no free slot for %s's icon" % (icon, " and ".join(family)))
                continue
            for mod in family:
                self.moves[mod][icon] = slot
            table, row = min(self.tables[family[-1]].items[icon])
            name = item_name(table, row)
            self.lines.append("INFO icon %d: %s and %s use it for different items: both kept, %s's%s goes to the free "
                              "slot %d" % (icon, " and ".join(family), families[-1][-1], " and ".join(family),
                                           " (%s)" % name if name else "", slot))

    def free(self, icon):
        """A slot for an icon on the sheets of its group; the drawings left over there go."""
        spare = None
        for name, sheet in sorted(self.sheets.items()):
            if int(name[-5:-3]) != icon // 1000:
                continue
            first = icon // 1000 * 1000 + (int(name[-3:]) - 1) * PER_SHEET
            for slot in range(first, first + min(PER_SHEET, sheet.down // CELL * PER_ROW)):
                if slot % 1000 == 0 or slot in self.taken or self.used(slot) or self.game.path(_large(slot)) or any(
                        max(sheet.decoded(sheet.original[at:at + 16])[3::4]) > 8 for at in self.places(slot)):
                    continue
                holders = [m for m in self.order if _large(slot) in self.files[m] or self.drawn(m, slot)]
                if not holders:
                    self.taken.add(slot)
                    return slot
                if spare is None and all(m in self.tables for m in holders):
                    spare = slot, holders
        if spare is None:
            return None
        self.taken.add(spare[0])
        for mod in spare[1]:
            self.left[mod].add(spare[0])
            self.lines.append("INFO icon %d: %s's drawing is left out, none of its items uses it" % (spare[0], mod))
        return spare[0]

    def rewritten(self, mod):
        """({file key: (path as spelled, bytes)}, the keys that go) of a mod with its icons moved."""
        moves, left, files = self.moves[mod], self.left[mod], self.files[mod]
        new, gone = {}, {_large(icon) for icon in [*moves, *left] if _large(icon) in files}
        if mod in self.pictures and (moves or left):
            pictures = self.pictures[mod]
            sheets = {n: bytearray(pictures.sheets[n][2]) for n in {_slot(i)[0] for i in [*moves, *moves.values(), *left]}
                      if n in pictures.sheets}
            for icon in [*left, *moves]:
                name, target = _slot(icon)[0], moves.get(icon)
                if name not in sheets:
                    continue
                own, old = self.places(icon), self.base.sheets[name][2]
                if target is not None and self.drawn(mod, icon):
                    if len(sheets.get(_slot(target)[0], b"")) != len(self.base.sheets[_slot(target)[0]][2]):
                        raise MergeError("%s has another sheet %s" % (mod, _slot(target)[0]))
                    picture = pictures.sheets[name][2]
                    for a, b in zip(own, self.places(target)):
                        sheets[_slot(target)[0]][b:b + 16] = picture[a:a + 16]
                for at in own:
                    sheets[name][at:at + 16] = old[at:at + 16]
            for name, data in sheets.items():
                pictures.sheets[name][2] = bytes(data)
            new[SHEETS] = files[SHEETS][0], pictures.packed(STORED)
        if moves and mod in self.tables:
            new[PARAMS] = files[PARAMS][0], self.tables[mod].renumbered(moves)
        for icon, target in moves.items():
            if _large(icon) in files:
                shown, path = files[_large(icon)]
                large = _Pictures(self.read(path))
                old, number = "%05d" % icon, "%05d" % target
                if [e[0].lower() for e in large.tpf["entries"]] != ["menu_knowledge_" + old]:
                    raise MergeError("%s names its picture otherwise" % shown)
                large.tpf["entries"][0][0] = large.tpf["entries"][0][0][:-5] + number
                new[_large(target)] = re.sub(old + r"(?=\.tpf)", number, shown), large.packed(PACKED)
        return new, gone


def move_icons(game, mods, paramdefs, folder, read, item_name):
    """`mods`: [(mod, {key: (path as spelled, file)})]. Returns (the mods, with the rewritten files kept in `folder`;
    log lines)."""
    try:
        plan = _Plan(game, mods, paramdefs, read)
        plan.make(item_name)
        written = {mod: plan.rewritten(mod) for mod, _ in mods if plan.moves[mod] or plan.left[mod]}
    except UNREADABLE as error:
        return mods, ["INFO icons two mods put in one slot stay there: %s" % error]
    out = []
    for number, (mod, files) in enumerate(mods):
        new, gone = written.get(mod, ({}, ()))
        files = {key: value for key, value in files.items() if key not in gone}
        for key, (shown, data) in new.items():
            path = os.path.join(folder, str(number), shown.replace("/", os.sep))
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(data)
            files[key] = (shown, path)
        out.append((mod, files))
    return out, plan.lines
