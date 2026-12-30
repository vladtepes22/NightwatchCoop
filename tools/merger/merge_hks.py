"""hks merge: plain-text behaviour scripts (Havok Lua), one unit per top-level statement (a function, a global
assignment).

The game's c0000.hks / c9999.hks are compiled bytecode; mods ship the community decomp as text. Which units a mod
changed is told against hks_base.json: per unit, a hash of the community decomp's code (comments dropped, white space
collapsed), made by gen_hks_base.py from a local copy of the decomp. Only the hashes ship, never the decomp. For a
script that table does not cover, the first mod's text stands for the game's (its own changes then count as the
game's, and the log says so).

The game keys env() / act() by Japanese strings; the decomp names them (`ActionRequest = "アクションリクエスト"`) and
some mods write the strings themselves. Before hashing, a string the name table knows is read as its name, so both
spellings are the same code. Likewise a name the decomp gives a number (`Arm_R2 = 1`, `TRUE = 1`) reads as that
number, so `env(ActionRequest, 1)` and `env(ActionRequest, Arm_R2)` are the same code. A mod that leaves out those
assignments does not delete them.

A unit two mods change differently merges line by line against the base (per-line hashes in the table): changes on
different lines both stay, and so do whole statements or `elseif` branches both add at one place (INFO line); where both
change the same lines, the later mod's lines win with a CONFLICT line and an INFO line with what was kept and lost.
"""
import difflib
import hashlib
import itertools
import json
import os
import re
from collections import Counter

from common import MergeError, show_text

_OPEN = frozenset(("function", "do", "if", "repeat"))
_CLOSE = frozenset(("end", "until"))
_WORD = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
_LONG = re.compile(r"\[(=*)\[")
_TOKEN = re.compile(r'"[^"\\\n]*"|[.:]?[A-Za-z_][A-Za-z0-9_]*')
_NAME = re.compile(r'^([A-Za-z_][A-Za-z0-9_]*)\s*=\s*"([^"\\\n]*)"$')
_NUMBER = re.compile(r'^([A-Za-z_][A-Za-z0-9_]*)\s*=\s*(-?[0-9]+)$')
_LINE_HASH = 8  # hex digits of a line hash: only lines of one unit are compared
_BASE_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "hks_base.json")
_base_cache = {}


def scan(text):
    """[(line, starts a statement at the top level, the line's code without comments)]; MergeError when the text does
    not close every block, bracket and long string."""
    out = []
    depth = paren = 0
    long_close, long_comment = None, False
    for line in text.splitlines(keepends=True):
        top = depth == 0 and paren == 0 and long_close is None
        code = []
        i, n = 0, len(line)
        while i < n:
            if long_close:
                j = line.find(long_close, i)
                if j < 0:
                    if not long_comment:
                        code.append(line[i:])
                    break
                if not long_comment:
                    code.append(line[i:j + len(long_close)])
                i = j + len(long_close)
                long_close = None
                continue
            c = line[i]
            if c == "-" and line.startswith("--", i):
                m = _LONG.match(line, i + 2)
                if m:
                    long_close, long_comment = "]" + m.group(1) + "]", True
                    i = m.end()
                    continue
                break
            if c == "[":
                m = _LONG.match(line, i)
                if m:
                    long_close, long_comment = "]" + m.group(1) + "]", False
                    code.append(m.group(0))
                    i = m.end()
                    continue
            if c in "\"'":
                j = i + 1
                while j < n and line[j] != c and line[j] not in "\r\n":
                    j += 2 if line[j] == "\\" else 1
                code.append(line[i:j + 1])
                i = j + 1
                continue
            if c.isalpha() or c == "_":
                m = _WORD.match(line, i)
                if m:
                    word = m.group(0)
                    depth += word in _OPEN
                    depth -= word in _CLOSE
                    code.append(word)
                    i = m.end()
                    continue
            if c in "({[":
                paren += 1
            elif c in ")}]":
                paren -= 1
            code.append(c)
            i += 1
        code_text = "".join(code)
        out.append((line, top and bool(code_text.strip()), code_text))
        if depth < 0 or paren < 0:
            raise MergeError("unbalanced block or bracket near: %s" % line.strip()[:60])
    if depth or paren or long_close:
        raise MergeError("the script does not close every block")
    return out


