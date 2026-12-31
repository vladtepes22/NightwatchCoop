"""Converts BB Vulkan's shader recipes into a raw shader catalog of this engine.

lapothecary's BB Vulkan (GPL-3.0) ships data/shader_recipes.bbrc: the specializations and pipeline keys its
players' games drew with, without any shader code. Its shader compiler grew from the same base as ours and names
programs, specializations and keys the same way, so a record can be written as this engine's own catalog files:

  0x<program>_<n>.bbs    what a compile reads (native/capture.h), without the code
  0x<hash>.meta          the specialization
  g_/c_0x<hash>.key      the pipeline key

Nothing here is trusted as it is. bb-shader-lab --seed-cache compiles every state from the player's own game files,
computes its specialization again and keeps it only if it equals the recorded one; a pipeline key names its shaders
by those records. So a wrong record is one no draw asks for (tools/test_recipe_catalog.py; docs/pipeline_compiles.md).

What is copied and what is worked out:
  * the RuntimeInfo, the resources, the fetch shader's layout and the flattened user data are his record's. His
    engine packs PsColorBuffer without a gap (Linux); this one has the swizzle at byte 4 (Windows).
  * the vertex buffers' V#s are not in his records. The compile reads their number class, conversion and swizzle: a V# with
    those of the specialization is written.
  * the clip distance flag of a pixel shader depends on the GPU (only NVIDIA needs the emulation): set from the
    vertex shader's outputs for the vendor asked for.
  * a G-buffer vertex shader with object motion is his ordinary one with the motion flag set (he leaves those out).
Left out: shaders no pipeline names (the start loads a shader only with a pipeline of its program), hull and domain shaders whose constants' place is not known from our own catalog, pipelines with shaders
the engine generates (rectangle lists, a clip distance discard without a pixel shader), keys naming a shader without a record,
keys with the logic operation 0 (his own tools made them: none of 2,288 real pipelines of ours has it).

  python -I tools/recipe_catalog.py --vendor nvidia|amd --profile <catalog of that vendor> --out <empty folder> <shader_recipes.bbrc>

Then: bb-shader-lab --seed-cache <out> <cache> <game> <eboot.elf>, and --export-catalog <cache> <catalog>.
"""
import argparse
import collections
import shutil
import struct
import sys
import zlib
from pathlib import Path

MASK = (1 << 64) - 1
RUNTIME = 280                      # sizeof(RuntimeInfo)
KEY = 352                          # sizeof(GraphicsPipelineKey)
CAPTURE_VERSION, META_VERSION, BINARY_VERSION, KEY_VERSION = 5, 8, 7, 6
FRAGMENT, VERTEX, GEOMETRY, EXPORT, HULL, LOCAL, COMPUTE = range(7)     # HwStage
SW_FRAGMENT, SW_CONTROL, SW_EVAL, SW_VERTEX, SW_GEOMETRY, SW_COMPUTE = range(6)
HW = 64                            # RuntimeInfo::hw
FS_INPUTS, FS_COLORS = HW + 12, HW + 140
FS_CLIP, FS_MOTION = HW + 212, HW + 213
VS_OUTPUTS, VS_CLIP_PLANES, VS_MOTION = HW + 4, HW + 20, HW + 24
CLIP_DISTANCES = range(15, 23)     # Output::ClipDist0..7
MOTION_TARGET = 7
RECT_LIST, QUAD_LIST = 17, 19
LOGIC_COPY = 0xCC                  # ColorControl::LogicOp of every draw of the game
MOTION_COLOR = bytes.fromhex('0b01000004050607')  # MotionTarget::SetAttachment, the default (packed) format
NO_FETCH = 0xFFFFFFFF
FETCH_DATA = 40                    # sizeof(FetchShaderData)
MOST_GUESSES = 3


def hash_combine(seed, value):
    return seed ^ ((value + 0x9E3779B9 + (seed << 12) + (seed >> 4)) & MASK)


class Reader:
    def __init__(self, data, at=0):
        self.data, self.at = data, at

    def take(self, size):
        part = self.data[self.at:self.at + size]
        if len(part) != size:
            raise ValueError('record cut short')
        self.at += size
        return part

    def unpack(self, fmt):
        return struct.unpack('<' + fmt, self.take(struct.calcsize('<' + fmt)))

    def items(self, size):
        count, = self.unpack('Q')
        if count > 4096:
            raise ValueError('record with a wrong count')
        return [self.take(size) for _ in range(count)]


