"""Pieces that only work together: a model and the textures painted for it, an animation clip and the events timed for
it, the files of a sound bank. Runs before a file is merged and takes out of the mods' versions what would split such a pair; everything else goes
on to the merge unchanged.

A model (FLVER2) draws a texture through its materials. What a texture has to fit is a material's shader and texture
list, the strength of its glow map, and the UVs of its meshes. A mod's texture fits the model of the merge when every
material that draws it is also in the model that mod ships (the game's, if it ships none). Bones, dummy points, moved
vertices, normals and removed meshes do not matter for that."""
import filecmp
import re
import struct
import zlib

from common import MergeError, Report, STORED, containers, dcx_write
from havok import Packfile
from merge_any import bnd_write, unpack
from merge_tae import arg_sizes, read_anims, real_changes, slot_edits
from merge_tpf import _key as texture_key, _same as same_texture, tpf_read, tpf_write

UNREADABLE = (MergeError, ValueError, struct.error, zlib.error, IndexError, KeyError, UnicodeDecodeError,
              OverflowError)
# UV element types: struct format, and the factor to the 1/2048 steps of the packed ones.
UV_TYPES = {1: ("2f", 2048), 2: ("2f4x", 2048), 3: ("4f", 2048), 0x10: ("4B", 1), 0x11: ("4B", 1), 0x12: ("4B", 1),
            0x13: ("4B", 1), 0x15: ("2h", 1), 0x16: ("4h", 1), 0x18: ("4H", 1), 0x1a: ("4h", 1), 0x2e: ("4H", 1),
            0x2f: ("4B", 1)}
STRAY = 0.01  # the share of a material's UV points that may be new


class Material:
    def __init__(self, recipe, glow):
        self.recipe, self.glow, self.uvs, self.drawn = recipe, glow, set(), False
        self.textures = {name for _, name in recipe[1] if name}
        self.glow_maps = {name for kind, name in recipe[1] if name and "emissive" in kind.lower()}