def _key_of(code):
    code = code.strip()
    m = re.match(r"(local\s+)?function\s+([\w.:]+)", code)
    if m:
        return ("local function " if m.group(1) else "function ") + m.group(2)
    m = re.match(r"(local\s+)?([\w.]+(?:\s*\[[^\]]*\])*(?:\s*,\s*[\w.]+)*)\s*=(?!=)", code)
    if m:
        return ("local " if m.group(1) else "") + re.sub(r"\s+", "", m.group(2))
    return "statement " + re.sub(r"\s+", " ", code)[:50]


def name_table(text):
    """({game string: name}, {name: number}) from a script's top-level assignments: `Name = "..."` whose string is not
    ASCII (the decomp's env / act name tables) and `Name = 3` (its constants: TRUE, Arm_R2...)."""
    names, numbers = {}, {}
    for _, starts, code in scan(text):
        if not starts:
            continue
        m = _NAME.match(code.strip())
        if m and not m.group(2).isascii():
            names.setdefault(m.group(2), m.group(1))
        m = _NUMBER.match(code.strip())
        if m:
            numbers.setdefault(m.group(1), m.group(2))
    return names, numbers


def norm(code, names):
    """A line's code as compared: strings the name table knows read as their names, constants as their numbers (a
    field `.Name` stays), white space collapsed. `names`: (strings, numbers) as name_table returns, or None."""
    if names:
        strings, numbers = names

        def token(m):
            word = m.group(0)
            if word[0] == '"':
                return strings.get(word[1:-1], word)
            return numbers.get(word, word)
        code = _TOKEN.sub(token, code)
    return re.sub(r"\s+", " ", code).strip()


def code_hash(code_lines, names=None):
    normed = "\n".join(n for n in (norm(c, names) for c in code_lines) if n)
    return hashlib.sha256(normed.encode("utf-8")).hexdigest()[:20]


def line_hash(normed):
    return hashlib.sha256(normed.encode("utf-8")).hexdigest()[:_LINE_HASH]


def units(text, names=None):
    """[(key, text, hash)] of a script in order; the lines before the first statement are the unit "(file start)".
    A key that repeats gets " #2", " #3"... ."""
    out = []
    seen = {}
    current = ["(file start)", [], []]
    for line, starts, code in scan(text):
        if starts:
            out.append(current)
            key = _key_of(code)
            seen[key] = seen.get(key, 0) + 1
            current = [key if seen[key] == 1 else "%s #%d" % (key, seen[key]), [], []]
        current[1].append(line)
        current[2].append(code)
    out.append(current)
    result = []
    for key, lines, codes in out:
        if key == "(file start)" and not lines:
            continue
        body = "".join(lines)
        if body and not body.endswith("\n"):
            body += "\n"
        result.append((key, body, code_hash(codes, names)))
    return result


def line_items(body, names):
    """A unit's code lines: ([(hash, text)], tail). A line's text carries the blank and comment-only lines before it;
    the tail is what follows the last code line."""
    items, pending = [], []
    for line, _, code in scan(body):
        pending.append(line)
        normed = norm(code, names)
        if normed:
            items.append((line_hash(normed), "".join(pending)))
            pending = []
    return items, "".join(pending)


def base_table(name):
    """The table of the community decomp of `name` (c0000.hks): {"units": {key: hash}, "lines": {key: [line hash]},
    "names": {game string: name}, "numbers": {name: number}}, or None."""
    if "table" not in _base_cache:
        try:
            with open(_BASE_FILE, encoding="utf-8") as f:
                _base_cache["table"] = json.load(f)
        except (OSError, ValueError):
            _base_cache["table"] = {}
    entry = _base_cache["table"].get(name.lower())
    if not isinstance(entry, dict) or not isinstance(entry.get("units"), dict):
        return None
    lines = {key: [joined[i:i + _LINE_HASH] for i in range(0, len(joined), _LINE_HASH)]
             for key, joined in entry.get("lines", {}).items()}
    return {"units": entry["units"], "lines": lines, "names": entry.get("names", {}),
            "numbers": entry.get("numbers", {})}