class Spec:
    """StageSpecialization as both engines store it."""

    def __init__(self, reader):
        self.start = reader.unpack('III')
        self.runtime = reader.take(RUNTIME)
        length, = reader.unpack('Q')
        if length != 128:
            raise ValueError('not a specialization')
        self.bits = reader.take(128)
        self.fetch_size, = reader.unpack('Q')
        self.fetch = None
        if self.fetch_size:
            size, vertex, instance = reader.unpack('Ibb')
            self.fetch = (size, vertex, instance, reader.items(9))
        self.attribs, self.buffers = reader.items(12), reader.items(12)
        self.images, self.fmasks, self.samplers = reader.items(24), reader.items(8), reader.items(1)

    def bytes(self):
        out = [struct.pack('<III', *self.start), self.runtime, struct.pack('<Q', 128), self.bits,
               struct.pack('<Q', self.fetch_size)]
        if self.fetch:
            size, vertex, instance, attributes = self.fetch
            out += [struct.pack('<IbbQ', size, vertex, instance, len(attributes)), *attributes]
        for items in (self.attribs, self.buffers, self.images, self.fmasks, self.samplers):
            out += [struct.pack('<Q', len(items)), *items]
        return b''.join(out)

    def copy(self, runtime):
        other = object.__new__(Spec)
        other.__dict__.update(self.__dict__, runtime=runtime)
        return other

    def bound(self, binding):
        return self.bits[127 - binding] == ord('1')  # std::bitset::to_string: the last one first

    def no_bindings(self):
        return not (self.buffers or self.images or self.fmasks or self.samplers)

    def identity(self):
        """Equal exactly when StageSpecialization::operator== says so."""
        images = len(self.buffers)
        fetch = self.fetch and (self.fetch[1:3], tuple(a[:6] for a in self.fetch[3]))
        return (runtime_identity(self.runtime), tuple(self.attribs), fetch, tuple(self.fmasks),
                None if self.no_bindings() else self.start,
                tuple(buffer_identity(b) if self.bound(i) else None for i, b in enumerate(self.buffers)),
                tuple(b if self.bound(images + i) else None for i, b in enumerate(self.images)),
                tuple(self.samplers))


def runtime_identity(r):
    sw, hw = struct.unpack_from('<II', r)
    software = {SW_VERTEX: r[36:49], SW_CONTROL: r[36:53] + r[56:64], SW_EVAL: r[36:52]}.get(sw, b'')
    h = r[HW:]
    if hw == FRAGMENT:
        inputs = min(struct.unpack_from('<I', h, 8)[0], 32)
        hardware = h[:12 + 4 * inputs] + h[140:215]
    else:
        hardware = {LOCAL: h[:4], EXPORT: h[:4], VERTEX: h[:18] + h[20:25], COMPUTE: h[4:19],
                    GEOMETRY: h[:16] + h[20:24] + h[32:52] + h[72:80]}.get(hw, b'')
    return sw, hw, r[8:36], software, hardware


def buffer_identity(b):
    word, = struct.unpack_from('<I', b)
    formatted, swizzled = word >> 14 & 1, word >> 15 & 1
    return word & 0xFFFF, (word >> 16 & 0x3FF, b[4:12]) if formatted else None, word >> 26 & 15 if swizzled else None


def clean_color(b):
    return b[:3] + b'\0' + b[3:7]


def clean_spec(spec):
    """His record as this engine writes it: colour buffers with the Windows layout, no process addresses, no `paged` bit."""
    r = bytearray(spec.runtime)
    hw, = struct.unpack_from('<I', r, 4)
    if hw == FRAGMENT:
        for i in range(8):
            at = FS_COLORS + 8 * i
            r[at:at + 8] = clean_color(bytes(r[at:at + 8]))
        r[HW + 214:] = bytes(RUNTIME - HW - 214)  # depth_first: not in his engine, an opt-in switch of this one
    elif hw == GEOMETRY:
        r[HW + 56:HW + 72] = bytes(16)  # vs_copy: an address; the lab puts the copy shader back by its hash
    spec.runtime = bytes(r)
    if spec.fetch:
        # Typed loads: the fetch shaders his offline baker makes up. The game's never have them (none in 5,061
        # attributes of our own records) and the compare skips the fields: the number class says the same.
        spec.fetch_size = FETCH_DATA  # another build's sizeof in a few records; the fields are the same
        spec.fetch = (*spec.fetch[:3], [a[:6] + b'\0\0\0' for a in spec.fetch[3]])
    spec.attribs = [a[:9] + b'\0\0\0' for a in spec.attribs]
    spec.buffers = [struct.pack('<I', struct.unpack_from('<I', b)[0] & 0x3FFFFFFF) + b[4:] for b in spec.buffers]


