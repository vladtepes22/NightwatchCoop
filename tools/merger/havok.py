"""Havok 2014.1 packfile reader and writer adapted from our hkxedit tools."""
import re
import struct


def require(ok, message):
    if not ok:
        raise ValueError(message)


def align(n):
    return (n + 15) & ~15


class Section:
    def __init__(self, raw, header):
        self.header = header
        self.tag = raw[header:header + 19].split(b"\0")[0].decode("ascii")
        self.start, *self.offsets = struct.unpack_from("<7i", raw, header + 20)
        require(self.start >= 0 and self.offsets == sorted(self.offsets),
                "invalid section offsets")
        require(self.offsets[0] >= 0 and self.start + self.offsets[-1] <= len(raw),
                "section outside file")
        self.data = bytearray(raw[self.start:self.start + self.offsets[0]])
        self.tables = []
        self.padding = []
        for i, width in enumerate((8, 12, 12)):
            lo, hi = self.offsets[i:i + 2]
            table = raw[self.start + lo:self.start + hi]
            rows = []
            pos = 0
            while pos + width <= len(table):
                if struct.unpack_from("<i", table, pos)[0] == -1:
                    break
                rows.append(struct.unpack_from("<" + "i" * (width // 4), table, pos))
                pos += width
            pad = table[pos:]
            require(all(b == 255 for b in pad), "non-FF fixup padding")
            self.tables.append(rows)
            self.padding.append(pad)
        self.tail = raw[self.start + self.offsets[3]:self.start + self.offsets[-1]]
        self.dirty = False

    def serialize(self):
        result = bytearray(self.data)
        offsets = [len(result)]
        for i, rows in enumerate(self.tables):
            for row in rows:
                result.extend(struct.pack("<" + "i" * len(row), *row))
            if self.dirty:
                result.extend(b"\xff" * (align(len(result)) - len(result)))
            else:
                result.extend(self.padding[i])
            offsets.append(len(result))
        old_exports = self.offsets[3]
        result.extend(self.tail)
        offsets.extend(offsets[3] + x - old_exports for x in self.offsets[4:])
        return bytes(result), offsets


class Packfile:
    def __init__(self, raw):
        self.raw = raw
        require(len(raw) >= 64 and raw[:8] == bytes.fromhex("57e0e05710c0c010"),
                "not a Havok packfile")
        require(struct.unpack_from("<i", raw, 12)[0] == 11
                and raw[16:18] == b"\x08\x01"
                and raw[40:56].split(b"\0")[0] == b"hk_2014.1.0-r1",
                "requires little-endian 64-bit Havok 2014.1")
        count = struct.unpack_from("<i", raw, 20)[0]
        pred = struct.unpack_from("<h", raw, 62)[0]
        base = 64 + (pred if pred != -1 else 0)
        require(0 < count < 100 and base + count * 64 <= len(raw), "bad section headers")
        self.sections = [Section(raw, base + i * 64) for i in range(count)]
        names = [s.tag for s in self.sections]
        self.di = names.index("__data__")
        self.ci = names.index("__classnames__")
        self.data = self.sections[self.di]
        self.validate()
        self.cls = {}
        for obj, sc, target in self.data.tables[2]:
            names = self.sections[sc].data
            self.cls[obj] = bytes(names[target:names.index(0, target)]).decode("ascii")
        self.objects = sorted(self.cls)
        self.ends = dict(zip(self.objects, self.objects[1:] + [len(self.data.data)]))
        self.local = dict(self.data.tables[0])
        self.global_ = {s: (sc, t) for s, sc, t in self.data.tables[1]}
        self.local_sources = sorted(self.local)
        self.global_sources = sorted(self.global_)

    def validate(self):
        for sec in self.sections:
            for rows in sec.tables:
                require(len({r[0] for r in rows}) == len(rows), "duplicate fixup source")
            for s, t in sec.tables[0]:
                require(0 <= s <= len(sec.data) - 8 and 0 <= t < len(sec.data),
                        "local fixup outside data")
            for s, sc, t in sec.tables[1]:
                require(0 <= s <= len(sec.data) - 8 and 0 <= sc < len(self.sections),
                        "invalid global fixup source/section")
                require(0 <= t < len(self.sections[sc].data), "global target outside data")
            for s, sc, t in sec.tables[2]:
                require(0 <= s < len(sec.data) and 0 <= sc < len(self.sections),
                        "invalid virtual fixup")
                target = self.sections[sc].data
                require(0 <= t < len(target) and target.find(b"\0", t) != -1,
                        "invalid virtual class name")
            require(not ({r[0] for r in sec.tables[0]} & {r[0] for r in sec.tables[1]}),
                    "overlapping local/global fixups")

    def serialize(self):
        # Keep header bytes, inter-section gaps, exports/imports and file trailer.
        result = bytearray()
        cursor = 0
        updates = []
        for sec in self.sections:
            require(sec.start >= cursor, "overlapping or unordered sections")
            result.extend(self.raw[cursor:sec.start])
            start = len(result)
            blob, offsets = sec.serialize()
            result.extend(blob)
            updates.append((sec.header + 20, start, offsets))
            cursor = sec.start + sec.offsets[-1]
        result.extend(self.raw[cursor:])
        for header, start, offsets in updates:
            struct.pack_into("<7i", result, header, start, *offsets)
        return bytes(result)

    def allocate(self, blob):
        data = self.data.data
        data.extend(b"\0" * (align(len(data)) - len(data)))
        offset = len(data)
        data.extend(blob)
        data.extend(b"\0" * (align(len(data)) - len(data)))
        self.data.dirty = True
        return offset

    def pointer_arrays(self, source):
        end = self.ends[source]
        for field in range(source, end - 15, 8):
            if field not in self.local:
                continue
            target = self.local[field]
            size, flags = struct.unpack_from("<II", self.data.data, field + 8)
            capacity = flags & 0x3fffffff
            if not (0 < size <= capacity and target % 8 == 0
                    and target + size * 8 <= len(self.data.data)):
                continue
            if all((self.global_.get(target + k * 8, (-1, -1))[0] == self.di
                    and self.global_[target + k * 8][1] in self.cls)
                   for k in range(size)):
                yield field, target, size, flags

    def string_array(self, field):
        require(0 <= field <= len(self.data.data) - 16, "string array header outside data")
        size, flags = struct.unpack_from("<II", self.data.data, field + 8)
        require(0 < size <= (flags & 0x3fffffff) and field in self.local,
                "expected a nonempty string hkArray")
        target = self.local[field]
        require(target % 8 == 0 and target + size * 8 <= len(self.data.data),
                "string array outside data")
        values = []
        for p in range(target, target + size * 8, 8):
            require(p in self.local and p not in self.global_
                    and self.data.data[p:p + 8] == b"\0" * 8,
                    "expected a densely locally fixed-up string hkArray")
            t = self.local[p]
            stop = self.data.data.find(b"\0", t)
            require(stop != -1, "unterminated animation string")
            values.append(bytes(self.data.data[t:stop]).decode("ascii"))
        return target, size, flags, values

    def animation_names(self):
        # Character +0x30 holds a bundle with a string array at +8.
        # Project +0x10 holds the filenames directly.
        # Member names follow the 2014 schema; reject other bundle layouts.
        found = [s for s in self.objects if self.cls[s] in
                 ("hkbCharacterStringData", "hkbProjectStringData")]
        require(len(found) == 1, "expected one character/project string-data object")
        obj = found[0]
        project = self.cls[obj] == "hkbProjectStringData"
        field = obj + 0x10
        if not project:
            require(obj + 0xe0 <= self.ends[obj], "truncated character string data")
            bundles, flags = struct.unpack_from("<II", self.data.data, obj + 0x38)
            require(bundles == 1 and (flags & 0x3fffffff) >= 1
                    and obj + 0x30 in self.local,
                    "only the measured single animation-name bundle is supported")
            bundle = self.local[obj + 0x30]
            require(bundle % 8 == 0 and bundle + 24 <= len(self.data.data),
                    "animation-name bundle outside data")
            require(bundle not in self.local and bundle not in self.global_
                    and self.data.data[bundle:bundle + 8] == b"\0" * 8,
                    "named animation bundles are not supported")
            filenames, filename_flags = struct.unpack_from("<II", self.data.data, obj + 0x48)
            require(filenames <= (filename_flags & 0x3fffffff)
                    and filenames in (0, 1), "unproven animation-filename bundle layout")
            if filenames:
                require(obj + 0x40 in self.local, "missing animation-filename bundle fixup")
                filename_bundle = self.local[obj + 0x40]
                require(filename_bundle % 8 == 0 and filename_bundle + 24 <= len(self.data.data)
                        and struct.unpack_from("<I", self.data.data, filename_bundle + 16)[0] == 0
                        and filename_bundle + 8 not in self.local,
                        "nonempty parallel animation filenames: refusing")
            field = bundle + 8
        target, size, flags, values = self.string_array(field)
        if project:
            matches = [re.fullmatch(r"(.+[\\/])(a[0-9]{3}_[0-9]{6})(\.hkx)", v)
                       for v in values]
            require(all(matches), "unexpected project animation filename format")
            names = [m[2] for m in matches]
        else:
            require(all(re.fullmatch(r"a[0-9]{3}_[0-9]{6}", v) for v in values),
                    "unexpected character animation name format")
            names = values
        return obj, field, target, size, flags, names, values

    def append_anim_values(self, values):
        """Append names or project filenames with one relocation."""
        obj, field, target, size, flags, names, old = self.animation_names()
        project = self.cls[obj] == "hkbProjectStringData"
        seen = set(names)
        for v in values:
            m = re.fullmatch(r"(.+[\\/])?(a[0-9]{3}_[0-9]{6})(\.hkx)?", v)
            require(m and bool(m[1]) == project == bool(m[3]), f"bad entry {v!r} for this file")
            require(m[2] not in seen, f"animation name {m[2]!r} already present")
            seen.add(m[2])
        n = len(values)
        stop = target + size * 8
        require(not any(p != field and target <= t < stop for p, t in self.local.items())
                and not any(sc == self.di and target <= t < stop for sc, t in self.global_.values()),
                "shared animation array storage: refusing")
        sources = [p for p in self.local if target <= p < stop]
        require(len(sources) == size, "unexpected animation array fixups")
        new = self.allocate(self.data.data[target:stop] + b"\0" * (8 * n))
        strings = [self.allocate(v.encode("ascii") + b"\0") for v in values]
        moved = [(new + p - target, t) for p, t in self.data.tables[0] if target <= p < stop]
        self.data.tables[0] = [(p, new if p == field else t)
                               for p, t in self.data.tables[0] if not target <= p < stop]
        self.data.tables[0].extend(moved)
        self.data.tables[0].extend((new + (size + k) * 8, s) for k, s in enumerate(strings))
        struct.pack_into("<II", self.data.data, field + 8, size + n, (flags & 0xc0000000) | (size + n))

    def name(self, obj):
        for pos in range(obj, self.ends[obj], 8):
            t = self.local.get(pos)
            if t is not None and t not in self.cls:
                end = self.data.data.find(0, t, t + 512)
                if end > t and re.fullmatch(rb"[ -~]+", self.data.data[t:end]):
                    return bytes(self.data.data[t:end]).decode("ascii")
        return ""
