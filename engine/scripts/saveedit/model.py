"""SaveModel: read and edit the fields of one Bloodborne character save (userdata000N, 0x140000 bytes).

Pure Python, no GUI. Every offset here was pinned on the test saves (docs/party/save_layout.md has the
evidence); anything not pinned there is not in this file. Edits patch single fields inside a copy of the
file's bytes and never rebuild the file, so diff() against the original lists exactly the edited ranges.

Layout facts (name = the character name's UTF-16 field, 17 characters of 2 bytes, the last a 0):
  name        = end - size - 0x10C91 of the section table's first pair (header +0x0C {size, end})
  name - 0x68 vigor, -0x60 endurance, -0x50 strength, -0x48 skill, -0x40 bloodtinge, -0x38 arcane (u32;
              -0x58 is the unused third slot, 0)           level = sum(6 stats) - 50  (u32 at name - 0x18)
  name - 0x94 HP, -0x90 max HP, -0x8C base max HP; -0x88/-0x84/-0x80 the same trio from endurance (graph
              101, no bar in this game); -0x78 stamina, -0x74 max, -0x70 base max (u32)
              -0x14 Blood Echoes  -0x24 Insight  -0x04 remembered chr type (1 = summoned guest phantom mark)
              The game fills these trios only at character creation and level-up (eboot 0x14e63e8), never on
              load, so set_stat rewrites them for vigor and endurance (vitals_for).
  header +0x2C {offset, 8}: u32 NG cycle, u32 ending type at that offset
  inventory   = three lists: the normal one (u32 used count + 1984 x 16-byte entries) 0x1C4 bytes behind the
              name, then the saved key list and the summoned key list (u32 count + 64 entries each)
              entry {u32 handle, u32 item id (category << 28 | id), u32 count, u32 serial}; empty is
              {0, 0xFFFFFFFF, 0, 0}; weapons: id = base + 100 * reinforcement level
  event flags = the 150001-byte section (group key and bit: scripts/party_session._group_key)
  name + 34 gender (u8: 0 female, 1 male), + 35 voice (u8: 0 young, 1 mature, 2 aged), + 38 origin (u8: the
              CharaInitParam row 2000 + n, 0 Milquetoast .. 8 Waste of Skin)
  appearance  = "FACE" + 0xEB bytes, 34044 bytes behind the normal list's count
  storage box = the same three lists and closing counter as the inventory, 34284 bytes behind the normal list's
              count (the byte after the appearance is 0 on every save we have)
  gestures    = 30 u32 right behind the storage box's closing counter (name + 68544): display index << 16 |
              param id << 1 | learned; param id = goods id - 799 (docs/party/items.md 11). A gesture is no
              inventory item: the goods rows 800..822 only carry its name and icon.

The gender, voice, origin, appearance and storage box offsets are those of noxde's editor (offsets.json,
offsets.rs, appearance.rs), checked on our saves. Adding items (add_goods, add_gear) follows noxde's Bloodborne Save Editor (github.com/Noxde/Bloodborne-save-editor,
GPL-3.0; src-tauri/src/data_handling/inventory.rs, add_item and add_armor_or_weapon), ported to this layout:
the item instance table (file 0x54, 4096 slots) is a packed stream, so a weapon or armour record (60 bytes)
replaces an empty slot (8 bytes) and moves everything behind it 52 bytes up; the last 52 bytes of the file
fall off (not zero on any save we have, and noxde's editor does the same on every add). The section table in the header is left as it is (the game rewrites it on its
next save); the name is then found again from the face block that follows the inventory.
"""
import re
import struct

