"""Makes the shipped shader catalogs of both GPU vendors from everything there is: the shipped ones, BB Vulkan's
recipes (tools/recipe_catalog.py), GPU caches and catalogs of our own engine (a tester's, a tour's).

  python -I tools/catalog_build.py --lab <bb-shader-lab.exe> --game <game folder without mods> --eboot <eboot.elf>
      --shipped <shader-catalog> --out <new shader-catalog> --work <empty scratch folder>
      [--recipes <shader_recipes.bbrc>] [--add <cache or catalog folder> ...] [--reference <catalog folder> ...]

One more catalog later: the same command with the last result as --shipped, the new one as --add and no --recipes.
Nothing that is there is changed; --out is written whole, --shipped only read.

What an --add gives (a folder with 0x*.bbs, 0x*.meta, *.key, profile.bin; a cache has CUSA03173.vkcache beside it):
  * its pipelines and the shaders they name. Shaders without a pipeline are left out (each costs at every start).
  * both vendors get them: the game asks for the same pipelines on every GPU (a pipeline of the lighter scene colour
    format only its own vendor). Only the clip distance flag of a pixel
    shader is NVIDIA's own; pipelines with shaders the engine generates stay with the vendor they come from.
  * "Lighter scene colour format" (effect_scene_r11g11b10f, off by default) draws the scene's pipelines with other
    target formats. Such a pipeline is written with the format the option replaces, so an area seen only with
    the option on counts for everyone, and one that is there already is not kept twice. Which targets
    are the option's: the game's own R11G11B10F targets are known from the shipped catalogs and the recipes.
Of the recipes, pipelines this engine never asks for are left out (drawn_here). The rest goes to NVIDIA only (--recipe-pipelines):
a driver can crash on a pipeline it never saw, so build the result there before it ships (bb-shader-lab --build-pipelines).
A vendor nobody tests here gets the recipes' shaders, and pipelines only from real caches.
Every shader is compiled from the game's files by the lab and kept only if it gives the recorded specialization, so
programs of mods are left out there ("not in this game's files").
"""
import argparse
import collections
import os
import shutil
import struct
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import recipe_catalog as rc  # noqa: E402

GAME = 'CUSA03173'
VENDORS = {'nvidia': (0x10DE, Path(GAME)), 'amd': (0x1002, Path('amd') / GAME)}
LIGHT, FULL = bytes.fromhex('c681000004050600'), bytes.fromhex('cc81000004050607')  # R11G11B10F, RGBA16F targets
KEY_AT, COLORS_AT, MASK_AT = 8, 8 + 184, 8 + 332
PLAIN_KEY = KEY_AT + rc.KEY + 68   # a pipeline without generated shaders, with dynamic vertex input
STATE_RUNTIME, META_SPEC = 48, 24


class Catalog:
    """States (.bbs, without code), specializations and pipeline keys of a folder."""

    def __init__(self, folder):
        self.folder = Path(folder)
        self.shaders, self.keys = {}, {}
        for path in sorted(self.folder.glob('0x*.bbs')):
            program, perm = path.stem.split('_')
            program, perm = int(program, 16), int(perm)
            value = rc.hash_combine(program, perm)
            meta = self.folder / f'0x{value:016x}.meta'
            if meta.is_file():
                record = meta.read_bytes()
                self.shaders[value] = (program, perm, path, record, rc.Spec(rc.Reader(record, META_SPEC)))
        for path in sorted(self.folder.glob('*.key')):
            self.keys[path.name] = path.read_bytes()

    def stages(self, key):
        """{logical stage: stage hash}, or None when a shader has no record."""
        compute, = struct.unpack_from('<I', key, 4)
        hashes = struct.unpack_from('<Q' if compute else '<6Q', key, KEY_AT)
        found = {rc.SW_COMPUTE if compute else i: h for i, h in enumerate(hashes) if h}
        return found if all(h in self.shaders for h in found.values()) else None

    def targets(self, key):
        mask, = struct.unpack_from('<I', key, MASK_AT)
        return {i: key[COLORS_AT + 8 * i:COLORS_AT + 8 * i + 8] for i in range(rc.MOTION_TARGET) if mask >> i & 1}

    def textures(self, key):
        """((program, texture), (kind, bound)) of each texture of the pipeline's shaders."""
        for value in self.stages(key).values():
            program, _, _, _, spec = self.shaders[value]
            for i, image in enumerate(spec.images):
                yield (program, i), (image[0], spec.bound(len(spec.buffers) + i))

    def slots(self, key):
        """((pixel shader, number of targets, target), format) of each of the game's targets."""
        stages = None if is_compute(key) else self.stages(key)
        if not stages or rc.SW_FRAGMENT not in stages:
            return []
        targets = self.targets(key)
        return [((self.shaders[stages[rc.SW_FRAGMENT]][0], len(targets), i), color) for i, color in targets.items()]