def table_of(text):
    """The table base_table returns, made from a script's text."""
    names = name_table(text)
    own = units(text, names)
    return {"units": {key: h for key, _, h in own},
            "lines": {key: [h for h, _ in line_items(body, names)[0]] for key, body, _ in own},
            "names": names[0], "numbers": names[1]}


def decode(mod, data):
    if data[:1] == b"\x1b":
        raise MergeError("%s ships compiled hks, which cannot be merged with text" % mod)
    try:
        return data.decode("utf-8-sig"), data.startswith(b"\xef\xbb\xbf")
    except UnicodeDecodeError:
        raise MergeError("%s's hks is not UTF-8 text" % mod)


_CATEGORY = r"env\(GetWeaponMotionCategory, (?:Right|Left)\) == \d+\b"
_EXPANSIONS = (
    re.compile(r"\((" + _CATEGORY + r") or " + _CATEGORY + r"\)"),
    re.compile(r"(?<=\()" + _CATEGORY + r"(?: and env\(GetSpEffectId, \d+\) == (?:TRUE|FALSE))? or "),
)


def _weapon_condition(original_hash, versions, names):
    """Combine independent OR additions only if undoing each single expansion
    recovers the very same base line, verified against the shipped line hash."""
    original = None
    edits = {}
    for _, lines in versions:
        if len(lines) != 1:
            return None
        text = lines[0][1]
        if len(text.splitlines()) != 1 or "--" in text or '"' in text or "'" in text:
            return None
        for pattern in _EXPANSIONS:
            for match in pattern.finditer(text):
                old = match[1] if match.lastindex else ""
                candidate = text[:match.start()] + old + text[match.end():]
                if line_hash(norm(candidate, names)) != original_hash:
                    continue
                if original is not None and candidate != original:
                    return None
                original = candidate
                start = match.start()
                edit = start + len(old), match[0]
                if start in edits and edits[start] != edit:
                    return None
                edits[start] = edit
                break
            else:
                continue
            break
        else:
            return None
    right = len(original)
    result = original
    for start, (end, replacement) in sorted(edits.items(), reverse=True):
        if end > right:
            return None
        result = result[:start] + replacement + result[end:]
        right = start
    return result


_TERM = r"env\([^()]*\) (?:==|~=|<=|>=|<|>) -?\w+\b"
_PARTS = re.compile(r"\((" + _TERM + r") or " + _TERM + r"\)|" + _TERM + r'|"[^"]*"|\w+|\s+|.')
_CHOICES = 12  # differences between two mods' lines, each tried both ways


def _condition(original_hash, versions, names):
    """One condition whose `or` terms mods changed in different places, or None. Only the hash of the game's line is known. But
    where two mods' lines differ and only one of them made that change, the other still has the game's text: so the game's
    line is one of the mixtures of the two, and its hash tells which. The merged line takes the changed text everywhere."""
    if any(len(lines) != 1 for _, lines in versions):
        return None
    texts = [lines[0][1] for _, lines in versions]
    if any("--" in text or "[[" in text or not re.fullmatch(r"\s*(?:else)?if\b.*\bthen\s*", text) for text in texts):
        return None
    merged = texts[0]
    for text in texts[1:]:
        sides = []
        for line in (merged, text):
            parts = []  # (what is compared, the whole piece as compared, as written)
            for m in _PARTS.finditer(line):
                parts.append((norm(m[1] or m[0], names) or " ", norm(m[0], names) or " ", m[0]))
            sides.append(parts)
        a, b = sides
        pieces = []  # (one side, other side or None where they agree)
        for tag, i1, i2, j1, j2 in difflib.SequenceMatcher(None, [x[0] for x in a], [x[0] for x in b],
                                                           autojunk=False).get_opcodes():
            if tag != "equal":
                # Only whole terms, `or x` or `x or`: with a new `and` the two changes could mean something else together.
                if any(side and not re.match(r"or\b|.*\bor$", "".join(x[2] for x in side).strip())
                       for side in (a[i1:i2], b[j1:j2])):
                    return None
                pieces.append((a[i1:i2], b[j1:j2]))
                continue
            for x, y in zip(a[i1:i2], b[j1:j2]):  # (155 or 162) against 155: the same place, another piece
                pieces.append(([x], None if x[1] == y[1] else [y]))
        open_ = [i for i, (_, other) in enumerate(pieces) if other is not None]
        if len(open_) > _CHOICES:
            return None

        def line(choice):
            picked = dict(zip(open_, choice))
            return "".join(x[2] for i, piece in enumerate(pieces) for x in piece[picked.get(i, 0)])
        found = next((c for c in itertools.product((0, 1), repeat=len(open_))
                      if line_hash(norm(line(c), names)) == original_hash), None)
        if found is None:
            return None
        merged = line([1 - c for c in found])
    return merged


