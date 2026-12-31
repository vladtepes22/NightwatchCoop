"""The recipe converter on small made-up records: what it copies, what it works out, what it leaves out."""
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import recipe_catalog as rc  # noqa: E402

HDR = bytes.fromhex('cc8100')            # 16_16_16_16 float, its export format
RGBA = bytes([4, 5, 6, 7])


def vector(items):
    return struct.pack('<Q', len(items)) + b''.join(items)


def runtime(hw, sw, **at):
    r = bytearray(rc.RUNTIME)
    struct.pack_into('<II', r, 0, sw, hw)
    for name, value in at.items():
        offset = int(name[1:])
        r[offset:offset + len(value)] = value
    return bytes(r)


def pixel(inputs=2, clip=0, motion=0, color=HDR + RGBA + b'\0', last=b'\1\0\0\0'):
    entries = [bytes([i, 0, 0, 0]) for i in range(inputs - 1)] + [last]
    return runtime(rc.FRAGMENT, rc.SW_FRAGMENT, **{
        f'_{rc.HW + 8}': struct.pack('<I', inputs), f'_{rc.FS_INPUTS}': b''.join(entries),
        f'_{rc.FS_COLORS}': color, f'_{rc.FS_CLIP}': bytes([clip]), f'_{rc.FS_MOTION}': bytes([motion])})


def vertex(clip_distance=0):
    return runtime(rc.VERTEX, rc.SW_VERTEX, **{f'_{rc.VS_OUTPUTS}': bytes([15 if clip_distance else 0])})


def spec(run, start=(0, 0, 0), attributes=(), attribs=(), buffers=(), bits=0):
    fetch = struct.pack('<QIbb', 40, 64, -1, -1) + vector(attributes) if attributes else struct.pack('<Q', 0)
    return (struct.pack('<III', *start) + run + struct.pack('<Q', 128) + format(bits, '0128b').encode() + fetch +
            vector(attribs) + vector(buffers) + vector([]) + vector([]) + vector([]))


def stage(program, perm, run, mask=0, flags=0, **more):
    sw, hw = struct.unpack_from('<II', run)
    flat = list(range(20))
    return 1, struct.pack('<QQQIIBBBB', program, rc.hash_combine(program, perm), 0, perm, 0, hw, sw, mask,
                          flags) + spec(run, **more) + struct.pack('<Q20I', 20, *flat)


def pipeline(pixel_hash, vertex_hash, mask=1, motion=0, prim=4, formats=0):
    key = bytearray(rc.KEY)
    struct.pack_into('<QQQQ', key, 0, pixel_hash, 0, 0, vertex_hash)
    struct.pack_into('<I', key, 48, formats)
    key[184:192] = HDR + RGBA + b'\0'
    key[320] = key[321] = 1
    struct.pack_into('<II', key, 332, mask | (motion << 7), motion)
    key[316] = rc.LOGIC_COPY
    key[344] = prim
    return 2, bytes(8) + bytes(key) + bytes(100)


ONE_BUFFER = [struct.pack('<I', 16 | 1 << 30) + bytes(8)]   # stride 16, his `paged` bit
AFTER = (1, 1, 0)                                            # the vertex shader's bindings after the pixel shader's


