"""A check after the merge: a behaviour script (action\\script\\*.hks) moves the player through the names of variables and
events in the behaviour graph (chr\\*.anibnd.dcx). Where the graph does not have a name, the script stops there without a
word and the attack does nothing. So every name a mod adds to a graph has to be in the merged one."""
import re
import struct

from common import MergeError, containers
from havok import Packfile
from merge_any import unpack
from merge_hks import scan

TABLE = b"hkbBehaviorGraphStringData\0"
KINDS = {0x10: "event", 0x30: "variable"}  # the name lists of hkbBehaviorGraphStringData
UNREADABLE = (MergeError, ValueError, struct.error, IndexError, KeyError, UnicodeDecodeError)


def graph_names(data):
    """{(kind, name)} of a behaviour graph."""
    pack = Packfile(data)
    names = set()
    for obj in pack.objects:
        if pack.cls[obj] + "\0" == TABLE.decode():
            for field, kind in KINDS.items():
                if struct.unpack_from("<I", pack.data.data, obj + field + 8)[0]:
                    names.update((kind, name) for name in pack.string_array(obj + field)[3])
    return names


def _graphs(data):
    """{file name: names} of the graphs in an anibnd; a graph that cannot be read is left out."""
    out = {}
    for entry in containers.bnd4_read(unpack(data)[0])["entries"]:
        if TABLE in entry[3]:
            try:
                out[entry[2].replace("/", "\\").rsplit("\\", 1)[-1].lower()] = graph_names(entry[3])
            except UNREADABLE:
                pass
    return out


def lost_names(key, vanilla, mods, merged):
    """[(kind, name, mod, what is left of it or "")]: the names `mods` ([(mod, file)]) add that `merged` does not have."""
    if vanilla is None or not key.endswith(".anibnd.dcx"):
        return []
    try:
        game, result = _graphs(vanilla), _graphs(merged)
    except UNREADABLE:
        return []
    out = []
    for mod, data in mods if game else ():
        try:
            own = _graphs(data)
        except UNREADABLE:
            continue
        for file, names in own.items():
            has = result.get(file, set())
            for kind, name in sorted(names - game.get(file, set()) - has):
                # A piece of the name that is nobody's own name: it was cut.
                left = [n for k, n in has - names if k == kind and n and name.startswith(n)]
                out.append((kind, name, mod, max(left, key=len, default="")))
    return out


def is_script(key):
    return key.endswith(".hks")


def script_texts(data):
    """The texts in quotes of a script; of a compiled one, every piece of readable text."""
    if data[:1] == b"\x1b":
        return {m.decode() for m in re.findall(rb"[\x20-\x7e]+", data)}
    text = data.decode("utf-8", "replace")
    try:
        text = "\n".join(code for _, _, code in scan(text))
    except MergeError:
        pass
    return {a or b for a, b in re.findall(r'"([^"\n]*)"|\'([^\'\n]*)\'', text)}


def warnings(reports):
    """Log lines for the names the merged graphs lost."""
    scripts = [r for r in reports if r.script is not None]
    for report in reports:
        groups = {}
        for kind, name, mod, left in report.lost:
            script = next((s.label for s in scripts if name in s.script), None)
            shown = '"%s"' % name + (' (cut to "%s")' % left if left else "")
            groups.setdefault((mod, kind, script), []).append(shown)
        for (mod, kind, script), names in groups.items():
            what = "%s%s %s" % (kind, "s" * (len(names) > 1), ", ".join(names[:5]) + (
                " and %d more" % (len(names) - 5) if len(names) > 5 else ""))
            if script:
                yield ("WARNING this merge will not work right: %s uses the %s of %s, and the merged %s does not have %s. "
                       "Attacks or moves can do nothing in the game. Merge without one of the mods that change %s." % (
                           script, what, mod, report.label, "them" if len(names) > 1 else "it", report.label))
            else:
                yield "INFO %s: without the %s of %s, which no merged script uses" % (report.label, what, mod)