SLOT_SIZE = 0x140000
SAVE_VERSION = 0x41
NAME_BACK = 0x10C91
NAME_CHARS = 16
POOL_BYTES = 1200 * 125
FLAG_SECTION = POOL_BYTES + 1
NORMAL_ENTRIES = 1984
KEY_ENTRIES = 64
ENTRY = 16
FACE_BEHIND_NAME = 34044 + 0x1C4  # the "FACE" block of the appearance sits this far behind the name
GA_START = 0x54
GA_SLOTS = 4096
GA_SIZES = {0x80: 60, 0x90: 60, 0xC0: 40}
GEAR_DURABILITY = 0xC8
NORMAL_BEHIND_NAME = 0x1C4
EMPTY_ID = 0xFFFFFFFF
NO_SLOT = 0x80000000
STAT_NAMES = ("vigor", "endurance", "strength", "skill", "bloodtinge", "arcane")
STAT_BACK = {"vigor": 0x68, "endurance": 0x60, "strength": 0x50, "skill": 0x48, "bloodtinge": 0x40, "arcane": 0x38}
LEVEL_BASE = 50
LEVEL_BACK, ECHOES_BACK, INSIGHT_BACK, HP_BACK, PHANTOM_BACK = 0x18, 0x14, 0x24, 0x94, 4
CATEGORIES = {0: "weapon", 1: "armor", 2: "accessory", 4: "goods", 8: "gem"}
STORAGE = 4  # item section of the storage box's list (3 is the editor's "gem in a weapon slot")
FACE_BEHIND_NORMAL = 34044
FACE_BYTES = 0xEB
STORAGE_BEHIND_NORMAL = FACE_BEHIND_NORMAL + 4 + FACE_BYTES + 1
LISTS_BYTES = 4 + NORMAL_ENTRIES * ENTRY + 2 * (4 + KEY_ENTRIES * ENTRY)  # the three lists; their counter follows
GESTURES_BEHIND_NORMAL = STORAGE_BEHIND_NORMAL + LISTS_BYTES + 4
GESTURE_ENTRIES = 30
GESTURE_GOODS = range(800, 823)  # Point Forward .. League Oath; the table's last 7 entries are unused rows
# The flag a talk script sets with the gesture it teaches (gpu/shim/party/party_gestures.cpp, TeachFlag)
GESTURE_FLAGS = {**{g: 5940 + g for g in (804, 805, 806, 807, 809, 810, 811, 813, 814, 815, 816, 817, 818, 819, 820)},
                 822: 6770}
GENDER_AT, VOICE_AT, ORIGIN_AT = 34, 35, 38
CHARACTER_RANGES = {"gender": 2, "voice": 3, "origin": 9}

# CalcCorrectGraph rows the vitals follow: 100 (HP from vigor) and 101 (the endurance trio). They are read from
# the player's own gameparam (names.Catalogue.graphs: {row: (stageMaxVal[5], stageMaxGrowVal[5], adjPt_maxGrowVal[5])}).
GRAPH_ROWS = (100, 101)
VITALS_BACK = {"hp": 0x94, "fp": 0x88, "stamina": 0x78}  # each: current, max, base max (u32)


def _f32(x):
    return struct.unpack("<f", struct.pack("<f", x))[0]


def _graph(graph, x):
    """The game's CalcCorrectGraph lookup (eboot 0x1579240) in float32, truncated as the callers do.
    graph: one row, (stageMaxVal[5], stageMaxGrowVal[5], adjPt_maxGrowVal[5])."""
    stage, grow, adj = graph
    x = _f32(min(float(x), stage[4]))
    if x <= 0:
        return int(grow[0])
    lo = next(i for i in range(4) if x <= stage[i + 1])
    span, rise = _f32(stage[lo + 1] - stage[lo]), _f32(grow[lo + 1] - grow[lo])
    a = _f32(adj[lo])
    if a >= 0:
        v = _f32(grow[lo] + _f32(rise * _f32(_f32(_f32(x - stage[lo]) / span) ** a)))
    else:
        r = _f32(_f32(span - _f32(x - stage[lo])) / span)
        v = _f32(grow[lo] + _f32(rise * _f32(1.0 - _f32(r ** -a))))
    return int(min(max(v, min(grow[lo], grow[lo + 1])), max(grow[lo], grow[lo + 1])))


def _stamina(endurance):
    """Base max stamina (eboot 0x14e6420): 80 + 80 * (end / 40) ** 1.4, in 80..160, + (end - 40) / 59 * 10 above 40."""
    s = 80
    if endurance > 0:
        p = _f32(_f32(endurance / 40.0) ** _f32(1.4))
        v = int(_f32(_f32(_f32(80.0 * p) + 80.0) + 0.5))
        s = v if v < 80 else min(v, 160)
    if endurance >= 41:
        s += int(_f32(_f32((endurance - 40) / 59.0) * 10.0))
    return s