class RecipeCatalogTest(unittest.TestCase):
    def convert(self, records, vendor='nvidia', tess=None):
        stream = b''.join(struct.pack('<BBHII', kind, 0, 0, len(p), rc.fnv1a(p)) + p for kind, p in records)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'r.bbrc'
            path.write_bytes(struct.pack('<4sIIII', b'BBRZ', 1, 7, 5, len(stream)) + zlib.compress(stream))
            stages, graphics, compute, self.damaged = rc.read_recipes(path)
        c = rc.Converter(vendor, tess or {})
        c.convert(stages, graphics, compute)
        self.counts = c.counts
        return c.files

    def specs(self, files):
        return {n: rc.Spec(rc.Reader(b, 24)) for n, b in files.items() if n.endswith('.meta')}

    def keys(self, files):
        """(pixel specialization, vertex specialization, key) of every pipeline."""
        specs = self.specs(files)
        out = []
        for name, b in files.items():
            if name.startswith('g_'):
                h = struct.unpack_from('<6Q', b, 8)
                out.append((specs.get(f'0x{h[0]:016x}.meta'), specs[f'0x{h[3]:016x}.meta'], b))
        return out

    def draw(self, pixel_run=None, vertex_run=None, vertex_perm=0, **key):
        return [stage(1, 0, pixel_run or pixel(), mask=1, buffers=ONE_BUFFER, bits=1),
                stage(2, vertex_perm, vertex_run or vertex(), start=AFTER),
                pipeline(rc.hash_combine(1, 0), rc.hash_combine(2, 0), **key)]

    def test_state_and_layout(self):
        files = self.convert(self.draw())
        state = files['0x0000000000000001_0.bbs']
        magic, version, hw, sw, program, size, users, code, fetch, sgpr, flat = struct.unpack_from('<4sIIIQ6I', state)
        self.assertEqual((magic, version, hw, sw, program, size), (b'BBS1', 5, 0, 0, 1, rc.RUNTIME))
        self.assertEqual((users, code, fetch, sgpr, flat), (16, 0, 0, rc.NO_FETCH, 20))  # no code
        self.assertEqual(struct.unpack_from('<16I', state, 48 + rc.RUNTIME), tuple(range(16)))
        (fs, vs, key), = self.keys(files)
        # The swizzle moves to byte 4 in the RuntimeInfo and the key alike; the `paged` bit goes.
        self.assertEqual(fs.runtime[rc.FS_COLORS:rc.FS_COLORS + 8], HDR + b'\0' + RGBA)
        self.assertEqual(key[8 + 184:8 + 192], HDR + b'\0' + RGBA)
        self.assertEqual(struct.unpack_from('<I', fs.buffers[0])[0], 16)
        self.assertEqual(len(key), 428)

    def test_vertex_sharp_reads_back(self):
        attribute = bytes([0, 4, 4, 8, 12, 0, 0, 14, 7])  # a typed load his baker made up
        attrib = struct.pack('<I', 0) + bytes([2, *RGBA]) + b'\x4d\x48\xed'  # padding his engine left behind
        records = self.draw()
        records[1] = stage(2, 0, vertex(), flags=1, start=AFTER, attributes=[attribute], attribs=[attrib])
        files = self.convert(records)
        state = files['0x0000000000000002_0.bbs']
        count, sgpr, offset, _, w1, records, w3 = struct.unpack_from('<7I', state, 48 + rc.RUNTIME + 4 * 36)
        self.assertEqual((count, sgpr, offset, w1 >> 16 & 0x3FFF), (1, 8, 12, 16))
        self.assertTrue(records)
        self.assertEqual((w3 >> 12 & 7, w3 >> 15 & 15, w3 & 0xFFF), (4, 14, 0o7654))  # UINT, not a converting format
        (_, vs, _), = self.keys(files)
        self.assertEqual((vs.attribs[0][9:], vs.fetch[3][0][6:]), (bytes(3), bytes(3)))

    def test_clip_distance_flag_follows_the_vendor(self):
        # Recorded where no emulation is needed, used on NVIDIA, and the other way round.
        for recorded in (0, 1):
            records = self.draw(pixel(clip=recorded), vertex(clip_distance=1))
            for vendor, wanted in (('nvidia', 1), ('amd', 0)):
                (fs, _, _), = self.keys(self.convert(records, vendor))
                self.assertEqual(fs.runtime[rc.FS_CLIP], wanted)

    def test_injected_input_is_not_counted(self):
        (fs, _, _), = self.keys(self.convert(self.draw(pixel(inputs=3, clip=1, last=bytes(4)), vertex(1))))
        self.assertEqual(struct.unpack_from('<I', fs.runtime, rc.HW + 8)[0], 2)

    def test_motion_vertex_shader_from_the_ordinary_one(self):
        (fs, vs, key), = self.keys(self.convert(self.draw(pixel(motion=1), vertex_perm=5, motion=1)))
        self.assertEqual((fs.runtime[rc.FS_MOTION], vs.runtime[rc.VS_MOTION]), (1, 1))

    def test_number_of_another_session(self):
        # The key's vertex shader number has no record: the program's record that fits the bindings is taken.
        records = self.draw(vertex_perm=7) + [stage(2, 8, vertex(), start=(3, 3, 0), buffers=ONE_BUFFER, bits=1)]
        (_, vs, _), = self.keys(self.convert(records))
        self.assertEqual(vs.start, AFTER)
        # Too many that fit: not guessed.
        for i in range(rc.MOST_GUESSES):
            run = bytearray(vertex())
            run[rc.VS_CLIP_PLANES] = i + 1
            records.append(stage(2, 10 + i, bytes(run), start=AFTER))
        self.assertFalse(self.keys(self.convert(records, 'amd')))

    def test_extra_engine_buffer_of_one_session(self):
        records = self.draw()
        extra = stage(1, 1, pixel(color=HDR + RGBA[::-1] + b'\0'), mask=1, buffers=ONE_BUFFER + [bytes(12)], bits=1)
        records += [extra, stage(2, 1, vertex(), start=(2, 2, 0))]
        key = bytearray(pipeline(rc.hash_combine(1, 1), rc.hash_combine(2, 1))[1])
        key[8 + 184:8 + 192] = HDR + RGBA[::-1] + b'\0'
        keys = self.keys(self.convert(records + [(2, bytes(key))]))
        self.assertEqual([(len(fs.buffers), vs.start) for fs, vs, _ in keys], [(1, AFTER)] * 2)

    def test_left_out(self):
        self.assertFalse(self.keys(self.convert(self.draw(prim=rc.RECT_LIST))))
        self.assertFalse(self.keys(self.convert(self.draw(mask=3))))  # targets the pixel shader does not write
        self.assertFalse(self.convert(self.draw()[:2]))  # shaders without a pipeline
        hull = rc.Stage(stage(9, 0, runtime(rc.HULL, rc.SW_CONTROL))[1])
        self.assertIsNone(rc.state_bytes(hull, {}))
        self.assertTrue(rc.state_bytes(hull, {9: (104, 8)}))
        damaged = bytearray(self.draw()[0][1])
        self.convert([(1, bytes(damaged[:50]))])
        self.assertEqual(self.damaged, 1)

    def test_vertex_formats_of_other_drivers(self):
        same = self.convert(self.draw() + [pipeline(rc.hash_combine(1, 0), rc.hash_combine(2, 0), formats=37)])
        self.assertEqual(len(self.keys(same)), 1)


if __name__ == '__main__':
    unittest.main()