class Stage:
    def __init__(self, payload):
        reader = Reader(payload)
        (self.program, self.hash, _, self.perm, self.fetch_sgpr, self.hw, self.sw, self.mrt_mask,
         self.flags) = reader.unpack('QQQIIBBBB')
        self.spec = Spec(reader)
        count, = reader.unpack('Q')
        self.flat = list(struct.unpack(f'<{count}I', reader.take(4 * count)))
        if reader.at != len(payload):
            raise ValueError('record longer than its fields')
        clean_spec(self.spec)
        self.recorded = (len(self.spec.buffers), bindings(self.spec))  # as the later stages of its session count it
        if self.hw == FRAGMENT and self.spec.runtime[FS_CLIP]:
            self.spec.runtime = without_injected_input(self.spec.runtime, self.perm)

    def variant(self, runtime=None, start=None):
        other = object.__new__(Stage)
        other.__dict__.update(self.__dict__, spec=self.spec.copy(runtime or self.spec.runtime))
        if start is not None:
            other.spec.start = start
        return other


def bindings(spec):
    return len(spec.buffers) + len(spec.images) + len(spec.samplers)


def drop_extra_buffers(stages):
    """One session's compiler gave some shaders one more engine buffer, last and without a descriptor. Of every program it
    touched that we know, the file has a record without it too, and that is what this compiler makes."""
    fewest = {}
    for s in stages:
        fewest[s.program] = min(len(s.spec.buffers), fewest.get(s.program, 99))
    for s in stages:
        spec, keep, have = s.spec, fewest[s.program], len(s.spec.buffers)
        if have > keep and not any(spec.bound(i) for i in range(keep, have)):
            bits = spec.bits[::-1]
            spec.bits = (bits[:keep] + bits[have:] + b'0' * (have - keep))[::-1]
            spec.buffers = spec.buffers[:keep]


def without_injected_input(runtime, perm):
    """The clip distance emulation counts its own input while the first permutation compiles; a draw never has it.
    That entry of the inputs is empty (a second parameter 0)."""
    count, = struct.unpack_from('<I', runtime, HW + 8)
    if count and count <= 32 and not any(runtime[FS_INPUTS + 4 * (count - 1):FS_INPUTS + 4 * count]) and (count > 1 or perm == 0):
        return runtime[:HW + 8] + struct.pack('<I', count - 1) + runtime[HW + 12:]
    return runtime


def with_byte(runtime, at, value):
    return runtime[:at] + bytes([value]) + runtime[at + 1:]


def fnv1a(data):
    h = 2166136261
    for b in data:
        h = (h ^ b) * 16777619 & 0xFFFFFFFF
    return h


def read_recipes(path):
    """(stages, graphics keys, compute keys) of a .bbrc file; damaged records are skipped."""
    data = Path(path).read_bytes()
    magic, version = struct.unpack_from('<4sI', data)
    if magic not in (b'BBRC', b'BBRZ') or version != 1:
        raise SystemExit(f'{path}: not a recipe file of version 1')
    stream = zlib.decompress(data[20:]) if magic == b'BBRZ' else data[16:]
    stages, graphics, compute, damaged, at = [], [], [], 0, 0
    while at + 12 <= len(stream):
        kind, _, _, size, check = struct.unpack_from('<BBHII', stream, at)
        payload = stream[at + 12:at + 12 + size]
        at += 12 + size
        if len(payload) != size or fnv1a(payload) != check:
            damaged += 1
            continue
        try:
            if kind == 1:
                stages.append(Stage(payload))
            elif kind == 2 and size >= 8 + KEY:
                graphics.append(payload[8:8 + KEY])
            elif kind == 3:
                compute.append(struct.unpack_from('<Q', payload)[0])
        except ValueError:
            damaged += 1
    return stages, graphics, compute, damaged


