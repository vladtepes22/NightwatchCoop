"""JSON interface to the save editor library; no GUI dependencies."""
import argparse
import base64
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path
import sys

from saveedit import flagsdata, icons, instances, names, store
from saveedit.model import GESTURE_GOODS, STORAGE
from save_editor import _update_party_characters


COMMANDS = ("slots", "show", "apply", "backups", "restore", "effects", "gem_preview", "gem_icons", "catalog")


def running_games():
    """Fail closed if the Windows process snapshot cannot be inspected."""
    if os.name != "nt":
        raise OSError("process inspection requires Windows")

    class Entry(ctypes.Structure):
        _fields_ = [("size", wintypes.DWORD), ("usage", wintypes.DWORD),
                    ("pid", wintypes.DWORD), ("heap", ctypes.c_size_t),
                    ("module", wintypes.DWORD), ("threads", wintypes.DWORD),
                    ("parent", wintypes.DWORD), ("priority", wintypes.LONG),
                    ("flags", wintypes.DWORD), ("name", wintypes.WCHAR * 260)]

    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
    kernel.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
    kernel.Process32FirstW.argtypes = [wintypes.HANDLE, ctypes.POINTER(Entry)]
    kernel.Process32NextW.argtypes = [wintypes.HANDLE, ctypes.POINTER(Entry)]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    snapshot = kernel.CreateToolhelp32Snapshot(2, 0)
    if snapshot == ctypes.c_void_p(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        entry = Entry()
        entry.size = ctypes.sizeof(entry)
        if not kernel.Process32FirstW(snapshot, ctypes.byref(entry)):
            raise ctypes.WinError(ctypes.get_last_error())
        found = []
        while True:
            if entry.name.lower() in ("bb-probe.exe", "bb-start.exe"):
                found.append(entry.pid)
            if not kernel.Process32NextW(snapshot, ctypes.byref(entry)):
                if ctypes.get_last_error() != 18:  # ERROR_NO_MORE_FILES
                    raise ctypes.WinError(ctypes.get_last_error())
                break
        return found
    finally:
        kernel.CloseHandle(snapshot)


def revision(model):
    return hashlib.sha256(model.orig).hexdigest()


def flag_rows(catalogue, model):
    """[(id, kind, group, label)] of the flags the editor offers for this save, in display order."""
    rows = [(f, "boss", g, label) for f, g, label in flagsdata.bosses(catalogue)]
    rows += [(f, "lamp", g, label) for f, g, label in flagsdata.lamps(catalogue)]
    rows += [(f, "ending", g, label) for f, g, label in flagsdata.endings()]
    if model.flag(flagsdata.ENDING_WAITING):  # only ever cleared: the game sets it when an ending has played
        rows.append((flagsdata.ENDING_WAITING, "ending", "Endings", "Ending waiting at the Doll (clear it to fight the last bosses again)"))
    return [(f, kind, group, label.removesuffix(f" [{f}]")) for f, kind, group, label in rows if model.flag(f) is not None]


def max_level(catalogue, item):
    """Highest reinforcement level the game has a row for, None when the item or the game list is unknown."""
    ids = catalogue.valid_ids(0)
    if item.level is None or not ids:
        return None
    base = item.number - item.level * 100
    return max((lv for lv in range(item.level + 11) if base + 100 * lv in ids), default=None)


# Weapon rows the game keeps in every inventory and never shows: 1000 holds the Memory Altar's runes and
# oath in its slots, 1000000 (Bare Fists) fills the empty hand slots. Never listed, never editable.
PLACEHOLDERS = {(0, 1000), (0, 1000000)}
SOCKETED = 3  # item section of a gem sitting in a weapon slot (not in the inventory lists)
GEM_EFFECTS = 3
RUNE_CATEGORY = 8  # catalog only: a rune is added through add_gems, not "add"
MOD_CATEGORY = 9  # catalog only: the items the Nocturne mod adds (each row names its own category)
GESTURE_CATEGORY = 10  # catalog only: the game's gestures; one is learned through "gestures", never added as an item
ADD_CATEGORIES = (0, 1, 4)  # weapons, armour, goods: what "add item" offers (gems and runes are copied: copy_gems)
ADD_MAX_COUNT = 99
# The storage box takes 600 (EquipParamGoods.maxRepositoryNum) of the two goods the game refills from it.
STORED_REFILLS = (900, 1000)  # Quicksilver Bullets, Blood Vials
STORED_REFILLS_MAX = 600
LISTED = (0, 1, 2, STORAGE)  # the item lists the editor shows: inventory, the two key lists, the storage box


def add_max_count(number, storage):
    return STORED_REFILLS_MAX if storage and number in STORED_REFILLS else ADD_MAX_COUNT


def is_gesture(category, number):
    """The goods rows that only name a gesture: never held, so never offered as an item (model.set_gesture)."""
    return category == 4 and number in GESTURE_GOODS


def catalog(catalogue, request, game, cache):
    """[{number, name, icon}] of the items the editor can add, filtered by name or id (nothing is written)."""
    if isinstance(request, dict) and request.get("category") == RUNE_CATEGORY:
        return rune_catalog(catalogue, str(request.get("text", ""))[:60].lower(), game, cache)
    if isinstance(request, dict) and request.get("category") == MOD_CATEGORY:
        found = catalogue.search_mod_items(str(request.get("text", ""))[:60])
        wanted = {catalogue.icon(c, n) for c, n, _ in found} - {None}
        runes = catalogue.mod_runes(str(request.get("text", ""))[:60])  # its new runes too, as the rune list adds them
        wanted |= {catalogue.gem(g, s, [e])[1] for g, e, s, _ in runes} - {None}
        paths = icons.ensure(game, cache, wanted) if game and wanted else {}
        return ([dict(number=n, name=name, icon=paths.get(catalogue.icon(c, n)), category=c) for c, n, name in found]
                + [dict(number=e, name=name, icon=paths.get(catalogue.gem(g, s, [e])[1]), category=RUNE_CATEGORY, shape=s)
                   for g, e, s, name in runes])
    if isinstance(request, dict) and request.get("category") == GESTURE_CATEGORY:
        text = str(request.get("text", ""))[:60]
        found = [(n, name) for n, name in catalogue.search(4, text) if is_gesture(4, n) and catalogue.name(4, n)]
        wanted = {catalogue.icon(4, n) for n, _ in found} - {None}
        paths = icons.ensure(game, cache, wanted) if game and wanted else {}
        return [dict(number=n, name=name, icon=paths.get(catalogue.icon(4, n))) for n, name in found]
    if not isinstance(request, dict) or request.get("category") not in ADD_CATEGORIES:
        raise ValueError("expected a category: 0 weapon, 1 armor, 4 goods, 8 rune, 10 gesture")
    category, text = request["category"], str(request.get("text", ""))[:60]
    rows = [(n, name) for n, name in catalogue.search(category, text)
            if catalogue.name(category, n) is not None and catalogue.fallback_name(category, n) is None
            and (category, n) not in PLACEHOLDERS and not is_gesture(category, n)]
    # The whole list: a cap of 60 rows hid every later weapon from the list (the search still found it).
    wanted = {catalogue.icon(category, n) for n, _ in rows} - {None}
    paths = icons.ensure(game, cache, wanted) if game and wanted else {}
    return [dict(number=n, name=name, icon=paths.get(catalogue.icon(category, n))) for n, name in rows]


def rune_catalog(catalogue, text, game, cache):
    """[{number, name, icon, shape}] of the game's Caryll and oath runes the editor can add (a mod's runes are in the Nocturne
    list only); number is the rune's effect id."""
    rows = []
    for gen, effect, shape in catalogue.caryll_runes():
        name, icon, _ = catalogue.gem(gen, shape, [effect])
        if name is not None and gen not in catalogue.mod_gem_rows and (not text or text in name.lower() or text == str(effect)):
            rows.append((effect, name, icon, shape))
    # The game's rune list is fixed and short (73 rows), and the oath runes come last.
    paths = icons.ensure(game, cache, {r[2] for r in rows} - {None}) if game and rows else {}
    return [dict(number=e, name=n, icon=paths.get(i), shape=s) for e, n, i, s in rows]


def add_gems(model, catalogue, adds):
    """New loose blood gems ({"type": 1, "shape", "effects"}) and Caryll runes ({"type": 2, "effect"})."""
    if not isinstance(adds, list) or len(adds) > 50:
        raise ValueError("expected up to 50 gems or runes to add")
    runes = {e: (g, s) for g, e, s in catalogue.caryll_runes()}
    texts = {e for e, _ in catalogue.effects_for(0)}
    for change in adds:
        if isinstance(change, dict) and change.get("type") == 2 and set(change) == {"type", "effect"}:
            if change["effect"] not in runes or type(change["effect"]) is not int:
                raise ValueError("the game has no such rune")
            gen, shape = runes[change["effect"]]
            model.add_gem(gen, 2, shape, catalogue.rune_effects(gen))  # all the row's fixed effects, as the game
        elif isinstance(change, dict) and change.get("type") == 1 and set(change) == {"type", "shape", "effects"}:
            effects, shape = change["effects"], change["shape"]
            gen = catalogue.blood_gem_gen(shape) if shape in catalogue.ADD_SHAPES else None
            if (gen is None or not isinstance(effects, list) or not 1 <= len(effects) <= GEM_EFFECTS
                    or not all(type(e) is int and e in texts for e in effects)):
                raise ValueError("an effect or the shape does not fit a new blood gem")
            model.add_gem(gen, 1, shape, effects)
        else:
            raise ValueError("invalid gem or rune to add")


def gem_sort(gem, catalogue):
    """The GemeffectParam sort category a gem's effects come from: 0 blood gem, 1 Caryll rune, 2 oath rune."""
    if gem.type == 1:
        return 0
    first = catalogue.effect(gem.effects[0]) if gem.effects else None
    return first[3] if first else None


def gem_view(gem, catalogue):
    name, icon, cursed = catalogue.gem(gem.gen, gem.shape, gem.effects)
    return name, icon, dict(handle=gem.handle, gen=gem.gen, type=gem.type, shape=gem.shape, sort=gem_sort(gem, catalogue),
                            cursed=cursed, effects=[dict(id=e, text=catalogue.effect_text(e)) for e in gem.effects])


def describe(model, catalogue, icon_paths=lambda ids: {}):
    flags = [dict(id=f, kind=kind, group=group, label=label, on=all(model.flag(x) for x in flagsdata.flag_group(f, catalogue)))
             for f, kind, group, label in flag_rows(catalogue, model)]
    table = instances.read(model)
    gems = table.gems if table else {}
    rows = []
    for i in model.items(LISTED):
        if (i.category, i.number) in PLACEHOLDERS:
            continue
        row = dict(section=i.section, slot=i.slot, kind=i.kind, number=i.number,
                   name=catalogue.name(i.category, i.number), count=i.count, level=i.level,
                   max_level=max_level(catalogue, i), icon=catalogue.icon(i.category, i.number))
        if i.category == 0:
            row["hand"] = catalogue.weapon_hand(i.number)
        if i.category == 8 and i.handle in gems:
            row["name"], row["icon"], row["gem"] = gem_view(gems[i.handle], catalogue)
        elif i.category == 0 and table and table.weapons.get(i.handle):
            row["sockets"] = [dict(shape=shape, gem=gem_view(gems[h], catalogue)[0] if h else None)
                              for shape, h in table.weapons[i.handle]]
        rows.append(row)
    if table:
        # Only weapons in the inventory: a save also keeps stale weapon records (13 Memory Altar copies on a
        # level 90 save), whose gems the game no longer shows.
        owned = {i.handle for i in model.items((0,)) if i.category == 0}
        held = sorted((g, w) for g, w in table.socketed().items() if w in owned)
        for k, (gh, wh) in enumerate(held):
            name, icon, gem = gem_view(gems[gh], catalogue)
            weapon = table.weapon_ids.get(wh)
            gem["socketed_in"] = dict(number=weapon, name=catalogue.name(0, weapon) if weapon else None)
            rows.append(dict(section=SOCKETED, slot=k, kind="gem", number=gems[gh].gen, name=name, count=1,
                             level=None, max_level=None, icon=icon, gem=gem, locked=True))
    paths = icon_paths({r["icon"] for r in rows if r["icon"]})
    for r in rows:
        r["icon"] = paths.get(r["icon"])
    learned = model.gestures
    gestures = [dict(id=g, name=catalogue.name(4, g) or str(g), icon=catalogue.icon(4, g), on=on)
                for g, on in (learned or {}).items() if catalogue.name(4, g)]
    paths = icon_paths({g["icon"] for g in gestures if g["icon"]}) if gestures else {}
    for g in gestures:
        g["icon"] = paths.get(g["icon"])
    face = model.face
    return dict(revision=revision(model), character=dict(name=model.name, stats=model.stats,
                level=model.level, echoes=model.echoes, insight=model.insight, ng_cycle=model.ng_cycle,
                gender=model.gender, voice=model.voice, origin=model.origin,
                face=base64.b64encode(face).decode("ascii") if face else None),
                items=rows,
                storage=bool(model.has_storage),
                gestures=gestures,
                flags=flags,
                moon=flagsdata.moon_phase(model),
                findings=dict(phantom=bool(model.phantom_mark),
                              gesture_items=[catalogue.name(4, i.number) or str(i.number) for i in gesture_items(model)],
                              duplicate_keys=[catalogue.name(4, n) or str(n) for n in model.duplicate_keys()],
                              world_empty=bool(model.world_empty)))


def gesture_items(model):
    """Gesture goods rows held as items (an older editor added them; using one in game plays a broken effect)."""
    return [i for i in model.items(LISTED) if is_gesture(i.category, i.number)]


def repair_gesture_items(model):
    """Each gesture held as an item becomes a learned gesture and leaves the lists."""
    for item in gesture_items(model):
        if model.gestures is not None:
            model.set_gesture(item.number, True)
        model.remove(item)


REPAIRS = ("phantom", "duplicate_keys", "gesture_items")


def mods_stamp(args):
    """What says the enabled mods may have changed: the mods config file, the Mods folder (a mod added, removed or
    renamed) and the files the editor reads from the enabled mods (a mod updated in place), by modification time and
    size."""
    stamp = []
    sources = names.mod_source_files(args.mods, args.mods_config) if args.mods else []
    for path in (args.mods_config, args.mods, *sources):
        try:
            st = os.stat(path) if path else None
            stamp.append((str(path), st.st_mtime_ns, st.st_size) if st else (str(path), None))
        except OSError:
            stamp.append((str(path), None))
    return tuple(stamp)


def mod_data(args, catalogue, catalogues=None):
    """The enabled mods' items, gem and rune rows and bosses. Reading them parses the mods' params and events (about a second); the worker
    keeps them with its catalogue (in `catalogues`) and reads them again only when mods_stamp changes."""
    key = ("mods", str(args.user), str(args.game))
    stamp = mods_stamp(args)
    kept = catalogues.get(key) if catalogues is not None else None
    if kept is not None and kept[0] == stamp and kept[1] is catalogue:
        return kept[2], kept[3], kept[4]
    items = names.read_mod_items(args.game, args.mods, args.mods_config)
    gems = names.read_mod_gems(args.game, args.mods, args.mods_config)
    bosses = names.read_mod_bosses(args.game, args.mods, args.mods_config, catalogue.progress)
    if catalogues is not None:
        catalogues[key] = (stamp, catalogue, items, bosses, gems)
    return items, bosses, gems


def execute(args, edit=None, running=running_games, catalogues=None):
    user, kind = args.user, args.kind
    if args.command == "slots":
        return [dict(slot=r["slot"], name=r["name"], level=r["level"],
                     echoes=store.open_slot(user, kind, r["slot"]).echoes)
                for r in store.list_slots(user, kind)]
    if args.command == "backups":
        return store.list_backups(user, kind)
    if args.command == "restore":
        backup = next((r["path"] for r in store.list_backups(user, kind)
                       if r["name"] == args.backup), None)
        if backup is None:
            raise ValueError("unknown backup")
        return {"backup": store.restore_backup(user, kind, backup, running)}
    cache = user / "cache" / "saveedit"
    catalogue = catalogues.get(user) if catalogues is not None else None
    if catalogue is None:
        catalogue = names.Catalogue.load(args.game, cache)
        if catalogues is not None:
            catalogues[user] = catalogue
    if args.mods and args.game:
        items, bosses, gems = mod_data(args, catalogue, catalogues)
        catalogue.set_mod_items(items)
        catalogue.set_mod_gems(gems)
        catalogue.set_mod_bosses(bosses)
    art = icons.source(args.game, args.mods, args.mods_config) if args.game else None  # the icon sheet in game
    if args.command == "effects":
        return [dict(id=e, text=text) for e, text in catalogue.effects_for(0)]  # blood gem effects
    if args.command == "gem_icons":
        if art:
            icons.ensure(art, cache, catalogue.gem_icon_ids())
        return {}
    if args.command == "catalog":
        return catalog(catalogue, edit, art, cache)
    if args.command == "gem_preview":
        # The name and icon a gem would have, by the same rule as a saved gem's. Nothing is written.
        if not isinstance(edit, dict) or set(edit) != {"gen", "shape", "effects"} or not isinstance(edit["effects"], list):
            raise ValueError("expected gen, shape and effects")
        name, icon, cursed = catalogue.gem(edit["gen"], edit["shape"], edit["effects"])
        paths = icons.ensure(art, cache, {icon}) if art and icon else {}
        return dict(name=name, icon=paths.get(icon), cursed=cursed)
    model = store.open_slot(user, kind, args.slot)
    if args.command == "show":
        return describe(model, catalogue, lambda ids: icons.ensure(art, cache, ids) if art else {})
    if not isinstance(edit, dict):
        raise ValueError("expected a JSON edit object")
    if edit.get("revision") != revision(model):
        raise store.EditConflict("the save changed on disk; open it again")
    unknown = set(edit) - {"revision", "name", "stats", "echoes", "insight", "ng_cycle", "items", "flags", "repair",
                           "moon", "gems", "add", "copy_gems", "add_gems", "gender", "voice", "origin", "face",
                           "gestures"}
    if unknown:
        raise ValueError("unknown edit fields")
    if "name" in edit:
        model.set_name(edit["name"])
    for stat, value in edit.get("stats", {}).items():
        model.set_stat(stat, value, catalogue.graphs)
    for field in ("echoes", "insight", "ng_cycle"):
        if field in edit:
            getattr(model, "set_" + field)(edit[field])
    for field in ("gender", "voice", "origin"):
        if edit.get(field) is not None:  # the launcher sends null for "as it is"
            model.set_character(field, edit[field])
    if edit.get("face") is not None:
        try:
            face = base64.b64decode(edit["face"], validate=True)
        except (TypeError, ValueError):
            raise ValueError("the appearance is not readable") from None
        model.set_face(face)
    done = set()
    for change in edit.get("gestures", []):
        if (not isinstance(change, dict) or set(change) != {"id", "on"} or change["id"] in done
                or not isinstance(change["on"], bool) or not catalogue.name(4, change["id"])):
            raise ValueError("invalid or repeated gesture")
        model.set_gesture(change["id"], change["on"])
        done.add(change["id"])
    if edit.get("moon") is not None:
        flagsdata.set_moon_phase(model, edit["moon"])
    items = {(i.section, i.slot): i for i in model.items(LISTED)}
    seen = set()
    for change in edit.get("items", []):
        if set(change) - {"section", "slot", "count", "level", "remove"}:
            raise ValueError("unknown item fields")
        key = (change["section"], change["slot"])
        if key in seen or key not in items or (items[key].category, items[key].number) in PLACEHOLDERS:
            raise ValueError("invalid or repeated item slot")
        seen.add(key)
        item = items[key]
        if change.get("remove"):
            model.remove(item)
        else:
            if "count" in change:
                model.set_count(item, change["count"])
            if "level" in change:
                model.set_weapon_level(item, change["level"], catalogue.valid_ids(0), catalogue.weapon_slots)
    gem_edits = edit.get("gems", [])
    if gem_edits:
        table = instances.read(model)
        if table is None or not catalogue.effects_for(0):
            raise ValueError("gem effects need the save's gem table and the game's gem list")
        pool = {e for e, _ in catalogue.effects_for(0)}
        done = set()
        for change in gem_edits:
            if set(change) != {"handle", "effects"} or change["handle"] in done or change["handle"] not in table.gems:
                raise ValueError("invalid or repeated gem")
            gem, effects = table.gems[change["handle"]], change["effects"]
            sort = gem_sort(gem, catalogue)
            # Runes carry hidden effects (no text) that make the rune; only blood gems are edited.
            # At most 3 effects, the most the game rolls (the record has room for 6).
            if (gem.type != 1 or not isinstance(effects, list) or not 1 <= len(effects) <= GEM_EFFECTS or not all(type(e) is int for e in effects)
                    or any((catalogue.effect(e) or [None] * 4)[3] != sort for e in effects)
                    or any(e not in pool and e not in gem.effects for e in effects)):  # kept as is, or one the game makes
                raise ValueError("an effect does not fit this gem")
            instances.set_effects(model, gem, effects)
            done.add(change["handle"])
    offered = {f for f, *_ in flag_rows(catalogue, model)}
    for change in edit.get("flags", []):
        if set(change) - {"id", "on"} or change.get("id") not in offered or not isinstance(change.get("on"), bool):
            raise ValueError("invalid flag edit")
        group = flagsdata.flag_group(change["id"], catalogue)
        if change["id"] == flagsdata.ENDING_WAITING:
            if change["on"]:
                raise ValueError("a waiting ending can only be cleared")
            group += flagsdata.ENDING_WAITING_WITH
        for fid in group:
            model.set_flag(fid, change["on"])
    repairs = edit.get("repair", [])
    if not isinstance(repairs, list) or set(repairs) - set(REPAIRS):
        raise ValueError("unknown repair")
    if "phantom" in repairs:
        model.repair_phantom_mark()
    if "duplicate_keys" in repairs:
        model.merge_duplicate_keys()
    if "gesture_items" in repairs:
        repair_gesture_items(model)
    # Last: adding a weapon or armour piece moves the data behind the item table, so no offset taken earlier holds.
    added = edit.get("add", [])
    if not isinstance(added, list) or len(added) > 50:
        raise ValueError("expected up to 50 items to add")
    for change in added:
        if (not isinstance(change, dict) or set(change) - {"category", "number", "count", "storage"}
                or change.get("category") not in ADD_CATEGORIES or type(change.get("number")) is not int
                or not isinstance(change.get("storage", False), bool)):
            raise ValueError("invalid item to add")
        category, number = change["category"], change["number"]
        section = STORAGE if change.get("storage") else 0
        if is_gesture(category, number):
            raise ValueError("a gesture is learned, not added as an item")
        mod_item = (category, number) in catalogue.mod_items
        if not mod_item and ((category, number) in PLACEHOLDERS or not catalogue.known(category, number)
                             or catalogue.name(category, number) is None
                             or catalogue.fallback_name(category, number) is not None):
            raise ValueError("the game has no such item")
        if category == 0 and (number % 10000) // 100:
            raise ValueError("add a weapon at +0; raise its level afterwards")
        if category == 4:
            count = change.get("count", 1)
            most = add_max_count(number, section == STORAGE)
            if type(count) is not int or not 1 <= count <= most:
                raise ValueError(f"the count is 1 to {most}")
            model.add_goods(number, count, catalogue.goods_sort(number), section)
        else:
            model.add_gear(category, number, catalogue.weapon_slots(number), section)
    add_gems(model, catalogue, edit.get("add_gems", []))
    copies = edit.get("copy_gems", [])
    if not isinstance(copies, list) or len(copies) > 50:
        raise ValueError("expected up to 50 gems to copy")
    for handle in copies:
        table = instances.read(model)  # each add moves the records behind it
        if table is None or handle not in table.gems:
            raise ValueError("invalid gem to copy")
        model.copy_gem(table.gems[handle].at)
    return {"backup": store.apply_edit(user, kind, args.slot, model, running, _update_party_characters)}


def error_reply(error):
    message = "close the game before changing saves" if isinstance(error, store.GameRunning) else str(error)
    return {"error": message, "type": type(error).__name__}


def worker(args, stdin, stdout, running):
    """One process per editor window: a JSON request per line, a JSON reply per line, until stdin closes. Each request
    goes through execute(), with the same checks as a single run; only the game's catalogue is kept."""
    catalogues = {}
    for line in stdin:
        try:
            request = json.loads(line)
            if not isinstance(request, dict) or request.get("command") not in COMMANDS:
                raise ValueError("unknown command")
            one = argparse.Namespace(command=request["command"], user=args.user, game=args.game, mods=args.mods, mods_config=args.mods_config,
                                     kind=request.get("kind", args.kind), slot=request.get("slot"), backup=request.get("backup"))
            if one.kind not in store.KINDS:
                raise ValueError("unknown save type")
            check_slot(one)
            reply = {"result": execute(one, request.get("edit"), running, catalogues)}
        except Exception as error:
            reply = error_reply(error)
        print(json.dumps(reply, default=str, ensure_ascii=True), file=stdout, flush=True)


def check_slot(args):
    if args.command in ("show", "apply") and args.slot not in range(10):
        raise ValueError("slot must be 0 to 9")


class Parser(argparse.ArgumentParser):
    def error(self, message):
        raise ValueError(message)


def main(argv=None, stdin=None, stdout=None, running=running_games):
    stdout = stdout or sys.stdout
    try:
        parser = Parser(description=__doc__)
        parser.add_argument("command", choices=COMMANDS + ("worker",))
        parser.add_argument("--user", type=Path, required=True)
        parser.add_argument("--kind", choices=tuple(store.KINDS), required=True)
        parser.add_argument("--slot", type=int)
        parser.add_argument("--game", type=Path)
        parser.add_argument("--mods", type=Path, help="the Mods folder (the Nocturne mod's goods are offered)")
        parser.add_argument("--mods-config", type=Path, help="mods.json")
        parser.add_argument("--backup")
        parser.add_argument("--allow-running", action="store_true",
                            help="write while the game runs (the launcher warns: the game saves its loaded character over edits)")
        args = parser.parse_args(argv)
        if args.allow_running:
            running = None
        if args.command == "worker":
            worker(args, stdin or sys.stdin, stdout, running)
            return 0
        check_slot(args)
        edit = json.load(stdin or sys.stdin) if args.command in ("apply", "gem_preview", "catalog") else None
        result = execute(args, edit, running)
        print(json.dumps(result, default=str, ensure_ascii=True), file=stdout)
        return 0
    except Exception as error:
        print(json.dumps(error_reply(error)), file=stdout)
        return 1


if __name__ == "__main__":
    sys.exit(main())