def is_compute(key):
    return struct.unpack_from('<I', key, 4)[0] == 1


def target_formats(catalogs):
    """(pixel shader, number of targets, target) -> the formats it is drawn with, from catalogs made without the option."""
    seen = collections.defaultdict(set)
    for catalog in catalogs:
        for key in catalog.keys.values():
            for slot, color in catalog.slots(key):
                seen[slot].add(color)
    return seen


def drawn_here(catalog, ours):
    """Takes the pipelines out of the recipes that this engine never asks for: BB Vulkan has passes and target formats of
    its own (an HDR scene, a depth pass before the G-buffer). `ours`: catalogs of real draws of this engine. A pipeline stays
    if one of ours has its targets' formats, its pixel shader is not known here with other formats only, and every texture of
    its shaders is of a kind (2D, array, multisampled; bound or not) that one of ours has in that place. A record with
    another kind was made from the wrong descriptors: 17 of those pipelines ended NVIDIA's compiler (621.24, RTX 5060,
    0xC0000409) at every start, none of the others did."""
    formats, layouts, counts = target_formats(ours), set(), collections.Counter()
    textures = collections.defaultdict(set)
    for own in ours:
        for key in own.keys.values():
            for place, kind in own.textures(key) if own.stages(key) else ():
                textures[place].add(kind)
        layouts.update(tuple(sorted(own.targets(k).items())) for k in own.keys.values() if not is_compute(k))
    for name, key in list(catalog.keys.items()):
        if any(kind not in textures.get(place, ()) for place, kind in catalog.textures(key)):
            why = 'a kind of texture this engine never draws the shader with, or a shader it never drew'
        elif is_compute(key):
            continue
        elif tuple(sorted(catalog.targets(key).items())) not in layouts:
            why = 'targets no draw of this engine has'
        elif any(slot in formats and color not in formats[slot] for slot, color in catalog.slots(key)):
            why = 'a target format this engine never draws the shader with'
        else:
            continue
        counts[f'pipelines left out: {why}'] += 1
        del catalog.keys[name]
    return counts


def used_files(catalog):
    """The files of the catalog's pipelines and the shaders they name."""
    files = dict(catalog.keys)
    for key in catalog.keys.values():
        for value in catalog.stages(key).values():
            program, perm, path, record, _ = catalog.shaders[value]
            files[path.name], files[f'0x{value:016x}.meta'] = path.read_bytes(), record
    return files


def never_built(folder):
    """Takes out the pipelines every start reads and leaves out again (LoadGraphicsPipeline): an object motion vertex shader
    under a key without object motion, a pixel shader reading object motion from a vertex shader without it."""
    catalog, count = Catalog(folder), 0
    for name, key in catalog.keys.items():
        stages = None if is_compute(key) else catalog.stages(key)
        if not stages:
            continue
        spec = {sw: catalog.shaders[h][4].runtime for sw, h in stages.items()}
        vertex = spec.get(rc.SW_VERTEX)
        writes = bool(vertex and struct.unpack_from('<I', vertex, 4)[0] == rc.VERTEX and vertex[rc.VS_MOTION])
        reads = bool(rc.SW_FRAGMENT in spec and spec[rc.SW_FRAGMENT][rc.FS_MOTION])
        if (reads and not writes) or (writes and not struct.unpack_from('<I', key, KEY_AT + 336)[0]):
            (folder / name).unlink()
            count += 1
    return count