def vitals_for(stats, graphs=None):
    """{vital: base max} the game derives from the stats (character creation and level-up). HP and the
    endurance trio need the game's CalcCorrectGraph rows (graphs); without them only stamina is given."""
    graphs = graphs or {}
    out = {"stamina": _stamina(stats["endurance"])}
    if 100 in graphs:
        out["hp"] = _graph(graphs[100], stats["vigor"])
    if 101 in graphs:
        out["fp"] = _graph(graphs[101], stats["endurance"])
    return out

_GLOBAL_TYPES = {0: 0, 1: 1, 5: 2, 6: 3, 7: 4}
_MAP_TYPES = {1: 0, 5: 1, 6: 2, 7: 3, 9: 4}
_MAPS = [(21, 0), (21, 1), (22, 0), (23, 0), (24, 0), (24, 1), (24, 2), (25, 0), (26, 0), (27, 0), (28, 0),
         (29, 0), (32, 0), (33, 0), (34, 0), (35, 0), (36, 0)]


def _count_fits(count, used):
    """The normal list's count against its used entries. The game can write a count above them: when it drops an
    entry on load (a player's party run, an item a save editor added) it keeps the count it read and saves it
    again, and loads that file fine. Below the used entries, or past the list, the bytes are not an inventory.
    An item edit writes the true count back (_recount)."""
    return used <= count <= NORMAL_ENTRIES


class SaveFormatError(ValueError):
    pass


def group_key(fid):
    """The flag store group of a flag id (same rule as tools/party/save_decode.py), None if unmapped."""
    t, aa, b, z = fid // 10**7, (fid // 10**5) % 100, (fid // 10**4) % 10, (fid // 1000) % 10
    if fid < 10000:
        return z * 5
    if aa == 0 and b == 0 and t in _GLOBAL_TYPES:
        return _GLOBAL_TYPES[t] + z * 5
    if t not in _MAP_TYPES:
        return None
    if (aa, b) in _MAPS:
        mi = _MAPS.index((aa, b))
    elif aa == 40:
        mi = 11
    elif 41 <= aa <= 46 and b == 0:
        mi = 17 + aa - 41
    else:
        return None
    return z * 115 + 50 + 23 * _MAP_TYPES[t] + mi


class Item:
    """One inventory entry. slot: its index in its list; section: 0 normal, 1 saved keys, 2 summoned keys."""

    def __init__(self, section, slot, handle, iid, count, serial):
        self.section, self.slot, self.handle, self.iid, self.count, self.serial = section, slot, handle, iid, count, serial

    @property
    def category(self):
        return self.iid >> 28

    @property
    def kind(self):
        return CATEGORIES.get(self.category, f"cat{self.category}")

    @property
    def number(self):
        return self.iid & 0x0FFFFFFF

    @property
    def level(self):
        """Weapon reinforcement level (id = base + 100 * level), None for other items."""
        return (self.number % 10000) // 100 if self.category == 0 and self.number >= 1000000 else None

    def __repr__(self):
        return f"Item({self.kind} {self.number} x{self.count} slot {self.section}:{self.slot})"