def _shape(items):
    """What lines two mods insert at one place are made of: (keywords outside any block, names declared there, all words,
    statement lines), or None when they are not whole statements."""
    try:
        lines = scan("".join(text for _, text in items))
    except MergeError:
        return None
    keywords, declared, words, starts, depth = [], set(), set(), [], 0
    for _, top, code in lines:
        code = re.sub(r"\"[^\"]*\"|'[^']*'", '""', code)
        if top:
            starts.append(re.sub(r"\s+", " ", code).strip())
        tokens = [m.group(0) for m in _WORD.finditer(code)]
        words.update(tokens)
        for i, word in enumerate(tokens):
            if depth == 0 and word in ("elseif", "else", "return", "break", "local", "function"):
                keywords.append(word)
                if word in ("local", "function"):
                    names = re.search(r"\b" + word + r"\s+(?:function\s+)?([\w\s,.:]*)", code)
                    declared.update(_WORD.findall(names.group(1)) if names else ())
            depth += word in _OPEN
            depth -= word in _CLOSE
    return keywords, declared, words, starts


def _first_word(text):
    found = _WORD.match(text.strip().splitlines()[-1].strip())  # the lines before it are comments
    return found.group(0) if found else ""


def _keep_all(insertions, following):
    """The lines when every insertion stays, or None when that would not be sound Lua or would not mean what each mod
    wrote. `insertions`: [[(hash, text)]] in merge order, all at one place; `following`: the lines after it that no mod
    changes. Returns (how many of `following` are among the lines, the order of `insertions`, lines)."""
    kept = {i: items for i, items in enumerate(insertions)}
    for i, items in list(kept.items()):
        own = [h for h, _ in items]
        for j, other in kept.items():
            hashes = [h for h, _ in other]
            if i != j and any(hashes[k:k + len(own)] == own for k in range(len(hashes))):
                del kept[i]  # another mod adds the same lines, and maybe more
                break
    shapes = {i: _shape(items) for i, items in kept.items()}
    if None in shapes.values():
        return None
    branches = [i for i in kept if "elseif" in shapes[i][0]]
    plain = [i for i in kept if i not in branches]
    if any(word in ("else", "return", "break") for i in plain for word in shapes[i][0]):
        return None
    moved = 0
    if branches:
        # A line comparison may see [body, elseif B then] before a body line where [elseif B then, body] behind it was added.
        while any(_first_word(kept[i][0][1]) != "elseif" for i in branches):
            if moved == len(following) or any(kept[i][0][0] != following[moved][0] for i in branches):
                return None
            for i in branches:
                kept[i] = kept[i][1:] + kept[i][:1]
            moved += 1
        if moved == len(following) or _first_word(following[moved][1]) not in ("elseif", "else", "end"):
            return None
        for i in branches:
            shapes[i] = _shape(kept[i])
            if shapes[i] is None or "else" in shapes[i][0]:
                return None
    for i in kept:
        for j in kept:
            if i >= j:
                continue
            a, b = shapes[i], shapes[j]
            if a[1] & b[2] or b[1] & a[2]:
                return None  # one mod's local would hide the other's name
            both = i in branches and j in branches
            if {s for s in a[3] if not both or s.startswith("elseif")} & {s for s in b[3] if not both or s.startswith("elseif")}:
                return None  # the same condition with different lines in it, or one statement twice
    # The first branch that holds runs, the last statement has the last word: the later mod's in both cases.
    order = plain + branches[::-1]
    lines = [line for i in plain for line in kept[i]] + following[:moved] + [
        line for i in branches[::-1] for line in kept[i]]
    return moved, order, lines


