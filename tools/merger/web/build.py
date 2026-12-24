"""Builds the web version of the mod merger: one offline .html file.

  C:/msys64/clang64/bin/python.exe -I -B -X utf8 tools/merger/web/build.py <pyodide npm package> <output.html>

The first argument is the unpacked Pyodide 314.0.8 package (`npm pack pyodide@314.0.8`, its `package` folder): Python for the browser
(MPL-2.0). It is not in the repo; its files are checked against the sums below."""
import base64
import gzip
import hashlib
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
PARTS = {
    "pyodide.mjs": ("text/javascript", "1bb8cc14f9405aaa7cd4e00c12edd0a8539de9cc026618d6ee5a9663f367dc70"),
    "pyodide.asm.mjs": ("text/javascript", "22514b8be6980e28a02c8b1d6387ce8dfe666fc4edf8d547cff5dce29ff4d972"),
    "pyodide.asm.wasm": ("application/wasm", "e14d49ceca9b4a0e274ea918f3a898de2d3880b6e5573a6cfe1a2267ecc70329"),
    "python_stdlib.zip": ("application/zip", "2bd3394a145bfbbe5bbc9d9d6ab9136abbb986c6fef6c142b3a2962227aa5c28"),
}
NOTICE = """<!--
Nightwatch Mod Merger. Free software under the GNU General Public License, version 3 or later:
https://www.gnu.org/licenses/gpl-3.0.html. Source: https://github.com/vladtepes22/NightwatchCoop (tools/merger).
Contains Pyodide (Mozilla Public License 2.0, https://github.com/pyodide/pyodide), Python (PSF License) and icons from
Fluent System Icons (MIT License, (c) Microsoft Corporation).
-->
"""


def text(*path):
    with open(os.path.join(*path), encoding="utf-8") as f:
        return f.read()


def sources():
    """{path in the worker: Python source}, laid out as in a Nightwatch package."""
    merger = os.path.join(REPO, "tools", "merger")
    out = {"/tool/merger/source/" + n: text(merger, n) for n in sorted(os.listdir(merger))
           if n == "hks_base.json" or n.endswith(".py") and n not in ("roundtrip.py", "gen_hks_base.py")}
    out["/tool/randomizer/source/containers.py"] = text(REPO, "tools", "randomizer", "containers.py")
    out["/tool/seamless/scripts/saveedit/bc7.py"] = text(REPO, "engine", "scripts", "saveedit", "bc7.py")
    return out


def script(kind, name, body, more=""):
    # Nothing inside may end the element.
    return '<script type="%s" id="%s"%s>%s</script>' % (kind, name, more, body)


def main(package, out):
    data = []
    for name, (kind, wanted) in PARTS.items():
        with open(os.path.join(package, name), "rb") as f:
            raw = f.read()
        if hashlib.sha256(raw).hexdigest() != wanted:
            raise SystemExit("%s is not the file of Pyodide 314.0.8" % name)
        body = base64.b64encode(gzip.compress(raw, 9, mtime=0)).decode()
        data.append(script("text/plain", "part-" + name, body, ' data-part="%s" data-type="%s"' % (name, kind)))
    # Pyodide wants a list of packages; the merger needs none.
    lock = json.dumps({"info": json.loads(text(package, "pyodide-lock.json"))["info"], "packages": {}}).encode()
    data.append(script("text/plain", "part-lock", base64.b64encode(gzip.compress(lock, 9, mtime=0)).decode(),
                       ' data-part="pyodide-lock.json" data-type="application/json"'))
    data.append(script("application/json", "sources", json.dumps(sources()).replace("<", "\\u003c")))
    for name, file in (("driver", "driver.py"), ("worker", "worker.js")):
        body = text(HERE, file)
        assert "</script" not in body and "<!--" not in body
        data.append(script("text/plain", name, body))
    page = text(HERE, "page.html")
    for key, value in (("CSS", text(HERE, "page.css")), ("ICONS", text(HERE, "icons.svg")), ("JS", text(HERE, "page.js")),
                       ("DATA", "\n".join(data))):
        page = page.replace("{{%s}}" % key, value)
    page = page.replace("<!doctype html>\n", "<!doctype html>\n" + NOTICE, 1)
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write(page)
    print("%s: %.1f MB" % (out, os.path.getsize(out) / 1e6))


if __name__ == "__main__":
    main(*sys.argv[1:])