def tess_places(catalogs):
    """program -> (SGPR, dword offset) of the tessellation constants' V#, from our own states."""
    places = {}
    for catalog in catalogs:
        for path in Path(catalog).glob('*.bbs'):
            b = path.read_bytes()
            _, version, _, _, program, runtime, users, code, fetch, _, flat = struct.unpack_from('<4sIIIQ6I', b)
            at = 48 + runtime + 4 * (users + code + fetch + flat)
            if version < 4 or len(b) < at + 4:
                continue
            at += 4 + 24 * struct.unpack_from('<I', b, at)[0]
            size, sgpr, offset = struct.unpack_from('<3I', b, at)
            if size:
                places[program] = (sgpr, offset)
    return places


def vertex_sharp(attrib):
    """A V# of float4 / int4 / uint4 that gives this VsAttribSpecialization (a null one for an unbound buffer)."""
    if not any(attrib[4:9]):
        return struct.pack('<4I', 1, 0, 0, 0)
    number = {0: 7, 1: 5, 2: 4}[attrib[4]]  # Float, Sint, Uint
    r, g, b, a = attrib[5:9]
    return struct.pack('<4I', 0x1000, 16 << 16, 1024, r | g << 3 | b << 6 | a << 9 | number << 12 | 14 << 15)


def state_bytes(stage, tess):
    """The .bbs file (native/capture.h, version 5) without code, or None when something it needs is not known."""
    spec, flat = stage.spec, stage.flat + [0] * (16 - len(stage.flat))
    sharps, words = b'', b''
    if spec.fetch:
        placed = {}
        for attribute, attrib in zip(spec.fetch[3], spec.attribs):
            if attribute[3] >= 104 or placed.setdefault(attribute[3:5], attrib[4:9]) != attrib[4:9]:
                return None
            sharps += struct.pack('<II', attribute[3], attribute[4]) + vertex_sharp(attrib)
    if stage.sw in (SW_CONTROL, SW_EVAL):
        if stage.program not in tess:
            return None
        r = spec.runtime
        if stage.sw == SW_CONTROL:
            cp_stride, ls_stride, output_base = struct.unpack_from('<I', r, 36)[0], *struct.unpack_from('<II', r, 56)
        else:
            cp_stride, ls_stride, output_base = struct.unpack_from('<I', r, 36)[0], 0, 0
        words = struct.pack('<7I', 36, *tess[stage.program], 0, 0, 36, 0) + struct.pack(
            '<9I', ls_stride, cp_stride, 0, output_base, 0, 0, 0, 0, 0)
    else:
        words = bytes(28)
    header = struct.pack('<4sIIIQ6I', b'BBS1', CAPTURE_VERSION, stage.hw, stage.sw, stage.program, RUNTIME, 16, 0, 0,
                         stage.fetch_sgpr if stage.flags & 1 else NO_FETCH, len(flat))
    count = len(spec.fetch[3]) if spec.fetch else 0
    return (header + spec.runtime + struct.pack(f'<16I{len(flat)}I', *flat[:16], *flat) +
            struct.pack('<I', count) + sharps + words)


def writes_clip_distances(stages):
    """BuildRuntimeInfo's rule for the pixel shader's clip_distance_emulation (on the vendor that needs it)."""
    vertex, geometry = stages.get(SW_VERTEX), stages.get(SW_GEOMETRY)
    if vertex is None:
        return False
    if SW_CONTROL in stages:
        vertex = stages.get(SW_EVAL)
        if vertex is None or vertex.hw != VERTEX:
            return False
        return bool(struct.unpack_from('<I', vertex.spec.runtime, VS_CLIP_PLANES)[0])
    source = geometry or vertex
    distances = any(b in CLIP_DISTANCES for b in source.spec.runtime[VS_OUTPUTS:VS_OUTPUTS + 12])
    planes = geometry is None and struct.unpack_from('<I', vertex.spec.runtime, VS_CLIP_PLANES)[0]
    return bool(distances or planes)


def with_motion_target(key):
    """A GraphicsPipelineKey with the object motion target's format of today: the start gives it to every key it reads
    (LoadGraphicsPipeline), so a key with the older one would be the same pipeline a second time."""
    if not struct.unpack_from('<I', key, 336)[0] & 1:
        return key
    at = 184 + 8 * MOTION_TARGET
    key = key[:at] + MOTION_COLOR + key[at + 8:]
    at = 280 + 4 * MOTION_TARGET
    return key[:at] + struct.pack('<I', 3) + key[at + 4:]