def _shown(lines):
    """Lines of code in a log line."""
    text = " | ".join(re.sub(r"\s+", " ", t.strip().splitlines()[-1].strip()) for _, t in lines[:12])
    if len(text) > 600:
        text = text[:597] + "..."
    return text + (" | and %d more" % (len(lines) - 12) if len(lines) > 12 else "") if lines else "nothing"


def merge_lines(label, key, base, values, names, report):
    """One unit that several mods changed differently, merged line by line against `base` (its line hashes).
    `values`: [(mod, hash, text)] in merge order. A change only one mod makes is kept; where mods change the same or
    touching lines differently, the later mod's lines win with a CONFLICT line; what mods only add at one place all stays
    where _keep_all allows it."""
    sides = []  # (mod, {base line: (hash, text)} for the lines it keeps, tail)
    hunks = []  # (base start, base end, side, [(hash, text)])
    for mod, _, body in values:
        items, tail = line_items(body, names)
        keep = {}
        matcher = difflib.SequenceMatcher(None, base, [h for h, _ in items], autojunk=False)
        for tag, i1, i2, j1, j2 in matcher.get_opcodes():
            if tag == "equal":
                keep.update((i1 + k, items[j1 + k]) for k in range(i2 - i1))
            else:
                hunks.append((i1, i2, len(sides), items[j1:j2]))
        sides.append((mod, keep, tail))
    hunks.sort(key=lambda h: (h[0], h[1], h[2]))
    clusters = []  # [base start, base end, hunks]; an insertion touching a change joins it (the order is unclear)
    for hunk in hunks:
        last = clusters[-1] if clusters else None
        if last and (hunk[0] < last[1] or hunk[0] == last[1] and
                     (hunk[0] == hunk[1] or any(h[0] == h[1] == last[1] for h in last[2]))):
            last[1] = max(last[1], hunk[1])
            last[2].append(hunk)
        else:
            clusters.append([hunk[0], hunk[1], [hunk]])

    def version(side, start, end, own):
        keep, out, pos = sides[side][1], [], start
        for i1, i2, _, items in own:
            out += [keep[i] for i in range(pos, i1)] + items
            pos = i2
        return out + [keep[i] for i in range(pos, end)]

    out, pos = [], 0
    for index, (start, end, own) in enumerate(clusters):
        out += version(-1, pos, start, [])
        owners = sorted({h[2] for h in own})
        versions = [(side, version(side, start, end, [h for h in own if h[2] == side])) for side in owners]
        if len({tuple(h for h, _ in v) for _, v in versions}) > 1:
            condition = None
            if end == start + 1:
                condition = _weapon_condition(base[start], versions, names) or _condition(base[start], versions, names)
            if condition:
                report.info("%s %s: the conditions of %s in one line: %s" % (label, key, " and ".join(
                    sides[side][0] for side, _ in versions), _shown([(None, condition)])))
                out.append((line_hash(norm(condition, names)), condition))
                pos = end
                continue
            place = ("%s %s, line %d" % (label, key, sum(text.count("\n") for _, text in out) + 1)).strip()
            until = clusters[index + 1][0] if index + 1 < len(clusters) else len(base)
            every = _keep_all([v for _, v in versions], version(-1, end, until, [])) if start == end else None
            if every:
                moved, order, lines = every
                report.info("%s: added at the same place, all kept: %s" % (place, ", then ".join(
                    "%s: %s" % (sides[versions[i][0]][0], _shown(versions[i][1])) for i in order)))
                out += lines
                pos = end + moved
                continue
            report.conflict(place,
                            [(sides[side][0], "%d line%s %s" % (len(v), "" if len(v) == 1 else "s",
                                                                show_text(v[0][1].strip().splitlines()[-1] if v else "")))
                             for side, v in versions], sides[owners[-1]][0])
            here = Counter(h for h, _ in versions[-1][1])
            for side, v in versions[:-1]:
                known = here + Counter(base[start:end])
                lost = []
                for h, text in v:
                    if known[h]:
                        known[h] -= 1
                    else:
                        lost.append((h, text))
                report.info("%s: kept of %s: %s; lost of %s: %s" % (
                    place, sides[owners[-1]][0], _shown(versions[-1][1]), sides[side][0],
                    _shown(lost) if lost else "what it removed"))
        out += versions[-1][1]
        pos = end
    out += version(-1, pos, len(base), [])
    return "".join(text for _, text in out) + sides[-1][2]


