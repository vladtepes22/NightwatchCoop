"""Check translation files made from loc_missing.py's list, before they are added to Localization/*.json.

usage: loc_check.py <loc-missing.json> <out dir> <lang> [<lang> ...]
For each language reads <out dir>/<lang>.json ({english: translation}) and reports problems; exit 0 when all are clean.
"""
import io, json, re, sys

need = json.load(io.open(sys.argv[1], encoding="utf-8"))["strings"]
out = sys.argv[2]
HOLE = re.compile(r"\{(\d+)(?::[^}]*)?\}")
KEEP = ["Nightwatch VPN", "UPnP", "IPv6", "NAT", "FRITZ!Box", "Radmin", "UDP", "TCP", "Nightwatch"]
bad = 0
for lang in sys.argv[3:]:
    problems = []
    try:
        got = json.load(io.open(f"{out}/{lang}.json", encoding="utf-8"))
    except Exception as e:  # noqa
        print(lang, "CANNOT READ:", e); bad += 1; continue
    for k in need:
        v = got.get(k)
        if not isinstance(v, str) or not v.strip():
            problems.append(("missing", k)); continue
        if sorted(HOLE.findall(k)) != sorted(HOLE.findall(v)):
            problems.append(("placeholders differ", k))
        if k.replace("{{", "").replace("}}", "").count("{") != v.replace("{{", "").replace("}}", "").count("{"):
            problems.append(("braces differ", k))
        for word in KEEP:
            if word in k and word not in v:
                problems.append((f"'{word}' must stay as it is", k))
        if k.count("\n") != v.count("\n"):
            problems.append(("line breaks differ", k))
        if v == k and len(k) > 25 and lang not in ():
            problems.append(("not translated", k))
        if (k[:1] == " ") != (v[:1] == " ") or (k[-1:] == " ") != (v[-1:] == " "):
            problems.append(("leading / trailing space differs", k))
    extra = [k for k in got if k not in need]
    print(f"{lang}: {len(got)} entries, {len(problems)} problems, {len(extra)} unknown keys")
    for what, k in problems[:25]:
        print("  ", what, "|", k[:110].replace("\n", "\\n"))
    for k in extra[:10]:
        print("   unknown key |", k[:110].replace("\n", "\\n"))
    bad += bool(problems or extra)
sys.exit(1 if bad else 0)