def key_support(fragment):
    """GraphicsPipeline::SerializationSupport of a pipeline without generated shaders and with dynamic vertex input:
    one sample, sample shading as the pixel shader's address flags ask."""
    flags = struct.unpack_from('<I', fragment.spec.runtime, HW + 4)[0] if fragment else 0
    return bytes(24) + struct.pack('<IIfII', 1, int(bool(flags & 0x11)), 0.0, 0, 0) + bytes(24)


class Converter:
    def __init__(self, vendor, tess):
        self.clip_emulation = vendor == 'nvidia'
        self.tess = tess
        self.files, self.placed, self.next = {}, {}, collections.Counter()
        self.counts = collections.Counter()

    def place(self, stage):
        """Writes the stage's state and specialization once; its permutation hash, or 0."""
        identity = (stage.program, stage.spec.identity())
        if identity in self.placed:
            return self.placed[identity]
        state = state_bytes(stage, self.tess)
        if state is None:
            self.counts['shaders left out: constants not known'] += 1
            self.placed[identity] = 0
            return 0
        perm = self.next[stage.program]
        self.next[stage.program] += 1
        value = hash_combine(stage.program, perm)
        self.files[f'0x{stage.program:016x}_{perm}.bbs'] = state
        self.files[f'0x{value:016x}.meta'] = struct.pack('<IIQQ', META_VERSION, BINARY_VERSION, value,
                                                         perm) + stage.spec.bytes()
        self.counts['shaders'] += 1
        self.placed[identity] = value
        return value

    def for_vendor(self, stage, clip):
        """A pixel shader's record with this vendor's clip distance flag (clip: what the pipeline's vertex shader asks)."""
        value = int(self.clip_emulation and clip)
        return stage if value == stage.spec.runtime[FS_CLIP] else stage.variant(with_byte(stage.spec.runtime, FS_CLIP, value))

    def combinations(self, key, by_hash, programs):
        """The stages a key can mean. A hash names a program and its permutation's number in the session that drew it; the
        file joins many sessions, so the number may mean several records, or one kept under another session's number
        (then every record of the program is tried). Wrong combinations that pass name a pipeline no draw selects;
        most fail the checks here. Of the pipelines that four or more records of the program fit, 4% were in our own
        records, of the others 34%: those are left out (MOST_GUESSES)."""
        found = self.matching(key, by_hash, programs, False)
        if not found:
            found = self.matching(key, by_hash, programs, True)
            if not found:
                self.counts['pipelines left out: a shader without a record'] += 1
            elif len(found) > MOST_GUESSES:
                self.counts['pipelines left out: too many records it could mean'] += 1
                return []
        return found

    def matching(self, key, by_hash, programs, any_number):
        hashes = struct.unpack_from('<6Q', key)
        motion = struct.unpack_from('<I', key, 336)[0] & 1
        chosen = [{}]
        for sw, value in enumerate(hashes[:5]):
            if not value:
                continue
            records = programs.get(self.program_of(value, programs), ()) if any_number else by_hash.get(value, ())
            candidates = [s for s in records if s.sw == sw]
            if sw == SW_VERTEX and motion:
                candidates = [s.variant(with_byte(s.spec.runtime, VS_MOTION, 1))
                              for s in programs.get(self.program_of(value, programs), ()) if s.hw == VERTEX and s.sw == sw]
            grown = []
            for stages in chosen:
                expected = tuple(sum(s.recorded[i] for s in stages.values()) for i in (1, 0))
                now = (sum(bindings(s.spec) for s in stages.values()), sum(len(s.spec.buffers) for s in stages.values()))
                for s in candidates:
                    if (s.spec.start[:2] in (expected, now) or s.spec.no_bindings()) and (sw or self.fits_key(s, key, motion)):
                        grown.append({**stages, sw: s.variant(start=(*now, s.spec.start[2]))})
            chosen = grown
        return chosen

    def program_of(self, value, programs):
        if not hasattr(self, 'names'):
            self.names = {hash_combine(p, n): p for p in programs for n in range(512)}
        return self.names.get(value)

    @staticmethod
    def fits_key(fragment, key, motion):
        r, mask = fragment.spec.runtime, struct.unpack_from('<I', key, 332)[0]
        if r[FS_MOTION] != motion or fragment.mrt_mask != (mask & ~(1 << MOTION_TARGET) if motion else mask):
            return False
        return all(r[FS_COLORS + 8 * i:FS_COLORS + 8 * i + 8] == key[184 + 8 * i:192 + 8 * i]
                   for i in range(8) if fragment.mrt_mask >> i & 1)

    def convert(self, stages, graphics, compute):
        drop_extra_buffers(stages)
        by_hash, programs = collections.defaultdict(list), collections.defaultdict(list)
        for s in stages:
            by_hash[s.hash].append(s)
            programs[s.program].append(s)
        for key in graphics:
            # A driver without dynamic vertex input keys the vertex formats too; the others leave them zero.
            key = key[:48] + bytes(128) + key[176:184] + b''.join(
                clean_color(key[184 + 8 * i:192 + 8 * i]) for i in range(8)) + key[248:]
            if key[344] & 31 in (RECT_LIST, QUAD_LIST):
                self.counts['pipelines left out: generated shaders'] += 1
                continue
            if key[320] != 1:
                self.counts['pipelines left out: multisampled'] += 1
                continue
            if struct.unpack_from('<I', key, 316)[0] != LOGIC_COPY:
                self.counts['pipelines left out: a logic operation no draw of the game has'] += 1
                continue
            key = with_motion_target(key)
            combinations = self.combinations(key, by_hash, programs)
            for found in combinations:
                self.pipeline(key, found)
        for value in compute:
            for s in by_hash.get(value, ()):
                target = self.place(s) if s.hw == COMPUTE else 0
                if target:
                    self.files[f'c_0x{target:016x}.key'] = struct.pack('<IIQ', KEY_VERSION, 1, target)

    def pipeline(self, key, found):
        clip = writes_clip_distances(found)
        fragment = found.get(SW_FRAGMENT)
        if fragment is None and clip and self.clip_emulation:
            self.counts['pipelines left out: generated shaders'] += 1
            return
        if fragment is not None:
            fragment = found[SW_FRAGMENT] = self.for_vendor(fragment, clip)
        hashes = [0] * 6
        for sw, stage in found.items():
            hashes[sw] = self.place(stage)
            if not hashes[sw]:
                self.counts['pipelines left out: a shader left out'] += 1
                return
        body = struct.pack('<6Q', *hashes) + key[48:]
        # Named by the lab when it is seeded (the hash is XXH3); unique here.
        name = f'g_0x{fnv1a(body):08x}{zlib.crc32(body):08x}.key'
        self.files[name] = struct.pack('<II', KEY_VERSION, 0) + body + key_support(fragment)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--vendor', choices=('nvidia', 'amd'), required=True)
    p.add_argument('--profile', type=Path, required=True, help="that vendor's shipped catalog (profile.bin, gpu.txt)")
    p.add_argument('--tess', type=Path, nargs='*', default=[], help='more catalogs of ours, for the tessellation constants')
    p.add_argument('--out', type=Path, required=True)
    p.add_argument('recipes', type=Path)
    a = p.parse_args()
    if a.out.is_dir() and any(a.out.iterdir()):
        raise SystemExit(f'{a.out} is not empty')
    stages, graphics, compute, damaged = read_recipes(a.recipes)
    converter = Converter(a.vendor, tess_places([a.profile, *a.tess]))
    converter.convert(stages, graphics, compute)
    a.out.mkdir(parents=True, exist_ok=True)
    for name, data in converter.files.items():
        (a.out / name).write_bytes(data)
    for name in ('profile.bin', 'gpu.txt'):
        shutil.copyfile(a.profile / name, a.out / name)
    (a.out / 'files.txt').write_text(''.join(n + '\n' for n in sorted([*converter.files, 'profile.bin'])), newline='\n')
    keys = sum(n.endswith('.key') for n in converter.files)
    programs = len({n.split('_')[0] for n in converter.files if n.endswith('.bbs')})
    print(f'{a.recipes.name}: {len(stages)} shaders, {len(graphics)} graphics and {len(compute)} compute pipelines '
          f'({damaged} damaged records)')
    print(f'{a.out}: {converter.counts.pop("shaders")} shaders of {programs} programs, {keys} pipelines')
    for what, count in sorted(converter.counts.items()):
        print(f'  {count} {what}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