def merge_hks(label, file_name, vanilla, mods, report):
    """`vanilla`: the game's file (bytecode, or text when a game copy holds text) or None; `mods`: [(mod, bytes)].
    Returns (bytes, units taken)."""
    texts = [(mod,) + decode(mod, data) for mod, data in mods]
    if vanilla is not None and vanilla[:1] != b"\x1b":
        table = table_of(decode("the game", vanilla)[0])
    else:
        table = base_table(file_name)
        if table is None:
            table = table_of(texts[0][1])
            report.info("no function table for the game's compiled %s: %s's text stands for the game's, so its own "
                        "changes count as the game's" % (file_name, texts[0][0]))
    base, names = table["units"], (table["names"], table["numbers"])
    named = set(table["names"].values()) | set(table["numbers"])
    parsed = []
    for mod, text, bom in texts:
        try:
            parsed.append((mod, units(text, names), bom))
        except MergeError as error:
            raise MergeError("%s's hks cannot be split into functions: %s" % (mod, error))
    changes = {}  # key -> [(mod, hash or None, text)]
    for mod, own, _ in parsed:
        have = {key: (h, body) for key, body, h in own}
        # A name assignment a mod leaves out is not a deletion: such a mod writes the game's strings itself.
        gone = [k for k in base if k not in have and k != "(file start)" and k not in named]
        for key in list(have) + gone:
            h, body = have.get(key, (None, None))
            if h != base.get(key):
                changes.setdefault(key, []).append((mod, h, body))
    final = {}
    for key, values in changes.items():
        if len({h for _, h, _ in values}) == 1:
            final[key] = values[-1][2]
        elif key in table["lines"] and all(h is not None for _, h, _ in values):
            final[key] = merge_lines(label, key, table["lines"][key], values, names, report)
        else:
            report.conflict("%s %s" % (label, key),
                            [(m, "deletes it" if h is None else "%d lines" % body.count("\n")) for m, h, body in values],
                            values[-1][0])
            final[key] = values[-1][2]
    # The order: the last mod's, with units only earlier mods have placed after the unit before them in their file.
    order = [key for key, _, _ in parsed[-1][1]]
    for _, own, _ in reversed(parsed[:-1]):
        keys = [key for key, _, _ in own]
        for index, key in enumerate(keys):
            if key in order:
                continue
            before = next((k for k in reversed(keys[:index]) if k in order), None)
            order.insert(order.index(before) + 1 if before else 0, key)
    bodies = {}
    for _, own, _ in parsed:
        for key, body, _ in own:
            bodies[key] = body  # unchanged units: the last mod's text
    out = []
    for key in order:
        body = final[key] if key in final else bodies[key]
        if body is not None:
            out.append(body)
    result = "".join(out)
    scan(result)
    data = result.encode("utf-8")
    if parsed[-1][2]:
        data = b"\xef\xbb\xbf" + data
    return data, len(changes)
