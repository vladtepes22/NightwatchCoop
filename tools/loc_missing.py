"""List launcher strings (L.T / L.F arguments) that a language file lacks.

usage: loc_missing.py <launcher/windows dir> <out.json>
Writes {"strings": [english...], "missing": {lang: [english...]}} for strings missing in at least one language.
"""
import io, json, os, re, sys

root, out = sys.argv[1], sys.argv[2]
src = os.path.join(root, "BloodborneLauncher")
loc = os.path.join(src, "Localization")
CALL = re.compile(r"\b(?:L|Localization)\.(T|F)\(\s*")


def literal(s, i):
    """Parse one C# string literal at s[i]; returns (format text, next index) or None."""
    interp = verb = False
    j = i
    while j < len(s) and s[j] in "$@":
        interp |= s[j] == "$"
        verb |= s[j] == "@"
        j += 1
    if j >= len(s) or s[j] != '"':
        return None
    j += 1
    buf, hole = [], 0
    while j < len(s):
        c = s[j]
        if verb and c == '"':
            if s[j + 1:j + 2] == '"':
                buf.append('"'); j += 2; continue
            return "".join(buf), j + 1
        if not verb and c == '"':
            return "".join(buf), j + 1
        if not verb and c == "\\":
            n = s[j + 1]
            if n == "u":
                buf.append(chr(int(s[j + 2:j + 6], 16))); j += 6; continue
            buf.append({"n": "\n", "t": "\t", "r": "\r", "0": "\0"}.get(n, n)); j += 2; continue
        if interp and c == "{":
            if s[j + 1:j + 2] == "{":
                buf.append("{{"); j += 2; continue
            depth, k, fmt_at = 1, j + 1, None
            while k < len(s) and depth:
                if s[k] in "({[":
                    depth += 1
                elif s[k] in ")}]":
                    depth -= 1
                elif s[k] == '"':  # a string inside the hole
                    k += 1
                    while s[k] != '"':
                        k += 2 if s[k] == "\\" else 1
                elif s[k] == ":" and depth == 1 and s[k + 1:k + 2] != ":" and s[k - 1] != "?":
                    fmt_at = fmt_at or k
                k += 1
            fmt = s[fmt_at:k - 1] if fmt_at else ""
            buf.append("{%d%s}" % (hole, fmt)); hole += 1; j = k; continue
        if interp and c == "}" and s[j + 1:j + 2] == "}":
            buf.append("}}"); j += 2; continue
        buf.append(c); j += 1
    return None


def argument(s, i):
    """Concatenated literals starting at s[i]; None when the argument is not only literals."""
    parts = []
    while True:
        got = literal(s, i)
        if not got:
            return None
        parts.append(got[0]); i = got[1]
        m = re.match(r"\s*\+\s*", s[i:])
        if not m:
            break
        i += m.end()
    return "".join(parts) if re.match(r"\s*[,)]", s[i:]) else None


found = {}
for d, _, files in os.walk(src):
    if os.sep + "obj" in d or os.sep + "bin" in d:
        continue
    for f in files:
        if not f.endswith(".cs"):
            continue
        text = io.open(os.path.join(d, f), encoding="utf-8-sig").read()
        for m in CALL.finditer(text):
            a = argument(text, m.end())
            if a:
                found.setdefault(a, os.path.relpath(os.path.join(d, f), src).replace("\\", "/"))

missing, union = {}, []
for f in sorted(os.listdir(loc)):
    if not f.endswith(".json"):
        continue
    have = json.load(io.open(os.path.join(loc, f), encoding="utf-8-sig"))
    lack = [k for k in found if k not in have]
    missing[f[:-5]] = lack
    for k in lack:
        if k not in union:
            union.append(k)
json.dump({"strings": union, "where": {k: found[k] for k in union}, "missing": missing},
          io.open(out, "w", encoding="utf-8", newline="\n"), ensure_ascii=False, indent=1)
print("strings in code:", len(found), "| missing in some language:", len(union))
for lang, lack in missing.items():
    print(lang, len(lack))