class Model:
    """What a FLVER2 (Bloodborne, 0x20013 / 0x20014) asks of its textures, and `rig`: its bones and dummy points."""

    def __init__(self, data):
        if data[:8] != b"FLVER\0L\0" or struct.unpack_from("<I", data, 8)[0] not in (0x20013, 0x20014):
            raise MergeError("unsupported model format")
        self.data, self.wide = data, data[0x49]
        start, _, dummies, materials, bones, meshes, buffers = struct.unpack_from("<7I", data, 12)
        faces, layouts, textures = struct.unpack_from("<3I", data, 0x50)
        material_at = 0x80 + dummies * 64
        bone_at = material_at + materials * 32
        mesh_at = bone_at + bones * 128
        buffer_at = mesh_at + meshes * 48 + faces * 32
        layout_at = buffer_at + buffers * 32
        texture_at = layout_at + layouts * 16
        self.rig = [data[0x80:material_at]]
        for at in range(bone_at, mesh_at, 128):
            self.rig.append((self._string(at + 12), data[at:at + 12], data[at + 16:at + 48]))
        self.materials = [self._material(material_at + i * 32, texture_at) for i in range(materials)]
        for at in range(mesh_at, mesh_at + meshes * 48, 48):
            material = self.materials[struct.unpack_from("<i", data, at + 4)[0]]
            material.drawn = True
            count, where = struct.unpack_from("<2i", data, at + 40)
            for index in struct.unpack_from("<%di" % count, data, where):
                self._uvs(material.uvs, buffer_at + index * 32, layout_at, start)
        self.materials = [m for m in self.materials if m.drawn]

    def _string(self, pointer):
        at = end = struct.unpack_from("<I", self.data, pointer)[0]
        step = 2 if self.wide else 1
        while self.data[end:end + step] != bytes(step):
            end += step
            if end >= len(self.data):
                raise MergeError("a name runs past the model's end")
        return self.data[at:end].decode("utf-16-le" if self.wide else "shift_jis")

    def _material(self, at, texture_at):
        _, _, count, first, _, params = struct.unpack_from("<6I", self.data, at)
        slots = []
        for i in range(first, first + count):
            slots.append((self._string(texture_at + i * 32 + 4), _texture_name(self._string(texture_at + i * 32))))
        glow = None  # GX03's first number: the strength a glow map is drawn with
        while params:
            kind, _, size = struct.unpack_from("<3i", self.data, params)
            if self.data[params:params + 4] == b"GX03":
                glow = self.data[params + 12:params + 16]
            if kind in (-1, 0x7fffffff) or size < 12:
                break
            params += size
        shader = re.split(r"[\\/]", self._string(at + 4).lower())[-1]
        return Material((shader, tuple(slots)), glow)

    def _uvs(self, points, buffer, layout_at, start):
        _, layout, stride, count, _, _, _, where = struct.unpack_from("<8I", self.data, buffer)
        members, _, _, at = struct.unpack_from("<4I", self.data, layout_at + layout * 16)
        vertices = self.data[start + where:start + where + stride * count]
        for i in range(members):
            _, offset, kind, use, index = struct.unpack_from("<5I", self.data, at + i * 20)
            if use != 5:
                continue
            if kind not in UV_TYPES:
                raise MergeError("unsupported UV format 0x%X" % kind)
            fmt, scale = UV_TYPES[kind]
            row = "<%dx%s" % (offset, fmt)
            row += "%dx" % (stride - struct.calcsize(row))
            for values in set(struct.iter_unpack(row, vertices)):
                for k in range(0, len(values), 2):
                    points.add((index * 2 + k // 2, round(values[k] * scale), round(values[k + 1] * scale)))

    def names(self):
        return {name for m in self.materials for name in m.textures}

    def has(self, material, painted):
        """Whether this model draws the textures `painted` as `material` of another one does, on the same places."""
        alike = [own for own in self.materials if own.recipe == material.recipe and (
            own.glow == material.glow or not material.glow_maps & painted)]
        known = set().union(*(own.uvs for own in alike))
        # One step off is an editor's rounding.
        new = sum(1 for c, u, v in material.uvs - known if not any(
            (c, u + x, v + y) in known for x in (-1, 0, 1) for y in (-1, 0, 1)))
        return bool(alike) and new <= STRAY * len(material.uvs)


def _texture_name(path):
    return re.split(r"[\\/]", path.lower())[-1].rsplit(".", 1)[0]


def _name(entry):
    return re.split(r"[\\/]", entry[2].lower())[-1]


def _binder(data):
    """(binder, {file name, or the whole path when the binder has the name twice: entry}) of a packed BND4."""
    binder = containers.bnd4_read(unpack(data)[0])
    files = {}
    for entry in binder["entries"]:
        files.setdefault(_name(entry), []).append(entry)
    return binder, {name if len(same) == 1 else e[2].lower(): e for name, same in files.items() for e in same}


def _packed(binder, like):
    header = unpack(like)[1]
    payload = bnd_write(binder)
    return dcx_write(payload, header, STORED) if header else payload


def beside(key):
    """The file with a character's other half: some keep their large textures in chr\\<id>_2.tpf, outside the binder."""
    match = re.match(r"(chr/c\d+)(\.chrbnd|_2\.tpf)((?:\.dcx)?)$", key)
    return match and match[1] + ("_2.tpf" if match[2] == ".chrbnd" else ".chrbnd") + match[3]


def settle(report, key, vanilla, contents, read_beside):
    """`contents`: [(mod, file bytes)] of game file `key` in merge order. `read_beside(key)`: (the game's bytes or None,
    {mod: bytes}, all mods in merge order) of another file. Returns the contents to merge."""
    key = key.lower()
    try:
        if ".anibnd" in key and len(contents) > 1:
            return _settle_clips(report, vanilla, contents)
        other = beside(key)
        if other is None and not (len(contents) > 1 and re.search(r"\.(chr|parts|obj|ffx)bnd", key)):
            return contents
        return _Models(report, key, vanilla, contents, other, read_beside).result()
    except UNREADABLE as error:
        report.info("not checked for pieces that belong together: %s" % error)
        return contents


# --- sound banks ------------------------------------------------------------------------------------------------------

# <bank>.fev holds a hash of its <bank>.fsb, or of each <bank>_<language>.fsb (all 254 banks of the game are so).
BANK = re.compile(r"(sound/.+?)(?:_(?:ded|eng|esa|ese|frf|iti|jaj|ptb))?\.(fev|fsb)$")


def settle_banks(game, mods):
    """`mods`: [(mod, {key: (path as spelled, file)})]. A bank's files come from the last mod that changes one of them:
    what earlier mods changed and that mod did not goes, so the game's own is used. Returns (the mods, log lines)."""
    banks = {}
    for mod, files in mods:
        for key in files:
            match = BANK.match(key)
            if match:
                banks.setdefault(match[1], {}).setdefault(mod, []).append(key)
    files, lines, gone = dict(mods), [], {mod: set() for mod, _ in mods}
    for _, shipped in sorted(banks.items()):
        if len(shipped) < 2:
            continue
        changed = {mod: [key for key in sorted(keys) if not _is_games(game, key, files[mod][key][1])]
                   for mod, keys in shipped.items()}
        changed = {mod: keys for mod, keys in changed.items() if keys}
        # With the game's .fev every .fsb stands for itself.
        if len(changed) < 2 or not any(key.endswith(".fev") for keys in changed.values() for key in keys):
            continue
        owner = list(changed)[-1]
        out = [(mod, key) for mod, keys in changed.items() for key in keys if key not in changed[owner]]
        if not out:
            continue
        for mod, key in out:
            gone[mod].add(key)
        names = sorted({key for _, key in out})
        spelled = {key: files[mod][key][0].replace("/", "\\") for mod, key in out}
        report = Report(spelled[names[0]])
        report.conflict("%sleft out%s, a sound bank's files must come from one mod" % (
            "and %s " % ", ".join(spelled[n].rsplit("\\", 1)[-1] for n in names[1:]) if names[1:] else "",
            " for the game's own" if all(map(game.path, names)) else ""),
            [(mod, "changes " + ", ".join(files[mod][key][0].rsplit("/", 1)[-1] for key in keys))
             for mod, keys in changed.items() if mod == owner or gone[mod] & set(names)], owner)
        lines += report.lines
    return [(mod, {k: v for k, v in own.items() if k not in gone[mod]}) for mod, own in mods], lines


def _is_games(game, key, path):
    own = game.path(key)
    return own is not None and filecmp.cmp(own, path, shallow=False)


# --- models and textures ---------------------------------------------------------------------------------------------

class _Set:
    """One mod's (or the game's) models and textures of a character, part or object. Texture keys: (file, name)."""

    def __init__(self, binder, extra):
        self.files = _binder(binder)[1] if binder is not None else {}
        self.models = {n: e[3] for n, e in self.files.items() if n.endswith(".flver")}
        self.textures = {}
        for name, entry in self.files.items():
            if name.endswith(".tpf"):
                self.textures.update({(name, texture_key(t)): t for t in tpf_read(entry[3])["entries"]})
        if extra is not None:
            self.textures.update({("", texture_key(t)): t for t in tpf_read(unpack(extra)[0])["entries"]})


class _Models:
    def __init__(self, report, key, vanilla, contents, other, read_beside):
        self.report, self.vanilla, self.contents = report, vanilla, contents
        self.is_binder = "bnd" in key.rsplit("/", 1)[-1]
        own = dict(contents)
        game_other, others, order = read_beside(other) if other else (None, {}, [m for m, _ in contents])
        self.order = [m for m in order if m in own or m in others]
        self.sets, self.cache = {}, {}
        self.game = self.given = None
        if len(self.order) < 2:
            return
        pair = (vanilla, game_other) if self.is_binder else (game_other, vanilla)
        self.game = _Set(*pair)
        for mod in self.order:
            mine = (own.get(mod, vanilla), others.get(mod, game_other))
            self.sets[mod] = _Set(*(mine if self.is_binder else mine[::-1]))
        self.painted = {m: self._changed(self.sets[m].textures, self.game.textures, same_texture) for m in self.order}
        self.models = {n: [m for m in self.order if self.sets[m].models.get(n) != self.game.models.get(n)]
                       for n in sorted({n for s in self.sets.values() for n in s.models} | set(self.game.models))}
        self.reverted = {}  # mod -> model names set back to the game's
        self.dropped = {m: set() for m in self.order}  # mod -> texture keys that do not go into the merge

    @staticmethod
    def _changed(own, base, same):
        return {k for k in set(own) | set(base) if not same(own.get(k), base.get(k))}

    def _model(self, data):
        if data is None:
            return None
        if data not in self.cache:
            self.cache[data] = Model(data)
        return self.cache[data]

    def result(self):
        changed = {n: mods for n, mods in getattr(self, "models", {}).items() if mods}
        if not any(self.painted[x] for mods in changed.values() for x in self.order if x != mods[-1]):
            return self.contents
        if any(n not in s.models for n in self.game.models for s in self.sets.values()):
            return self.contents  # a mod without the model: nothing to compare
        for name in changed:
            while self.models[name] and self._go_back(name):
                pass
        for name in changed:
            if self.models[name]:
                self._drop(name)
        rebuilt = [(mod, self._rebuilt(mod, data)) for mod, data in self.contents]
        return [(mod, data) for mod, data in rebuilt if data is not None]

    def _unfit(self, name, mod):
        """The texture keys of `mod` that do not fit model `name` of the merge: those of a material `mod` did not know,
        with the rest of what is drawn together with them, so a material's textures come from one mod."""
        winners = self.models[name]
        used = (self.sets[winners[-1]] if winners else self.game).models[name]
        made = self.sets[mod].models.get(name)
        if used == made:
            return set()
        used, made = self._model(used), self._model(made)
        mine = {t for n, mods in self.models.items() if mods and mods[-1] == mod
                for t in self._model(self.sets[mod].models[n]).names()}
        painted = {t for _, t in self.painted[mod] - self.dropped[mod]} - mine
        drop, size = set(), -1
        materials = [m for m in used.materials if m.textures & painted and not (made and made.has(m, painted))]
        while len(drop) > size:
            size = len(drop)
            drop |= {t for m in materials for t in m.textures & painted}
            materials = [m for m in used.materials if m.textures & drop]
        return {k for k in self.painted[mod] - self.dropped[mod] if k[1] in drop}

    def _go_back(self, name):
        """A later mod repainted the game's model in every place an earlier mod's model changed: the later mod wins, and
        the game's model comes back for its textures. Only when nothing else can depend on the new model: the same
        bones and dummy points, and no other file of its binder changed (ragdoll, cloth)."""
        owner = self.models[name][-1]
        if name not in self.game.models:
            return False
        new, old = self._model(self.sets[owner].models[name]), self._model(self.game.models[name])
        known = {t for s in list(self.sets.values()) + [self.game] for _, t in s.textures}
        files, base = self.sets[owner].files, self.game.files
        if new.rig != old.rig or any(not n.endswith((".flver", ".tpf")) and (n not in files or n not in base or
                                                                            files[n][3] != base[n][3])
                                     for n in set(files) | set(base)):
            return False
        for mod in self.order[self.order.index(owner) + 1:]:
            painted = {t for _, t in self.painted[mod]}
            if not self._unfit(name, mod) or not all(m.textures & painted for m in new.materials
                                                     if m.textures & known and not old.has(m, m.textures)):
                continue
            if self.is_binder:
                self.report.conflict(name + " and its textures", [(owner, "changes the model and paints for it"), (
                    mod, "paints for the game's model")], "the game's model with %s's textures" % mod)
            self.reverted.setdefault(owner, set()).add(name)
            self.models[name].pop()
            self.dropped[owner] |= self._unfit(name, owner) | {k for k in self.painted[owner] if k[1] in new.names() -
                                                               old.names() and k not in self.game.textures}
            return True
        return False

    def _drop(self, name):
        owner = self.models[name][-1]
        for mod in self.order:
            drop = self._unfit(name, mod) if mod != owner else set()
            if not drop:
                continue
            self.dropped[mod] |= drop
            here = sorted({k[1] for k in drop if bool(k[0]) == self.is_binder})
            if here:
                values = {owner: "changes the model %s" % name, mod: "paints for another model"}
                shown = ", ".join(here[:4]) + (" and %d more" % (len(here) - 4) if len(here) > 4 else "")
                self.report.conflict("textures " + shown, [(m, values[m]) for m in self.order if m in values],
                                     "%s's model with the textures it was made with" % owner)

    def _rebuilt(self, mod, data):
        """`mod`'s file without what was taken out: there it holds what the game's file holds. None when the game has no
        such file and nothing is left of the mod's."""
        drop, back = self.dropped[mod], self.reverted.get(mod, set())
        if not self.is_binder:
            drop = {t for where, t in drop if not where}
            if not drop:
                return data
            payload, header = unpack(data)
            game = unpack(self.vanilla)[0] if self.vanilla is not None else None
            left = _without(payload, game, drop)
            if left == game:
                return self.vanilla  # None without a game file
            return dcx_write(left, header, STORED) if header else left
        if not back and not any(where for where, _ in drop):
            return data
        binder, files = _binder(data)
        for name, entry in files.items():
            base = self.game.files.get(name)
            if name in back:
                entry[3] = base[3]
            gone = {t for where, t in drop if where == name}
            if gone:
                entry[3] = _without(entry[3], base and base[3], gone)
        # None: a texture file the game does not have, with nothing left in it.
        binder["entries"] = [e for e in binder["entries"] if e[3] is not None]
        left = {n: (e[1], e[3]) for n, e in files.items() if e[3] is not None}
        same = left == {n: (e[1], e[3]) for n, e in self.game.files.items()}
        return self.vanilla if same else _packed(binder, data)


def _without(payload, game, names):
    """A mod's TPF with the game's version of the textures in `names` (none where the game has none); None when that
    leaves nothing and the game has no such file."""
    tpf = tpf_read(payload)
    base = tpf_read(game)["entries"] if game is not None else []
    by_name = {texture_key(e): e for e in base}
    entries = [e if texture_key(e) not in names else by_name.pop(texture_key(e), None) for e in tpf["entries"]]
    entries = [e for e in entries if e is not None]
    held = {texture_key(e) for e in entries}
    entries += [e for e in base if texture_key(e) in names and texture_key(e) not in held]
    if len(entries) == len(base) and all(same_texture(a, b) for a, b in zip(entries, base)):
        return game
    return tpf_write(dict(tpf, entries=entries))


# --- animation clips and events --------------------------------------------------------------------------------------

def clip_length(data):
    """Seconds of a Havok animation file."""
    packfile = Packfile(data)
    for at in packfile.objects:
        if re.fullmatch(r"hka\w+Animation", packfile.cls[at]):
            return struct.unpack_from("<f", packfile.data.data, at + 0x10)[0]
    raise MergeError("no animation in a clip file")


def _settle_clips(report, vanilla, contents):
    """An earlier mod made an animation's clip longer or shorter and timed the events for it; a later mod's events, made
    for another length, win that animation as a whole: the clip goes with the events."""
    if vanilla is None:
        return contents
    game = _binder(vanilla)[1]
    binders = [(mod, data) + _binder(data) for mod, data in contents]
    touched = set()
    for name in [n for n in game if re.fullmatch(r"c\d+\.tae", n)]:
        mods = [(m, files) for m, _, _, files in binders if name in files and files[name][3] != game[name][3]]
        clips = {n for _, files in mods for n in files if n.endswith(".hkx") and n in game and
                 files[n][3] != game[n][3]}
        if len(mods) < 2 or not clips:
            continue
        sizes = arg_sizes(game[name][3], [files[name][3] for _, files in mods])
        base = read_anims(game[name][3], sizes)
        anims = [(m, files, read_anims(files[name][3], sizes)) for m, files in mods]
        for clip in sorted(clips):
            number = re.fullmatch(r"a(\d+)_(\d+)\.hkx", clip)
            anim = number and int(number.group(1)) * 1000000 + int(number.group(2))
            if anim not in base:
                continue
            values = real_changes(base[anim], [(m, files, own.get(anim)) for m, files, own in anims
                                               if anim not in own or own[anim].signature != base[anim].signature])
            if len(values) < 2 or any(a is None or clip not in files for _, files, a in values) or \
                    slot_edits(base[anim], [a for _, _, a in values]):
                continue
            winner, kept, _ = values[-1]
            made = [(m, files) for m, files, _ in values[:-1] if files[clip][3] != game[clip][3]]
            if not made or kept[clip][3] != game[clip][3]:
                continue
            ours, theirs = clip_length(kept[clip][3]), clip_length(made[-1][1][clip][3])
            if abs(ours - theirs) < 0.01:
                continue
            for mod, _, _, files in binders:
                if clip in files and files[clip][3] != kept[clip][3]:
                    files[clip][3] = kept[clip][3]
                    touched.add(mod)
            report.info("%s: the game's clip (%.2f s), not %s's (%.2f s): %s's events for animation %d were made for it"
                        % (clip, ours, made[-1][0], theirs, winner, anim))
    return [(mod, _packed(binder, data) if mod in touched else data) for mod, data, binder, _ in binders]