class SaveModel:
    def __init__(self, data):
        if len(data) != SLOT_SIZE:
            raise SaveFormatError(f"{len(data)} bytes, expected {SLOT_SIZE}")
        self.orig = bytes(data)
        self.d = bytearray(data)
        if self.u32(0) != SAVE_VERSION:
            raise SaveFormatError(f"save version {self.u32(0):#x}, expected {SAVE_VERSION:#x}")
        size, end = struct.unpack_from("<II", self.d, 0x0C)
        header_name_at = end - size - NAME_BACK
        self.name_at = header_name_at
        if not self._plausible(header_name_at):
            # A file that gained a weapon or armour record (see the docstring) has its header behind the data:
            # take the name's place from the face block instead.
            face = bytes(self.d).find(b"FACE", 0xF000)
            if face > 0 and self._plausible(face - FACE_BEHIND_NAME):
                self.name_at = face - FACE_BEHIND_NAME
        self.shift = self.name_at - header_name_at
        self.header_name_at = header_name_at
        if not (0x100 <= self.name_at <= 0x40000):
            raise SaveFormatError("the character name is not where this save version keeps it")
        self.pool = self._find_pool() + self.shift
        self.normal_at = self.name_at + NORMAL_BEHIND_NAME
        self._check_inventory()

    def _moved(self, header_offset):
        """Where the data a header entry points at is now: the header was written before records were added to
        the instance table, so everything that lay behind the name area has moved by self.shift."""
        return header_offset + (self.shift if header_offset > self.header_name_at else 0)

    def _plausible(self, name_at):
        if not (0x100 <= name_at <= 0x40000):
            return False
        at = name_at + NORMAL_BEHIND_NAME
        if at + 4 + NORMAL_ENTRIES * ENTRY + 2 * (4 + KEY_ENTRIES * ENTRY) > SLOT_SIZE:
            return False
        used = sum(1 for k in range(NORMAL_ENTRIES) if not self._empty(at + 4 + k * ENTRY))
        return _count_fits(self.u32(at), used)

    # --- raw helpers -------------------------------------------------------------------------
    def u32(self, o):
        return struct.unpack_from("<I", self.d, o)[0]

    def _put(self, o, v):
        struct.pack_into("<I", self.d, o, v & 0xFFFFFFFF)

    def _find_pool(self):
        for i in range(0x0C, 0x200, 4):
            size, end = struct.unpack_from("<II", self.d, i)
            if size == FLAG_SECTION and size <= end <= SLOT_SIZE:
                return end - size
        raise SaveFormatError("no event flag section in the section table")

    def _check_inventory(self):
        n = self.u32(self.normal_at)
        used = sum(1 for k in range(NORMAL_ENTRIES) if not self._empty(self.normal_at + 4 + k * ENTRY))
        if not _count_fits(n, used) or self.normal_at + 4 + NORMAL_ENTRIES * ENTRY + 2 * (4 + KEY_ENTRIES * ENTRY) > SLOT_SIZE:
            raise SaveFormatError("the inventory is not where this save version keeps it")

    def _empty(self, o):
        return self.u32(o) == 0 and self.u32(o + 4) == EMPTY_ID

    @property
    def empty(self):
        """True for a slot without a character (all zero header)."""
        return not any(self.d[:16])

    # --- character -----------------------------------------------------------------------------
    @property
    def name(self):
        raw = bytes(self.d[self.name_at:self.name_at + 2 * (NAME_CHARS + 1)])
        end = next((i for i in range(0, len(raw), 2) if raw[i:i + 2] == b"\0\0"), len(raw))
        return raw[:end].decode("utf-16le", "replace")

    def set_name(self, name):
        name = name.rstrip("\0")
        raw = name.encode("utf-16le")
        if not name or len(raw) > 2 * NAME_CHARS or re.search(r"[\x00-\x1f]", name):
            raise ValueError(f"the name needs 1 to {NAME_CHARS} characters")
        self.d[self.name_at:self.name_at + 2 * (NAME_CHARS + 1)] = raw + bytes(2 * (NAME_CHARS + 1) - len(raw))

    def _field(self, back):
        return self.u32(self.name_at - back)

    @property
    def gender(self):
        return self.d[self.name_at + GENDER_AT]

    @property
    def voice(self):
        return self.d[self.name_at + VOICE_AT]

    @property
    def origin(self):
        return self.d[self.name_at + ORIGIN_AT]

    def set_character(self, field, value):
        """gender, voice or origin (CHARACTER_RANGES: how many values each has)."""
        at = {"gender": GENDER_AT, "voice": VOICE_AT, "origin": ORIGIN_AT}.get(field)
        if at is None or type(value) is not int or not 0 <= value < CHARACTER_RANGES[field]:
            raise ValueError(f"not a {field}")
        self.d[self.name_at + at] = value

    # --- appearance ----------------------------------------------------------------------------
    def _face_at(self):
        at = self.normal_at + FACE_BEHIND_NORMAL
        if bytes(self.d[at:at + 4]) != b"FACE":
            raise ValueError("the appearance is not where this save version keeps it")
        return at + 4

    @property
    def face(self):
        """The appearance block (FACE_BYTES bytes), None when the save keeps none at the known place."""
        try:
            at = self._face_at()
        except ValueError:
            return None
        return bytes(self.d[at:at + FACE_BYTES])

    def set_face(self, data):
        if not isinstance(data, (bytes, bytearray)) or len(data) != FACE_BYTES:
            raise ValueError(f"an appearance is {FACE_BYTES} bytes")
        at = self._face_at()
        self.d[at:at + FACE_BYTES] = data

    # --- gestures ------------------------------------------------------------------------------
    def _gesture_entries(self):
        """{goods id: offset of its entry}, None when the table does not check out."""
        at = self.normal_at + GESTURES_BEHIND_NORMAL
        if at + 4 * GESTURE_ENTRIES > SLOT_SIZE:
            return None
        out = {}
        for k in range(GESTURE_ENTRIES):
            v = self.u32(at + 4 * k)
            if v >= 0xFFFF0000 or (v & 0xFFFE) == 0xFFFE:
                continue  # empty
            param = (v & 0xFFFF) >> 1
            if not 1 <= param <= GESTURE_ENTRIES or v >> 16 >= 0x100 or 799 + param in out:
                return None
            out[799 + param] = at + 4 * k
        return out if all(g in out for g in GESTURE_GOODS) else None

    @property
    def gestures(self):
        """{goods id: learned} for the game's gestures, None when the save has no gesture table we can read."""
        entries = self._gesture_entries()
        return None if entries is None else {g: bool(self.u32(entries[g]) & 1) for g in GESTURE_GOODS}

    def set_gesture(self, goods, on=True):
        """Learn or forget a gesture the way a talk script teaches it: bit 0 of its entry and its taught flag
        (cleared with the bit, so the one who teaches it offers it again)."""
        entries = self._gesture_entries()
        if entries is None or goods not in GESTURE_GOODS:
            raise ValueError("not a gesture of this save")
        self._put(entries[goods], (self.u32(entries[goods]) & ~1) | bool(on))
        flag = GESTURE_FLAGS.get(goods)
        if flag is not None and self.flag(flag) is not None:
            self.set_flag(flag, bool(on))

    @property
    def stats(self):
        return {k: self._field(STAT_BACK[k]) for k in STAT_NAMES}

    @property
    def level(self):
        return self._field(LEVEL_BACK)

    @staticmethod
    def level_for(stats):
        return sum(stats.values()) - LEVEL_BASE

    def set_stat(self, stat, value, graphs=None):
        """Set one stat (1..99) and the level that follows from the stats (the level is not editable).
        Vigor and endurance also refill the health / stamina trios the way a level-up does: the game reads
        them from the save and recomputes them only on its next level-up. graphs: the game's CalcCorrectGraph
        rows (names.Catalogue.graphs); without them health and the endurance trio are left as they are."""
        if stat not in STAT_BACK:
            raise KeyError(stat)
        if not 1 <= int(value) <= 99:
            raise ValueError("a stat is 1 to 99")
        changed = self.stats[stat] != int(value)  # the launcher sends all six stats: same value, same save
        self._put(self.name_at - STAT_BACK[stat], int(value))
        self._put(self.name_at - LEVEL_BACK, self.level_for(self.stats))
        if changed and stat in ("vigor", "endurance"):
            for vital, base in vitals_for(self.stats, graphs).items():
                if (vital == "hp") == (stat == "vigor"):
                    for k in range(3):
                        self._put(self.name_at - VITALS_BACK[vital] + 4 * k, base)

    @property
    def hp(self):
        return self._field(HP_BACK), self._field(HP_BACK - 4)

    @property
    def echoes(self):
        return self._field(ECHOES_BACK)

    def set_echoes(self, v):
        if not 0 <= int(v) <= 0x7FFFFFFF:
            raise ValueError("Blood Echoes 0 to 2147483647")
        self._put(self.name_at - ECHOES_BACK, int(v))

    @property
    def insight(self):
        return self._field(INSIGHT_BACK)

    def set_insight(self, v):
        if not 0 <= int(v) <= 9999:
            raise ValueError("Insight 0 to 9999")
        self._put(self.name_at - INSIGHT_BACK, int(v))

    @property
    def play_ms(self):
        return self.u32(8)

    # --- NG cycle -------------------------------------------------------------------------------
    def _ng_at(self):
        off, size = struct.unpack_from("<II", self.d, 0x2C)
        if size != 8 or not 0x54 <= off <= SLOT_SIZE - 8:
            raise SaveFormatError("no NG cycle block")
        return self._moved(off)

    @property
    def ng_cycle(self):
        return self.u32(self._ng_at())

    def set_ng_cycle(self, v):
        if not 0 <= int(v) <= 99:
            raise ValueError("NG cycle 0 to 99")
        self._put(self._ng_at(), int(v))

    # --- party -----------------------------------------------------------------------------------
    @property
    def phantom_mark(self):
        """The remembered chr type: 1 = this save was last written as a summoned guest (own-world soft lock)."""
        return self._field(PHANTOM_BACK)

    def repair_phantom_mark(self):
        self._put(self.name_at - PHANTOM_BACK, 0)

    @property
    def world_empty(self):
        """True: written in another player's world (three empty world-state blocks, no LCED)."""
        a, an = struct.unpack_from("<II", self.d, 0x3C)
        a = self._moved(a)
        return an == 12 and not any(self.d[a:a + 12]) if 0x54 <= a <= SLOT_SIZE - 12 else False

    # --- inventory --------------------------------------------------------------------------------
    def _section_at(self, section):
        if section == 0:
            return self.normal_at, NORMAL_ENTRIES
        if section == STORAGE:
            return self.normal_at + STORAGE_BEHIND_NORMAL, NORMAL_ENTRIES
        base = self.normal_at + 4 + NORMAL_ENTRIES * ENTRY
        return base + (section - 1) * (4 + KEY_ENTRIES * ENTRY), KEY_ENTRIES

    @property
    def has_storage(self):
        """True when the storage box's list checks out (its count fits its entries)."""
        at, n = self._section_at(STORAGE)
        if at + LISTS_BYTES + 4 > SLOT_SIZE:
            return False
        return _count_fits(self.u32(at), sum(1 for k in range(n) if not self._empty(at + 4 + k * ENTRY)))

    def items(self, sections=(0, 1, 2)):
        out = []
        for sec in sections:
            if sec == STORAGE and not self.has_storage:
                continue
            at, n = self._section_at(sec)
            for k in range(n):
                o = at + 4 + k * ENTRY
                if not self._empty(o):
                    h, iid, c, s = struct.unpack_from("<IIII", self.d, o)
                    out.append(Item(sec, k, h, iid, c, s))
        return out

    def _item_off(self, item):
        at, n = self._section_at(item.section)
        return at + 4 + item.slot * ENTRY

    def _recount(self, section):
        at, n = self._section_at(section)
        self._put(at, sum(1 for k in range(n) if not self._empty(at + 4 + k * ENTRY)))

    def set_count(self, item, count, maximum=None):
        count = int(count)
        if count < 1 or count > (maximum or 0x7FFFFFFF):
            raise ValueError(f"the count is 1 to {maximum or 0x7FFFFFFF}")
        o = self._item_off(item)
        if self.u32(o + 4) != item.iid:
            raise ValueError("the item list changed")
        self._put(o + 8, count)
        item.count = count

    def remove(self, item):
        o = self._item_off(item)
        if self.u32(o + 4) != item.iid:
            raise ValueError("the item list changed")
        self.d[o:o + ENTRY] = struct.pack("<IIII", 0, EMPTY_ID, 0, 0)
        self._recount(item.section)

    def set_weapon_level(self, item, level, valid_ids=None, slot_shapes=None):
        """Weapon reinforcement: id = base + 100 * level. valid_ids (the game's EquipParamWeapon ids) is
        required: a level without a param row would crash the game. slot_shapes(id) -> the five gem slot shapes
        of that level (Catalogue.weapon_slots): the game opens a weapon's slots only when it reinforces it, and
        keeps whatever the save holds, so a level raised here opens them here. None (a weapon the game's
        WeaponGenParam does not list, e.g. a mod's): the slots stay as they are."""
        if item.level is None:
            raise ValueError("this weapon has no reinforcement levels")
        if valid_ids is None:
            raise ValueError("the game's weapon list is needed to change a level")
        base = item.number - (item.number % 10000) // 100 * 100
        new = base + 100 * int(level)
        if new not in valid_ids:
            raise ValueError(f"this weapon has no level {level}")
        record = self._ga_record(item.handle)  # the game reads the id from here too; checked before anything is written
        shapes = slot_shapes(new) if slot_shapes else None
        if shapes:
            for k, shape in enumerate(shapes):
                if shape == NO_SLOT and self.u32(record + 24 + 8 * k):
                    raise ValueError("a gem sits in a slot this level does not have: take it out first")
        o = self._item_off(item)
        self._put(o + 4, (0 << 28) | new)
        self._put(record + 4, new)
        if shapes:
            for k, shape in enumerate(shapes):
                self._put(record + 20 + 8 * k, shape)
        item.iid = new

    # --- adding items --------------------------------------------------------------------------------------
    def _second_counter(self, section=0):
        """The u32 right behind the key lists; it grows by one with every entry added to the inventory (section 0)
        or the storage box (STORAGE)."""
        return self._section_at(section)[0] + LISTS_BYTES

    def has_item(self, category, number, section=0):
        return any(i.category == category and i.number == number for i in self.items((section,)))

    def _free_entry(self, section=0):
        if section not in (0, STORAGE) or (section == STORAGE and not self.has_storage):
            raise ValueError("items are added to the inventory or the storage box")
        at = self._section_at(section)[0] + 4
        for k in range(NORMAL_ENTRIES):
            if self._empty(at + k * ENTRY):
                return at + k * ENTRY
        raise ValueError("the storage box is full" if section == STORAGE else "the inventory is full")

    def _put_entry(self, o, handle, iid, count, sort_id=None):
        """sort_id (goods) sets the entry's menu index the way the game writes it: sortId << 12 | (slot + 64), the
        slot counted in the game's unified inventory (64 key entries first); the counter behind the key lists
        becomes the highest of those slots. An entry with index 0 is kept and counted but the menu never lists it."""
        section = STORAGE if o >= self._section_at(STORAGE)[0] else 0  # the storage box lies behind the inventory
        tail, slot = self._second_counter(section), (o - self._section_at(section)[0] - 4) // ENTRY
        index = 0 if sort_id is None else sort_id << 12 | (slot + KEY_ENTRIES)
        self.d[o:o + ENTRY] = struct.pack("<IIII", handle, iid, count, index)
        self._recount(section)
        self._put(tail, self.u32(tail) + 1 if sort_id is None else max(self.u32(tail), slot + KEY_ENTRIES))

    def add_goods(self, number, count, sort_id=None, section=0):
        """A consumable, material, key item or chalice. valid_ids is the caller's check (the game's goods list);
        an item the inventory already holds is edited with set_count, not added twice. sort_id is the goods row's
        sortId (the Catalogue has it); without it the entry gets index 0 and is not listed by the game's menu."""
        count = int(count)
        if not 1 <= count <= 999:
            raise ValueError("the count is 1 to 999")
        if not 0 < number < 0x10000000:
            raise ValueError("not an item id")
        if number in GESTURE_GOODS:
            raise ValueError("a gesture is learned, not held: set_gesture")
        if self.has_item(4, number, section):
            raise ValueError("this list already holds the item; change its count")
        if sort_id is not None and not 0 <= sort_id < 1 << 20:
            raise ValueError("not a sort id")
        self._put_entry(self._free_entry(section), 0xB0000000 | number, 0x40000000 | number, count, sort_id)

    def _ga_walk(self):
        """(offset of the first empty slot or None, highest handle number) over the instance table's slots."""
        o, first, top = GA_START, None, 0
        for _ in range(GA_SLOTS):
            if o + 8 > self.name_at:
                raise ValueError("the item instance table does not check out")
            kind = self.d[o + 3]
            if kind == 0:
                first = o if first is None else first
                o += 8
                continue
            if kind not in GA_SIZES:
                raise ValueError("the item instance table does not check out")
            top = max(top, struct.unpack_from("<H", self.d, o)[0])
            o += GA_SIZES[kind]
        return first, top

    def _ga_record(self, handle):
        """Offset of the instance table record with this handle (a weapon or armour piece)."""
        o = GA_START
        for _ in range(GA_SLOTS):
            if o + 8 > self.name_at:
                break
            kind = self.d[o + 3]
            if kind == 0:
                o += 8
                continue
            if kind not in GA_SIZES:
                break
            if self.u32(o) == handle:
                return o
            o += GA_SIZES[kind]
        raise ValueError("the weapon is not in the item instance table")

    def add_gear(self, category, number, slot_shapes=None, section=0):
        """A weapon (category 0) or armour piece (1). Its five gem slots are slot_shapes (the shapes of that
        weapon id the game opens, Catalogue.weapon_slots), closed when not given. The caller validates the id."""
        if category not in (0, 1) or not 0 < number < 0x10000000:
            raise ValueError("not a weapon or armour id")
        shapes = list(slot_shapes) if category == 0 and slot_shapes else [NO_SLOT] * 5
        if len(shapes) != 5:
            raise ValueError("a weapon has five gem slots")
        entry = self._free_entry(section)  # fails before anything moves
        first, top = self._ga_walk()
        if first is None or top >= 0xFFFF:
            raise ValueError("the save has no free item slot")
        handle = (0x90800000 if category == 1 else 0x80800000) | (top + 1)
        iid = (0x10000000 if category == 1 else 0) | number
        record = struct.pack("<5I", handle, iid, GEAR_DURABILITY, 0, 1) + b"".join(struct.pack("<2I", s, 0) for s in shapes)
        assert len(record) == 60
        self._insert_instance(first, entry, record, handle, iid)

    def copy_gem(self, source_at):
        """A loose copy of the gem or rune record at this offset, with its own handle. Copying keeps the type, shape
        and hidden effects the game wrote, which a new record would have to guess."""
        if self.d[source_at + 3] != 0xC0:
            raise ValueError("not a gem record")
        entry = self._free_entry()  # fails before anything moves
        first, top = self._ga_walk()
        if first is None or top >= 0xFFFF:
            raise ValueError("the save has no free item slot")
        handle = 0xC0800000 | (top + 1)
        record = struct.pack("<I", handle) + bytes(self.d[source_at + 4:source_at + 40])
        self._insert_instance(first, entry, record, handle, self.u32(source_at + 4))
        return handle

    def add_gem(self, gen, gem_type, shape, effects):
        """A new loose blood gem (type 1) or rune (type 2). The caller picks a GemGen row that fits the shape and
        checks the effects (Catalogue.blood_gem_gen / caryll_runes); this lays the record out like copy_gem's."""
        if gem_type not in (1, 2) or not 1 <= len(effects) <= 6 or not 0 < gen < 0x10000000:
            raise ValueError("not a gem or rune")
        entry = self._free_entry()  # fails before anything moves
        first, top = self._ga_walk()
        if first is None or top >= 0xFFFF:
            raise ValueError("the save has no free item slot")
        handle = 0xC0800000 | (top + 1)
        record = struct.pack("<10I", handle, 0x80000000 | gen, gem_type, shape, *(list(effects) + [0xFFFFFFFF] * (6 - len(effects))))
        self._insert_instance(first, entry, record, handle, 0x80000000 | gen)
        return handle

    def _insert_instance(self, first, entry, record, handle, iid):
        """Put a record in the empty slot at first and its inventory entry at entry. The file keeps its size: the
        data behind the slot moves up and the same number of bytes leaves the end."""
        grow = len(record) - 8  # the record replaces an 8-byte empty slot
        self.d[first:first + 8] = record
        del self.d[-grow:]
        self.name_at += grow
        self.normal_at += grow
        self.pool += grow
        self.shift += grow
        self._put_entry(entry + grow, handle, iid, 1)

    def duplicate_keys(self):
        """Goods ids that have a stack in both key lists, or twice in one."""
        seen, dup = {}, set()
        for it in self.items((1, 2)):
            seen[it.number] = seen.get(it.number, 0) + 1
        return sorted(i for i, n in seen.items() if n > 1)

    def merge_duplicate_keys(self):
        """Keep one stack per key item: the saved list's (else the first); the others are emptied."""
        done = []
        for number in self.duplicate_keys():
            stacks = sorted((i for i in self.items((1, 2)) if i.number == number), key=lambda i: i.section)
            for extra in stacks[1:]:
                self.remove(extra)
            done.append(number)
        return done

    # --- event flags -----------------------------------------------------------------------------
    def flag(self, fid):
        k = group_key(fid)
        if k is None:
            return None
        return bool(self.d[self.pool + k * 125 + (fid % 1000) // 8] & (0x80 >> (fid % 8)))

    def set_flag(self, fid, on=True):
        k = group_key(fid)
        if k is None:
            raise ValueError(f"flag {fid} has no place in the save")
        o = self.pool + k * 125 + (fid % 1000) // 8
        bit = 0x80 >> (fid % 8)
        self.d[o] = (self.d[o] | bit) if on else (self.d[o] & ~bit & 0xFF)

    # --- output ------------------------------------------------------------------------------------
    def to_bytes(self):
        return bytes(self.d)

    def diff(self):
        """[(start, end)] byte ranges that differ from the file as opened."""
        out, start = [], None
        o, d = self.orig, self.d
        for i in range(SLOT_SIZE):
            if o[i] != d[i]:
                if start is None:
                    start = i
            elif start is not None:
                out.append((start, i))
                start = None
        if start is not None:
            out.append((start, SLOT_SIZE))
        return out