def one_motion_format(folder):
    """Pipelines stored with the older object motion target are today's; one stored both ways is kept once."""
    kept, twice = set(), 0
    for path in sorted(folder.glob('g_*.key')):
        old = path.read_bytes()
        key = old[:KEY_AT] + rc.with_motion_target(old[KEY_AT:KEY_AT + rc.KEY]) + old[KEY_AT + rc.KEY:]
        same = key[:KEY_AT + rc.KEY]
        if same in kept:
            path.unlink()
            twice += 1
        elif key != old:
            path.write_bytes(key)
        kept.add(same)
    names = sorted(p.name for p in folder.iterdir() if p.name not in ('files.txt', 'gpu.txt'))
    (folder / 'files.txt').write_text(''.join(n + '\n' for n in names), newline='\n')
    return twice, collections.Counter(n.rsplit('.', 1)[-1] for n in names)


class Rewriter:
    """The pipelines of one catalog as another vendor's GPU, without the lighter scene colour format, asks for them."""

    def __init__(self, source, same_vendor, clip_emulation, formats):
        """formats: target_formats of our own catalogs, then of the recipes (asked where ours do not know the shader)."""
        self.source, self.same_vendor, self.clip_emulation, self.formats = source, same_vendor, clip_emulation, formats
        self.files, self.changed, self.next = {}, {}, {}
        self.counts = collections.Counter()
        for program, perm, *_ in source.shaders.values():
            self.next[program] = max(self.next.get(program, 0), perm + 1)

    def light_targets(self, key):
        light = []
        for slot, color in self.source.slots(key):
            known = next((f[slot] for f in self.formats if slot in f), ())
            if color == LIGHT and FULL in known and LIGHT not in known:
                light.append(slot[2])
        return light

    def place(self, value, runtime=None):
        """Writes the shader (with another RuntimeInfo: under a number of its own) and returns its hash."""
        program, perm, path, meta, spec = self.source.shaders[value]
        state = path.read_bytes()
        if runtime is not None and runtime != spec.runtime:
            if (value, runtime) in self.changed:
                return self.changed[value, runtime]
            perm = self.next[program]
            self.next[program] += 1
            target = self.changed[value, runtime] = rc.hash_combine(program, perm)
            meta = meta[:8] + struct.pack('<QQ', target, perm) + meta[24:META_SPEC + 12] + runtime + meta[META_SPEC + 12 + rc.RUNTIME:]
            state = state[:STATE_RUNTIME] + runtime + state[STATE_RUNTIME + rc.RUNTIME:]
            value = target
        self.files[f'0x{program:016x}_{perm}.bbs'] = state
        self.files[f'0x{value:016x}.meta'] = meta
        return value

    def run(self):
        for name, key in self.source.keys.items():
            stages = self.source.stages(key)
            if not stages:
                self.counts['pipelines left out: a shader without a record'] += 1
                continue
            if is_compute(key):
                self.place(stages[rc.SW_COMPUTE])
                self.files[name] = key
                continue
            if not self.same_vendor and len(key) != PLAIN_KEY:
                self.counts["pipelines left out: generated shaders of the other vendor"] += 1
                continue
            runtime = None
            if rc.SW_FRAGMENT in stages:
                _, perm, *_, spec = self.source.shaders[stages[rc.SW_FRAGMENT]]
                runtime = spec.runtime
                light = self.light_targets(key)
                if light and not self.same_vendor:
                    self.counts['pipelines left out: the lighter scene colour format on the other vendor'] += 1
                    continue
                for i in light:
                    key = key[:COLORS_AT + 8 * i] + FULL + key[COLORS_AT + 8 * i + 8:]
                    runtime = runtime[:rc.FS_COLORS + 8 * i] + FULL + runtime[rc.FS_COLORS + 8 * i + 8:]
                self.counts['pipelines of the lighter scene colour format, written with the usual one'] += bool(light)
                if not self.same_vendor:
                    records = {sw: Shader(self.source.shaders[h][4]) for sw, h in stages.items()}
                    if runtime[rc.FS_CLIP]:
                        runtime = rc.without_injected_input(runtime, perm)
                    runtime = rc.with_byte(runtime, rc.FS_CLIP, int(self.clip_emulation and rc.writes_clip_distances(records)))
            elif not self.same_vendor and self.clip_emulation and rc.writes_clip_distances(
                    {sw: Shader(self.source.shaders[h][4]) for sw, h in stages.items()}):
                self.counts["pipelines left out: generated shaders of the other vendor"] += 1
                continue
            hashes = [0] * 6
            for sw, value in stages.items():
                hashes[sw] = self.place(value, runtime if sw == rc.SW_FRAGMENT else None)
            body = struct.pack('<6Q', *hashes) + key[KEY_AT + 48:]
            # Named by the lab when it is seeded; unique here.
            self.files[f'g_0x{rc.fnv1a(body):08x}{rc.zlib.crc32(body):08x}.key'] = key[:KEY_AT] + body
        return self.files


class Shader:
    def __init__(self, spec):
        self.spec = spec
        self.hw, = struct.unpack_from('<I', spec.runtime, 4)


def vendor_of(folder):
    try:
        return int((folder / 'gpu.txt').read_text().split()[1], 16)
    except (OSError, IndexError, ValueError):
        return 0


def has_code(folder):
    """Whether a folder's states hold the game's code (a GPU cache) or not (a catalog)."""
    return any(struct.unpack_from('<I', p.read_bytes(), 32)[0] for p in folder.glob('0x*.bbs'))


def check_no_code(folder):
    """No state of a catalog may hold code, and nothing else than the known files may be there."""
    for path in folder.iterdir():
        data = path.read_bytes()
        if path.suffix == '.bbs':
            magic, version, _, _, _, runtime, users, code, fetch, _, flat = struct.unpack_from('<4sIIIQ6I', data)
            at = STATE_RUNTIME + runtime + 4 * (users + flat)
            if version >= 3:
                at += 4 + 24 * struct.unpack_from('<I', data, at)[0]
            if version >= 4:
                at += 28 + struct.unpack_from('<I', data, at)[0]
            if magic != b'BBS1' or code or fetch or len(data) != at:
                raise SystemExit(f'{path}: holds more than a state')
        elif path.suffix not in ('.meta', '.key') and path.name not in ('profile.bin', 'gpu.txt', 'files.txt'):
            raise SystemExit(f'{path}: does not belong in a catalog')
        if b'OrbShdr' in data:
            raise SystemExit(f'{path}: game code')


class Build:
    def __init__(self, options):
        self.o = options
        self.env = {**os.environ, 'BB_LAB_VERBOSE': '1'}
        self.env.pop('BB_LAB_FIT', None)

    def lab(self, *arguments, fit=False):
        start = time.monotonic()
        done = subprocess.run([str(self.o.lab), *map(str, arguments)], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                              text=True, errors='replace', env={**self.env, **({'BB_LAB_FIT': '1'} if fit else {})})
        lines = [l for l in done.stdout.splitlines() if l.startswith(('Shader ca', 'Catalog check', '  '))]
        print(*(f'    {l}' for l in lines), f'    {time.monotonic() - start:.1f} s, exit code {done.returncode}', sep='\n', flush=True)
        if done.returncode:
            raise SystemExit(f'bb-shader-lab {arguments[0]} failed')

    def seed(self, catalog, cache, fit=False):
        self.lab('--seed-cache', catalog, cache, self.o.game, self.o.eboot, fit=fit)

    def write(self, folder, files, like):
        folder.mkdir(parents=True)
        for name, data in files.items():
            (folder / name).write_bytes(data)
        for name in ('profile.bin', 'gpu.txt'):
            shutil.copyfile(like / name, folder / name)
        (folder / 'files.txt').write_text(''.join(n + '\n' for n in sorted([*files, 'profile.bin'])), newline='\n')

    def run(self):
        o, work = self.o, self.o.work
        for folder in (work, o.out):
            if folder.exists() and any(folder.iterdir()):
                raise SystemExit(f'{folder} is not empty')
        work.mkdir(parents=True, exist_ok=True)
        shipped = {v: o.shipped / place for v, (_, place) in VENDORS.items() if (o.shipped / place / 'profile.bin').is_file()}
        if not shipped:
            raise SystemExit(f'{o.shipped}: no catalog with a profile.bin')
        recipes = {}
        for vendor, folder in shipped.items() if o.recipes else ():
            recipes[vendor] = work / 'recipes' / vendor
            converter = rc.Converter(vendor, rc.tess_places(shipped.values()))
            converter.convert(*rc.read_recipes(o.recipes)[:3])
            self.write(recipes[vendor], converter.files, folder)
            print(f'{o.recipes.name}, {vendor}: {dict(converter.counts)}')
        added = []
        for n, source in enumerate(o.add):
            folder = source
            if has_code(source):
                folder = work / f'export-{n}'
                print(f'{source}: a GPU cache, exported')
                self.lab('--export-catalog', source, folder)
            if not vendor_of(folder):
                raise SystemExit(f'{source}: GPU vendor unknown (gpu.txt, or the .vkcache beside a cache)')
            added.append((str(n), source, Catalog(folder), vendor_of(folder)))
        # Each vendor's own catalog comes first (its numbers stay), then the other vendor's.
        others = [(f'shipped-{v}', f, Catalog(f), VENDORS[v][0]) for v, f in shipped.items()]
        ours = [c for _, _, c, _ in others]
        formats = [target_formats([*ours, *map(Catalog, o.reference)]), target_formats(map(Catalog, recipes.values()))]
        for vendor, folder in shipped.items():
            number, place = VENDORS[vendor]
            cache = work / vendor / GAME
            cache.mkdir(parents=True)
            shutil.copyfile(folder / 'profile.bin', cache / 'profile.bin')
            print(f'== {vendor}: {folder}')
            self.seed(folder, cache)
            for name, source, catalog, source_vendor in [*(s for s in others if s[3] != number), *added]:
                rewriter = Rewriter(catalog, source_vendor == number, vendor == 'nvidia', formats)
                raw = work / f'add-{name}-{vendor}'
                self.write(raw, rewriter.run(), folder)
                print(f'-- {source}: {sum(n.endswith(".key") for n in rewriter.files)} pipelines', dict(+rewriter.counts))
                self.seed(raw, cache)
                if not name.startswith('shipped'):
                    ours.append(Catalog(raw))
            if vendor in recipes:
                catalog = Catalog(recipes[vendor])
                counts = drawn_here(catalog, ours)
                raw = work / f'recipes-drawn-{vendor}'
                files = used_files(catalog)
                if vendor not in o.recipe_pipelines:
                    files = {n: b for n, b in files.items() if not n.endswith('.key')}
                self.write(raw, files, folder)
                print(f'-- {o.recipes.name}: {len(catalog.keys)} pipelines' +
                      ('' if vendor in o.recipe_pipelines else ', only their shaders taken'), dict(counts))
                self.seed(raw, cache, fit=True)
            target = o.out / place
            target.mkdir(parents=True)
            print(f'-- {target}')
            self.lab('--export-catalog', cache, target)
            shutil.copyfile(folder / 'gpu.txt', target / 'gpu.txt')
            print(f'    {never_built(target)} pipelines no start builds taken out')
            twice, files = one_motion_format(target)
            print(f"    {twice} pipelines stored with both object motion formats kept once; {files['bbs']} shaders, {files['key']} pipelines")
            check_no_code(target)
            self.lab('--check-catalog', target)
        return 0


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--lab', type=Path, required=True)
    p.add_argument('--game', type=Path, required=True)
    p.add_argument('--eboot', type=Path, required=True)
    p.add_argument('--shipped', type=Path, required=True, help=f'a shader-catalog folder ({GAME}, amd\\{GAME})')
    p.add_argument('--recipes', type=Path, help="BB Vulkan's shader_recipes.bbrc")
    p.add_argument('--recipe-pipelines', nargs='*', choices=VENDORS, default=['nvidia'],
                   help="the vendors that get the recipes' pipelines, not only their shaders: those whose driver built them here")
    p.add_argument('--add', type=Path, action='append', default=[], help='a GPU cache or a catalog; may be given again')
    p.add_argument('--reference', type=Path, action='append', default=[],
                   help='a catalog only asked for target formats of the game without the lighter scene colour format')
    p.add_argument('--out', type=Path, required=True)
    p.add_argument('--work', type=Path, required=True)
    return Build(p.parse_args()).run()


if __name__ == '__main__':
    sys.exit(main())
