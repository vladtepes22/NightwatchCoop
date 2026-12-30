// Checks the built page in a headless Edge or Chrome, on tiny made-up mods. About a minute; needs Node 22 or later.
//
//   PYTHON=<python.exe> node tools/merger/web/check.mjs <Nightwatch Mod Merger.html> <msedge.exe or chrome.exe> <work folder>
//
// The work folder is made new, filled and removed again. A browser does not open folders under AppData: put it elsewhere.
// Mods and the game are real folders dropped on the page. The new mod goes to the browser's private storage, as only a person
// can answer the question whether a page may save.
import { spawn, spawnSync } from "node:child_process";
import { createServer } from "node:http";
import { existsSync, mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import { createHash } from "node:crypto";

const [page, exe, work] = process.argv.slice(2).map((p) => resolve(p));
if (!work) throw new Error("usage: node check.mjs <page.html> <browser> <work folder>");
if (existsSync(work)) throw new Error(`${work} exists already: name a new folder`);
const MERGER = join(dirname(fileURLToPath(import.meta.url)), "..");
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);

// --- the mods ----------------------------------------------------------------------------------------------------------
const python = (code, ...args) => {
  const run = spawnSync(process.env.PYTHON ?? "python", ["-I", "-B", "-X", "utf8", "-c", code, MERGER, work, ...args], { encoding: "utf8", maxBuffer: 1 << 26 });
  if (run.status) throw new Error("python: " + (run.stderr || run.error));
  return run.stdout;
};
const MAKE = String.raw`
import os, struct, sys, json
merger, work = sys.argv[1:3]
sys.path.insert(0, os.path.join(merger, "tests"))
import synth
from test_names import graph
F = [("u16", "magic", 2), ("u16", "phys", 2), ("s32", "price", 4)]
def table(*rows): return synth.param("TEST_PARAM_ST", 8, [(i, struct.pack("<HHi", *v), "row") for i, v in rows])
def put(*path, data): synth.write(os.path.join(work, *path), data)
def binder(name, data): return synth.dcx(synth.bnd([(0, "N:\\p\\" + name, data)]))
sfo = lambda v: b"\0PSF" + struct.pack("<4I", 0x101, 36, 44, 1) + struct.pack("<HHIII", 0, 0x204, 6, 8, 0) + b"APP_VER\0" + v + b"\0"
PARAM, MAP = "param/gameparam/gameparam.parambnd.dcx", "map/mapstudio/m10.msb.dcx"
def game(where, version, price):
    root = where + "/dvdroot_ps4/"
    put(root + PARAM, data=binder("Test.param", table((1, (1, 1, price)), (2, (1, 1, 1)))))
    put(root + "paramdef/paramdef.paramdefbnd.dcx", data=binder("Test.paramdef", synth.paramdef("TEST_PARAM_ST", F)))
    put(where + "/sce_sys/param.sfo", data=sfo(version))
    put(where + "/eboot.bin", data=b"x")
game("games/CUSA03173", b"01.00", 5)
game("games/CUSA03173-patch", b"01.09", 7)
put("games/CUSA03173/dvdroot_ps4", MAP, data=synth.dcx(b"MSB game"))
for half in ("fev", "fsb"): put("games/CUSA03173/dvdroot_ps4/sound/bank." + half, data=b"game " + half.encode())
put("games/CUSA03173/dvdroot_ps4/chr/c1000.chrbnd.dcx", data=binder("a.txt", b"game"))
# Two mods add a variable to the player's behaviour: the merge can keep one, and the script of the other needs its own.
BEHAVIOUR = "chr/c0000.anibnd.dcx"
put("games/CUSA03173/dvdroot_ps4", BEHAVIOUR, data=binder("c0000.hkx", graph()))
put("mods/Mod/dvdroot_ps4", BEHAVIOUR, data=binder("c0000.hkx", graph(("Speed", "Moon", "Gun"), ("one",))))
put("mods/Mod/dvdroot_ps4/action/script/c0000.hks", data=b'function Act()\n    hkbSetVariable("Gun", 1)\nend\n')
put("mods/My Mod 2", BEHAVIOUR, data=binder("c0000.hkx", graph(("Speed", "Moon", "Axe"), ("two",))))
put("games/CUSA03173/dvdroot_ps4/chr/c1000_2.tpf.dcx", data=synth.dcx(synth.tpf([("t", b"0" * 16)])))
put("games/CUSA03173/dvdroot_ps4/menu/menu_knowledge_00007.tpf.dcx", data=b"large picture")
def manifest(mod, wav, spelled):
    put(mod, "nightwatch.json", data=json.dumps({"id": "x", "requires": "0.3.0", "features": ["sounds"]}))
    put(mod, "Nightwatch", "sounds.json", data=json.dumps({"version": 1, "rows": [{"event": "s000000001", "file": spelled}]}))
    put(mod, "sound", "x.wav", data=wav)
for n, (name, magic) in enumerate((("Mod", 10), ("Mod 2", 20), ("My Mod 2", 30))):
    root = "mods/%s/" % name + ("" if n == 2 else "dvdroot_ps4/")
    put(root + PARAM, data=binder("Test.param", table((1, (magic, 1, 7)), (2, (1, 1, 1)), (10 + n, (1, 1, 1)))))
    put(root + MAP, data=synth.dcx(b"MSB " + name.encode()))
    put(root + ("Chr" if n else "chr") + "/c%d000.anibnd.dcx" % (n + 2), data=b"only here")
    for i in range(40): put(root + "obj/o%d%03d.objbnd.dcx" % (n, i), data=os.urandom(3000))
put("mods/Mod/dvdroot_ps4/sound/bank.fev", data=b"Mod fev")
put("mods/Mod/dvdroot_ps4/sound/bank.fsb", data=b"Mod fsb")
put("mods/Mod 2/dvdroot_ps4/sound/bank.fsb", data=b"Mod 2 fsb")
put("mods/Mod/dvdroot_ps4/chr/c1000.chrbnd.dcx", data=binder("a.txt", b"Mod"))
manifest("mods/Mod", b"wav", "sound/X.wav")
put("alone/dvdroot_ps4/chr/a.bin", data=b"x")
put("mods/old.tmp/dvdroot_ps4/a.bin", data=b"x")
put("mods/not a mod/readme/a.bin", data=b"x")
put("one/Only/dvdroot_ps4/chr/a.bin", data=b"x")
manifest("one/Only", b"wav", "sound/x.wav")
put("elsewhere/Mod/dvdroot_ps4/chr/b.bin", data=b"another mod of that name")
# Folders a mod may come in.
D = "dvdroot_ps4/chr/a.bin"
for name, files in {
    "plain": [D, "readme.txt", "docs/a.pdf"], "upper": ["DVDROOT_PS4/CHR/A.bin"], "bare": ["chr/a.bin", "Param/b.bin", "Readme.TXT", "list.csv"],
    "bare and more": ["chr/a.bin", "extra/b.bin"], "wrapped": ["Inner Mod/" + D, "read me.md", "shot.PNG"], "wrapped twice": ["a/b/chr/a.bin"],
    "wrapped, odd file": ["a/" + D, "tool.exe"], "with app0": ["app0/" + D], "App0 case": ["APP0/Dvdroot_PS4/chr/a.bin"], "serial": ["cusa00900/" + D, "x/y.bin"],
    "other serial": ["CUSA99999/" + D], "hidden": [D, ".git/config"], "hidden wrap": [".vscode/a", "chr/a.bin"], "nothing": ["readme.txt"],
    "root file": ["dvdroot_ps4/eboot.txt"], "desktop": ["dvdroot_ps4/desktop.ini", "dvdroot_ps4/Thumbs.db", D, "desktop.ini"],
    "odd é 日本 #%&'+=;,[1] {x}": ["dvdroot_ps4/chr/é 日本 #%&'+=;[1].bin"], "deep": ["dvdroot_ps4/map/m10/m10_00/x/y/z.bin"],
    "<b>".replace("<", "(").replace(">", ")") + "&amp;": [D]}.items():
    for f in files: put("shapes", name, f, data=b"x")
`;
const MERGE = String.raw`
import io, json, os, sys, contextlib
sys.path.insert(0, sys.argv[1])
import merger
asked, path = set(), merger.Game.path
def noted(self, rel):
    found = path(self, rel)
    if found: asked.add(rel)
    return found
merger.Game.path = noted
game, out, *mods = sys.argv[3:]
with contextlib.redirect_stdout(io.StringIO()):
    code = merger.main(["merge", "--game", game, "--out", out, "--log", out + ".log", *sum((["--mod", m] for m in mods), [])])
assert not code
print(json.dumps(sorted(asked)))
`;
const SHAPES = String.raw`
import json, os, sys
sys.path.insert(0, sys.argv[1])
import merger
out, root = {}, os.path.join(sys.argv[2], "shapes")
for name in os.listdir(root):
    found = merger.content_root(os.path.join(root, name))
    out[name] = sorted(merger.game_files(os.path.join(root, name))) if found else []
print(json.dumps({"shapes": out, "folders": sorted(merger.GAME_FOLDERS), "serials": merger.SERIALS, "loose": merger.LOOSE}))
`;
function tree(folder, at = "") {
  return Object.assign({}, ...readdirSync(folder, { withFileTypes: true }).map((e) => e.isDirectory() ? tree(join(folder, e.name), at + e.name + "/")
    : { [at + e.name]: createHash("sha256").update(readFileSync(join(folder, e.name))).digest("hex") }));
}

// --- the browser -------------------------------------------------------------------------------------------------------
async function open(url, port) {
  const child = spawn(exe, ["--headless=new", "--no-first-run", "--disable-gpu", `--user-data-dir=${join(work, "profile")}`, `--remote-debugging-port=${port}`, "--window-size=1280,900", "about:blank"], { stdio: "ignore" });
  let tab;
  for (let i = 0; i < 80 && !tab; i++) { await sleep(250); tab = await fetch(`http://127.0.0.1:${port}/json`).then((r) => r.json()).then((t) => t.find((x) => x.type === "page")).catch(() => null); }
  if (!tab) throw new Error("the browser did not start");
  const socket = new WebSocket(tab.webSocketDebuggerUrl), waiting = new Map(), trouble = [];
  let loaded;
  await new Promise((r) => (socket.onopen = r));
  let id = 0;
  socket.onmessage = ({ data }) => {
    const m = JSON.parse(data);
    if (m.id) { waiting.get(m.id)?.(m); waiting.delete(m.id); }
    else if (m.method === "Page.loadEventFired") loaded?.();
    else if (m.method === "Runtime.exceptionThrown") trouble.push(m.params.exceptionDetails.exception?.description ?? m.params.exceptionDetails.text);
    else if (m.method === "Network.requestWillBeSent" && !/^(blob|data):/.test(m.params.request.url) && m.params.request.url !== url) trouble.push("asked the network for " + m.params.request.url);
  };
  const send = (method, params = {}) => new Promise((r) => { waiting.set(++id, r); socket.send(JSON.stringify({ id, method, params })); });
  const run = async (expression) => {
    const { result } = await send("Runtime.evaluate", { expression, awaitPromise: true, returnByValue: true, userGesture: true });
    if (result.exceptionDetails) throw new Error(result.exceptionDetails.exception?.description ?? "a script failed");
    return result.result.value;
  };
  for (const d of ["Runtime", "Page", "Network"]) await send(d + ".enable");
  // A script or a drop before the page is there gets lost: 9 MB take more than a moment on a busy PC.
  const there = new Promise((r) => (loaded = r));
  await send("Page.navigate", { url });
  await there;
  const until = async (test, limit = 30000) => { for (const end = Date.now() + limit; Date.now() < end; await sleep(40)) if (await run(test)) return; throw new Error("waited too long for " + test); };
  return {
    send, run, until, trouble,
    drop: async (...files) => {
      const data = { items: [], files: files.map((f) => resolve(f)), dragOperationsMask: 1 };
      for (const type of ["dragEnter", "dragOver", "drop"]) await send("Input.dispatchDragEvent", { type, x: 800, y: 300, data });
      await until("!state.busy");
    },
    click: (text) => run(`(() => { const b = [...document.querySelectorAll("button")].find((b) => (b.getAttribute("aria-label") ?? b.textContent).trim().startsWith(${JSON.stringify(text)}) && !b.disabled); if (!b) throw new Error("no button " + ${JSON.stringify(text)}); b.focus(); b.click(); })()`),
    key: async (key, code = key, text) => { await send("Input.dispatchKeyEvent", { type: "keyDown", key, code, text, windowsVirtualKeyCode: { Enter: 13, Tab: 9, " ": 32 }[key] }); await send("Input.dispatchKeyEvent", { type: "keyUp", key, code }); },
    mouse: (type, x, y) => send("Input.dispatchMouseEvent", { type, x, y, button: "left", buttons: type === "mouseReleased" ? 0 : 1, clickCount: 1 }),
    close: async () => { const gone = new Promise((r) => child.once("exit", r)); send("Browser.close"); await Promise.race([gone, sleep(5000)]); child.kill(); await sleep(300); },
  };
}

/** Helpers inside the page. */
const INSIDE = () => {
  const real = { writable: FileSystemFileHandle.prototype.createWritable, remove: FileSystemDirectoryHandle.prototype.removeEntry };
  globalThis.T = {
    /** What a file of the new mod goes through before it is saved, and what removing does. Without one: as the browser does it. */
    hook(save, remove) {
      FileSystemFileHandle.prototype.createWritable = save ? async function (...a) { const s = await real.writable.apply(this, a), close = s.close.bind(s); s.close = async () => { await save(this.name); return close(); }; return s; } : real.writable;
      FileSystemDirectoryHandle.prototype.removeEntry = remove ? async function (...a) { await remove(...a); return real.remove.apply(this, a); } : real.remove;
    },
    async target(name) { const root = await navigator.storage.getDirectory(); state.target = await root.getDirectoryHandle(name, { create: true }); draw(); },
    async files(folder = state.target, at = "") {
      const out = {};
      for await (const [name, h] of folder.entries()) {
        if (h.kind === "directory") Object.assign(out, { [at + name + "/"]: "" }, await T.files(h, at + name + "/"));
        else out[at + name] = [...new Uint8Array(await crypto.subtle.digest("SHA-256", await (await h.getFile()).arrayBuffer()))].map((v) => v.toString(16).padStart(2, "0")).join("");
      }
      return out;
    },
    /** An empty folder in memory: a page opened from the disk has no private storage. */
    memory(name) {
      const has = new Map(), gone = () => { throw new DOMException("", "NotFoundError"); };
      const get = (key, create, make) => { if (!has.has(key)) has.set(key, create ? make() : gone()); return has.get(key); };
      const file = (key) => { let data = new Blob([]); return { kind: "file", name: key, getFile: async () => new File([data], key),
        createWritable: async () => { const parts = []; return { write: async (p) => { parts.push(p); }, close: async () => { data = new Blob(parts); }, abort: async () => {} }; } }; };
      return { kind: "directory", name, resolve: async () => null, isSameEntry: async () => false, async *entries() { yield* has; },
        getDirectoryHandle: async (key, { create } = {}) => get(key, create, () => T.memory(key)), getFileHandle: async (key, { create } = {}) => get(key, create, () => file(key)),
        removeEntry: async (key) => { if (!has.delete(key)) gone(); } };
    },
    name(name) { state.name = name; state.named = true; draw(); },
    /** A folder that is not there: {name: text or {...}}. `apart`: its disk tells upper from lower case. */
    fake(name, tree, apart = true) {
      const at = (key, kind) => {
        const own = Object.keys(tree).find((k) => apart ? k === key : k.toLowerCase() === key.toLowerCase());
        if (own === undefined) throw new DOMException("", "NotFoundError");
        const h = make(own);
        if (h.kind !== kind) throw new DOMException("", "TypeMismatchError");
        return h;
      };
      const make = (key) => tree[key] instanceof Object && !(tree[key] instanceof Blob) ? T.fake(key, tree[key], apart)
        : { kind: "file", name: key, getFile: async () => tree[key] instanceof Blob ? tree[key] : new File([tree[key]], key) };
      return { kind: "directory", name, resolve: async () => null, isSameEntry: async () => false,
        async *entries() { for (const key of Object.keys(tree)) yield [key, make(key)]; },
        getDirectoryHandle: async (key) => at(key, "directory"), getFileHandle: async (key) => at(key, "file") };
    },
  };
};

// --- the checks --------------------------------------------------------------------------------------------------------
let failed = 0, done = 0;
function check(what, got, wanted = true) {
  done++;
  if (same(got, wanted)) return;
  failed++;
  console.log(`FAILED ${what}\n   got    ${JSON.stringify(got)?.slice(0, 700)}\n   wanted ${JSON.stringify(wanted)?.slice(0, 700)}`);
}
async function part(name, body) {
  try { await body(); } catch (error) { failed++; console.log(`FAILED ${name}: ${error.message.slice(0, 500)}`); }
}

const started = Date.now();
mkdirSync(work, { recursive: true });
const server = createServer((_, r) => { r.setHeader("Content-Type", "text/html"); r.end(readFileSync(page)); }).listen(0, "127.0.0.1");
let b;
try {
  python(MAKE);
  await new Promise((r) => server.listening ? r() : server.once("listening", r));
  const url = `http://127.0.0.1:${server.address().port}/`;
  b = await open(url, 9000 + Math.floor(Math.random() * 900));
  await b.run(`(${INSIDE})()`);
  const names = () => b.run("picked().map((m) => m.name)");
  const at = (...p) => join(work, ...p);
  const order = ["My Mod 2", "Mod", "Mod 2"]; // number 1 first
  /** From any state to the name screen, with the three mods in that order. */
  const ready = async (target, name = "Merged") => {
    await b.run(`(async () => { T.hook(); state.error = ""; state.result = null; const all = state.mods; for (const m of all) m.on = ${JSON.stringify(order)}.includes(m.name);
      state.mods = [...${JSON.stringify(order)}.map((n) => all.find((m) => m.name === n)), ...all.filter((m) => !m.on)]; go(3); await T.target(${JSON.stringify(target)}); T.name(${JSON.stringify(name)}); await spare?.ready; })()`);
  };
  const over = () => b.until("!state.run && !state.busy");
  const merge = async () => { await b.click("Merge 3 mods"); await over(); return b.run("state.error"); };
  const left = () => b.run("T.files()");

  await part("the game", async () => {
    await b.drop(at("shapes", "nothing"));
    check("a folder without game files is refused", await b.run("state.error"), 'No game files in "nothing". Pick the folder that has dvdroot_ps4 inside.');
    await b.drop(at("games/CUSA03173/dvdroot_ps4"));
    check("dvdroot_ps4 itself is refused", await b.run("state.error"), "That is the dvdroot_ps4 folder itself. Pick the folder it is in.");
    await b.drop(at("games/CUSA03173"));
    check("an old version is found", await b.run("[state.game.version, !!document.querySelector('.bad.soft')]"), ["01.00", true]);
    await b.drop(at("games"));
    check("the update beside the game is used", await b.run("[state.game.base.name, state.game.update?.name, state.game.version, state.error]"), ["CUSA03173", "CUSA03173-patch", "01.09", ""]);
  });

  await part("what a mod contains", async () => {
    const wanted = JSON.parse(python(SHAPES));
    check("the page's lists are the merger's", await b.run("[[...GAME_FOLDERS].sort(), SERIALS, String(LOOSE)]"), [wanted.folders, wanted.serials, String(new RegExp(`\\.(${wanted.loose.map((e) => e.slice(1)).join("|")})$`, "i"))]);
    await b.click("Next");
    await b.drop(at("shapes"));
    const got = await b.run("Object.fromEntries(state.mods.map((m) => [m.name, [...m.keys].sort()]))");
    // The browser hides desktop.ini and Thumbs.db from every page.
    for (const [name, keys] of Object.entries(wanted.shapes)) check(`the files of "${name}"`, got[name] ?? [], keys.filter((k) => !/(desktop\.ini|thumbs\.db)$/.test(k)));
    await b.run("state.mods = []; state.target = null; draw()");
    await b.drop(at("alone/dvdroot_ps4"));
    check("a mod's dvdroot_ps4 itself is a mod", await b.run("state.mods.map((m) => [m.name, ...m.keys])"), [["dvdroot_ps4", "chr/a.bin"]]);
    await b.run("state.mods = []; draw()");
    await b.drop(at("one"));
    check("a folder with one mod in it brings that mod's tables", await b.run("state.mods[0].handle.name"), "Only");
    await b.run("state.mods = []; state.target = null; draw()");
  });

  await part("the list of mods", async () => {
    await b.drop(at("mods"));
    check("mods in a folder are listed and not ticked", await b.run("state.mods.map((m) => [m.name, m.on])"), [["Mod", false], ["Mod 2", false], ["My Mod 2", false]]);
    await b.drop(at("mods"));
    check("a second time", await b.run("state.error"), 'Every mod in "mods" is already in the list.');
    await b.drop(at("elsewhere/Mod"));
    check("another mod of the same name", await b.run("state.error"), 'Another mod in the list is named "Mod" too. Rename one of the two folders and add it again.');
    await b.drop(at("mods/Mod"), at("shapes/plain"));
    check("one of two dropped mods is in the list: the other is still added", await b.run("[state.mods.at(-1).name, state.error]"), ["plain", '"Mod" is already in the list.']);
    await b.click("Remove plain from the list");
    check("focus after removing a mod", await b.run("document.activeElement.id"), "panel");
    await b.run(`document.querySelectorAll("input[type=checkbox]").forEach((i) => i.click())`);
    check("a mod's name is only text", await b.run(`(() => { state.mods.push({ ...state.mods[0], name: "<img src=x onerror=boom()>", on: false }); draw(); const n = document.querySelectorAll("main img").length; state.mods.pop(); draw(); return n; })()`), 0);
  });

  await part("the order", async () => {
    await b.click("Next");
    const box = (i) => b.run(`(() => { const r = document.querySelectorAll(".order li")[${i}].getBoundingClientRect(); return [r.left + 60, r.top + r.height / 2]; })()`);
    const [x, from] = await box(2), [, to] = await box(0);
    await b.mouse("mousePressed", x, from);
    await b.mouse("mouseMoved", x, to - 20); // one quick move over two mods
    check("the numbers while dragging", await b.run(`[...document.querySelectorAll(".order li")].map((r) => r.querySelector(".n").textContent + r.querySelector("b").textContent)`), ["1My Mod 2", "2Mod", "3Mod 2"]);
    await b.mouse("mouseReleased", x, to - 20);
    check("the order after dragging", await names(), ["My Mod 2", "Mod", "Mod 2"]);
    await b.click("Move Mod down");
    check("the arrow keeps the focus on its mod", await b.run("document.activeElement.ariaLabel"), "Move Mod up");
    await b.key("Enter", "Enter", "\r");
    check("the arrow from the keyboard", [await names(), await b.run("document.activeElement.ariaLabel"), await b.run("$('live').textContent")], [["My Mod 2", "Mod", "Mod 2"], "Move Mod up", "Mod is now number 2 of 3."]);
    await b.send("Emulation.setDeviceMetricsOverride", { width: 390, height: 800, deviceScaleFactor: 1, mobile: false });
    check("a mod's name keeps its width in a narrow window", await b.run("[getComputedStyle(document.querySelector('.order .wins')).display, getComputedStyle(document.querySelector('.order small'), '::after').content]"), ["none", '"wins a clash"']);
    await b.send("Emulation.clearDeviceMetricsOverride");
    await b.click("Mods");
    check("focus after a step", await b.run("document.activeElement.id"), "panel");
    const tick = (name) => b.run(`[...document.querySelectorAll(".mods li")].find((l) => l.querySelector(".name").textContent === ${JSON.stringify(name)}).querySelector("input").click()`);
    await tick("My Mod 2");
    check("the order without a mod", await names(), ["Mod", "Mod 2"]);
    await tick("My Mod 2");
    check("the order with it again", await names(), order);
    check("the rail names the winner", await b.run(`document.querySelectorAll("#rail button")[2].textContent`), "OrderMy Mod 2 wins");
  });

  const mine = at("desktop", "Merged");
  const asked = JSON.parse(python(MERGE, at("games/CUSA03173"), mine, ...[...order].reverse().map((n) => at("mods", n))));
  await part("the merge", async () => {
    await ready("good");
    check("no error", await merge(), "");
    // In lower case: mods spell a folder in different ways, and the first to arrive names it.
    const wanted = Object.fromEntries(Object.entries(tree(mine)).map(([k, v]) => ["merged/" + k.toLowerCase(), v]));
    const got = Object.fromEntries(Object.entries(await left()).filter(([k]) => !k.endsWith("/")).map(([k, v]) => [k.toLowerCase(), v]));
    check("the desktop merger's files", Object.entries(wanted).filter(([k, v]) => got[k] !== v).map(([k]) => k), []);
    check("and no others", Object.keys(got).filter((k) => !(k in wanted)), []);
    const log = readFileSync(mine + ".log", "utf8").trim().split("\n");
    check("the desktop merger's log", (await b.run("state.result.log")).trim().split("\r\n"), log);
    check("the page's counts", await b.run("[state.result.files, state.result.clashes, state.result.whole.length]"),
      [Number(log.at(-1).match(/\d+/)[0]), log.filter((l) => l.startsWith("CONFLICT ")).length, log.filter((l) => l.startsWith("NOT MERGED ")).length]);
    check("a merge that will not work says so", [log.filter((l) => l.startsWith("WARNING ")).length, await b.run(`[...document.querySelectorAll("p.bad:not(.soft)")].map((p) => [/uses the variable "Gun" of Mod, /.test(p.textContent), p.textContent.slice(0, 30)])`)],
      [1, [[true, "This merge will not work right"]]]);
    check("number 1 wins", await b.run("[...new Set([...state.result.groups.flatMap(([, g]) => g), ...state.result.whole].filter((c) => !/sound/.test(c.file)).map((c) => c.winner))]"), ["My Mod 2"]);
    check("every game file the merger reads is handed over", await b.run(`Promise.all([gameFor(state.game.base, picked()), gameFor(state.game.update, picked())]).then((all) => ${JSON.stringify(asked)}.filter((k) => !all.flat().some(([p]) => p === "dvdroot_ps4/" + k)))`), []);
    check("focus is on the result", await b.run("document.activeElement.id"), "panel");
  });

  await part("the result's look", async () => {
    await b.run(`(() => { const c = (file, winner) => ({ file, what: "a.tpf texture c10_0a", sides: "", winner }); state.shown = state.result;
      state.result = { ...state.result, clashes: 5, groups: [["Maps", [c("map\\\\m10.msb", "Mod"), c("x", "Mod 2"), c("x", "Mod 2")]], ["Text", [c("x", "Mod"), c("x", "Mod")]]] }; draw(); })()`);
    check("who won how many", await b.run("[...document.querySelectorAll('summary span')].map((s) => s.textContent)"), ["2", "3: Mod 2 won 2, Mod won 1", "2, Mod won"]);
    check("files that could not be combined come first", await b.run("[...document.querySelectorAll('h3')].map((h) => [h.textContent, !!h.querySelector('svg')])"), [["2 files could not be combined", true], ["5 clashes where mods changed the same thing", false]]);
    check("file names are in the fixed-width type", await b.run("[...document.querySelectorAll('details')[1].querySelectorAll('li:first-child code')].map((c) => c.textContent)"), ["a.tpf", "c10_0a", "map\\\\m10.msb"].map((t) => t.replace("\\\\", "\\")));
    await b.run("state.result = state.shown; draw()");
  });

  await part("the result stays until an answer changes", async () => {
    await b.click("Order");
    await b.click("Merge");
    check("after a look at the order", await b.run("document.querySelector('h2').textContent"), "Merged is ready");
    await b.click("Order");
    await b.click("Move Mod down");
    await b.click("Merge");
    check("after moving a mod", await b.run("document.querySelector('h2').textContent"), "Name your new mod");
  });

  await part("reading the log", async () => {
    const line = (l) => b.run(`(() => { const r = results({ lines: ${JSON.stringify([].concat(l))}, of: 9, started: 0 }, [{ name: "Mod", keys: new Set() }, { name: "Mod 2", keys: new Set(["param/a b.gparam"]) }, { name: "textures", keys: new Set() }], "M", { name: "t" }); return [...r.groups.flatMap(([k, g]) => g.map((c) => [k, c.file, c.what, c.winner])), ...r.whole.map((c) => [c.file, c.winner])]; })()`);
    check("names within names", await line("CONFLICT chr\\a.bnd x: Mod 1 bytes, Mod 2 3 bytes -> Mod 2 wins"), [["Characters", "chr\\a.bnd", "x", "Mod 2"]]);
    check("a texture clash", await line("CONFLICT chr\\a.bnd textures b: Mod 2 changes, Mod paints -> Mod's model with the textures it was made with wins"), [["Characters", "chr\\a.bnd", "textures b", "Mod"]]);
    check("the game's model", await line("CONFLICT chr\\a.bnd b and its textures: Mod 2 changes, Mod paints -> the game's model with Mod's textures wins"), [["Characters", "chr\\a.bnd", "b and its textures", "Mod"]]);
    check("signs in a text", await line('CONFLICT msg\\a.bnd text 1 (Note: a -> b wins): Mod "x: y", Mod 2 "p -> Mod wins" -> Mod 2 wins'), [["Text", "msg\\a.bnd", "text 1 (Note: a -> b wins)", "Mod 2"]]);
    check("a space in a file's name", await line("CONFLICT param\\a b.gparam set 1: Mod 1, Mod 2 2 -> Mod 2 wins"), [["Stats and items", "param\\a b.gparam", "set 1", "Mod 2"]]);
    check("a file taken whole", await line("NOT MERGED map\\m10.msb: Mod, Mod 2 -> Mod 2 wins (why: a -> b wins (x))"), [["map\\m10.msb", "Mod 2"]]);
    check("a clash is not called a merge without one", await b.run(`(() => { state.result = results({ lines: ["NOT MERGED map\\\\m10.msb: Mod, Mod 2 -> Mod 2 wins (x)", "DONE 1 files, 0 conflicts, 1 not merged"], of: 1, started: 0 }, picked(), "M", { name: "t" }); state.step = 3; draw(); const t = $("panel").textContent; state.result = null; draw(); return /every change of every mod/.test(t); })()`), false);
  });

  await part("folders that must not be touched", async () => {
    await ready("taken", "MERGED ");
    await b.run(`(async () => { const d = await state.target.getDirectoryHandle("Merged", { create: true }), f = await d.getFileHandle("mine.txt", { create: true }), w = await f.createWritable(); await w.write("mine"); await w.close(); await state.target.getFileHandle("File", { create: true }); })()`);
    const before = await left();
    check("a name that is taken in other letters", await merge(), '"taken" already has a folder named "MERGED". Type another name.');
    await b.run(`T.name("file")`);
    check("a name a file has", await merge(), '"taken" already has a folder named "file". Type another name.');
    // Another program makes the folder while this merge still reads the mods, and then the merge fails.
    await b.run(`(() => { T.name("Later"); T.hook((name) => { if (/dcx$/.test(name)) throw new DOMException("", "QuotaExceededError"); });
      const { worker, ready } = spare; spare = { worker, ready: { then: (done, fail) => ready.then(async () => { await (await state.target.getDirectoryHandle("Later", { create: true })).getFileHandle("mine.txt", { create: true }); }).then(done, fail) } }; })()`);
    check("a folder that comes up meanwhile", await merge(), '"taken" already has a folder named "Later". Type another name.');
    check("nothing was touched", Object.keys(await left()).sort(), [...Object.keys(before), "Later/", "Later/mine.txt"].sort());
    await ready("t0");
    await b.run(`state.target = state.mods.find((m) => m.name === "Mod").handle; state.target.requestPermission = async () => "granted"; draw()`);
    check("a folder inside a mod", await merge(), '"Mod" is inside the mod "Mod", which is never changed. Choose another folder for the new mod.');
    await b.run(`state.target = state.game.base; state.target.requestPermission = async () => "granted"; draw()`);
    check("a folder inside the game", await merge(), '"CUSA03173" is inside your game, which is never changed. Choose another folder for the new mod.');
    await ready("t0");
    await b.run(`state.target.requestPermission = async () => "denied"`);
    check("the browser's question answered with no", await merge(), "The browser was not allowed to use that folder. Try again and choose Allow, or Save changes, when it asks.");
    check("nothing was made", await left(), {});
    check("the name the page proposes is one it takes", await b.run(`(() => { const old = state.mods[0].name; state.mods[0].name = "M".repeat(59) + ". 2"; state.named = false; draw(); const bad = nameProblem(state.name); state.mods[0].name = old; return [state.name.length, bad]; })()`), [59, ""]);
    for (const bad of ["con", "a.lnk", "a.url", "a.", ".a", "a:b", "a.tmp"]) check(`the name ${bad}`, await b.run(`nameProblem(${JSON.stringify(bad)})`), "That cannot be a folder name.");
  });

  await part("Stop", async () => {
    const stopped = "Merge stopped. Nothing was saved.";
    await ready("stop1");
    await b.run(`(() => { const { worker } = spare; spare = { worker, ready: new Promise(() => {}) }; })()`);
    await b.click("Merge 3 mods");
    await b.until("!!state.run");
    await b.click("Stop");
    await over();
    check("while the merger still starts", [await b.run("[state.error, $('live').textContent]"), await left()], [[stopped, stopped], {}]);
    await ready("stop2");
    await b.run("T.hook((name) => name.includes('UNFINISHED') ? 0 : new Promise((r) => setTimeout(r, 700)))");
    await b.click("Merge 3 mods");
    await b.until("state.run?.of > 0");
    // Looked at in the same moment: on a busy PC the merge has stopped before the next message.
    check("the button says so, and the focus is kept", await b.run(`(() => { [...document.querySelectorAll(".actions button")].find((x) => x.textContent === "Stop").click();
      return [document.activeElement.id, ...[...document.querySelectorAll(".actions button")].map((x) => [x.textContent, x.disabled])]; })()`), ["panel", ["Stopping…", true]]);
    await over();
    check("while files are being saved", [await b.run("state.error"), await left()], [stopped, {}]);
    await sleep(900);
    check("and nothing comes back", await left(), {});
    check("focus after Stop", await b.run("document.activeElement.id"), "panel");
    await b.run("T.hook()");
    check("the same merge again", [await merge(), Object.keys(await left()).length > 100], ["", true]);
  });

  await part("things that go wrong", async () => {
    await ready("full");
    await b.run(`(() => { let n = 0; T.hook((name) => { if (++n > 30) throw new DOMException("no space", "QuotaExceededError"); }); })()`);
    check("a full disk", [await merge(), await left()], ["The disk is full. Free some space and merge again.", {}]);
    await ready("blocked");
    await b.run(`T.hook((name) => { if (/^o0/.test(name)) throw new DOMException("blocked", "AbortError"); })`);
    check("a file the browser does not save", [/^The browser refused to save ".*o0\d+\.objbnd\.dcx"/.test(await merge()), await left()], [true, {}]);
    await ready("crash");
    await b.run(`(() => { const { worker } = spare; T.hook(async (name) => { if (/^o0000/.test(name)) worker.onerror({ message: "out of memory" }); }); })()`);
    check("the merger's worker dies", [await merge(), await left()], ["The merger stopped with an error: out of memory", {}]);
    await ready("held");
    await b.run(`(() => { const all = T.files; T.hook((name) => { if (/^o0/.test(name)) throw new DOMException("no space", "QuotaExceededError"); }, (name) => { if (name === "Merged") throw new DOMException("", "NoModificationAllowedError"); }); })()`);
    check("a folder that cannot be removed", await merge(), 'The disk is full. Free some space and merge again. The unfinished folder "Merged" is still there: delete it yourself.');
    check("it still says that it is unfinished", Object.keys(await left()).filter((k) => k.includes("UNFINISHED")).length, 1);
    await b.run("T.hook()");
    check("and it is not offered as a mod", await b.run("addMods(state.target).catch((e) => e.message.split('.')[0])"), 'No mods in "held"');
    // The mods and the game change while the page is open.
    writeFileSync(at("mods/Mod/dvdroot_ps4/obj/new.bin"), "new");
    rmSync(at("mods/Mod/dvdroot_ps4/obj/o0000.objbnd.dcx"));
    await ready("changed");
    check("a mod that changed since it was added", [await merge(), await left().then((f) => ["Merged/dvdroot_ps4/obj/new.bin" in f, "Merged/dvdroot_ps4/obj/o0000.objbnd.dcx" in f])], ["", [true, false]]);
    await ready("gone");
    await b.run(`(() => { globalThis.hold = new Promise((r) => (globalThis.free = r)); T.hook((name) => { if (name.includes("UNFINISHED")) { globalThis.held = true; return hold; } }); })()`);
    await b.click("Merge 3 mods");
    await b.until("globalThis.held === true");
    rmSync(at("mods/Mod/dvdroot_ps4/obj/o0001.objbnd.dcx"));
    await b.run("free()");
    await over();
    check("a file that goes away during the merge", [/^"[^"]*o0001\.objbnd\.dcx" (is gone|could not be read)/.test(await b.run("state.error")), await left()], [true, {}]);
  });

  await part("many mods, and a folder with one mod", async () => {
    await b.run("go(1)");
    await b.drop(at("one"));
    // As after a merge that was saved into the folder the one mod is in.
    mkdirSync(at("one/Merged/dvdroot_ps4/chr"), { recursive: true });
    writeFileSync(at("one/Merged/dvdroot_ps4/chr/a.bin"), "x");
    await ready("one");
    await b.run("for (const m of state.mods) m.on = ['one', 'Mod'].includes(m.name); draw()");
    await b.click("Merge 2 mods");
    await over();
    check("a second merge of the one mod in a folder", await b.run("[state.error, state.result?.order.length]"), ["", 2]);
    check("more animations than the game has room for", await b.run(`(() => { const old = state.result, seen = () => $("panel").textContent.includes("Play this mod in Nightwatch");
      const show = (...lines) => { state.result = results({ lines, of: 1, started: 0 }, picked(), "x", { name: "y" }); go(3); return seen(); };
      const got = [show("INFO c0000.hkx: NEEDS NIGHTWATCH: 9023 clips, and", "DONE 1 files"), show("INFO c0000.hkx: 8000 clips, 3 added objects", "DONE 1 files")]; state.result = old; return got; })()`), [true, false]);
    check("300 mods", await b.run(`(async () => { go(1); await addMods(T.fake("many", Object.fromEntries([...Array(300)].map((_, i) => ["m" + i, { chr: { ["c" + i]: "x" } }])))); state.error = ""; for (const m of state.mods) m.on = true; go(2);
      return [document.querySelectorAll(".order li").length, picked().length === state.mods.length]; })()`), [303 + 1, true]);
  });

  await part("a disk that tells upper from lower case", async () => {
    const got = await b.run(`(async () => {
      const game = { Dvdroot_PS4: { PARAM: { GameParam: { "gameparam.parambnd.dcx": "g" } }, Menu: { "MENU_Knowledge_00007.tpf.dcx": "m" }, chr: { "C1000.chrbnd.dcx": "c" } } };
      const mod = [{ keys: new Set(["chr/c1000.chrbnd.dcx"]) }];
      const asks = async (tree) => (await gameFor(T.fake("CUSA03173", tree), mod)).map(([p]) => p).sort();
      const two = { chr: { "a.bin": "1" }, Chr: { "b.bin": "2" }, CHR: { "A.bin": "3" } };
      const read = await walk(T.fake("m", two));
      return [await asks(game), await asks({ DVDROOT_PS4: game.Dvdroot_PS4 }), await asks({ dvdroot_ps4: game.Dvdroot_PS4 }), read.map(([p]) => p).sort()];
    })()`);
    const files = ["dvdroot_ps4/chr/c1000.chrbnd.dcx", "dvdroot_ps4/menu/menu_knowledge_00007.tpf.dcx", "dvdroot_ps4/param/gameparam/gameparam.parambnd.dcx"];
    check("the game's files, however they are spelled", got.slice(0, 3), [files, files, files]);
    check("folders that differ only in case", got[3], ["CHR/A.bin", "Chr/b.bin", "chr/a.bin"]);
  });

  // Players open the page from the disk, where a browser allows less than on a server.
  await part("the page opened as a file", async () => {
    const served = b.trouble;
    await b.close();
    b = await open(pathToFileURL(page).href, 9000 + Math.floor(Math.random() * 900));
    b.trouble.push(...served);
    await b.run(`(${INSIDE})()`);
    await b.drop(at("games/CUSA03173"));
    await b.run("go(1)");
    await b.drop(at("mods/Mod"), at("mods/Mod 2"));
    // The next visit. Only a person can answer the browser's question, so the folders are allowed again by dropping them.
    await b.run("state.mods.reverse(); state.mods[0].on = false; attempt('', async () => {})");
    await b.until("last?.mods?.length === 2 && !last.mods[0].on");
    await b.send("Page.reload");
    await sleep(500);
    await b.until("!!document.querySelector('.actions .go')?.textContent.startsWith('Use last')");
    await b.run(`(${INSIDE})()`);
    await b.run("FileSystemHandle.prototype.requestPermission = async function ({ mode }) { (globalThis.asked ??= []).push(this.name + ' ' + mode); return 'granted'; }");
    await b.run("globalThis.kept = last; 0");
    await b.drop(at("games/CUSA03173"));
    await b.run("go(1)");
    await b.drop(at("mods/Mod"), at("mods/Mod 2"));
    await sleep(300); // the page keeps these too
    await b.run("last = kept; state.game = null; state.mods = []; go(0)");
    await b.click("Use last time's folders");
    await b.until("!state.busy");
    check("the folders of last time", await b.run("[state.error, state.step, state.game?.base.name, state.mods.map((m) => m.name + ' ' + m.on), asked]"),
      ["", 1, "CUSA03173", ["Mod 2 false", "Mod true"], ["CUSA03173 read", "Mod 2 read", "Mod read"]]);
    await b.run("state.mods.reverse(); for (const m of state.mods) m.on = true");
    await b.run('FileSystemDirectoryHandle.prototype.resolve = async () => null; state.target = T.memory("disk"); go(3); T.name("Merged")');
    await b.click("Merge 2 mods");
    await over();
    check("it merges", await b.run("(async () => [state.error, !!state.result, Object.keys(await T.files()).length > 80])()"), ["", true, true]);
    check("a worker that cannot start is an error, not a wait", await b.run(`(async () => { const real = Worker; Worker = function (url) { return new real(url, { type: "module" }); };
      try { return await Promise.race([engine().ready.then(() => "ready", (e) => e.message), new Promise((r) => setTimeout(r, 10000, "waits"))]); } finally { Worker = real; } })()`), "The merger could not start in this browser.");
  });

  check("no error behind the page's back and no network", b.trouble, []);
} catch (error) {
  failed++;
  console.log("FAILED " + error.stack);
} finally {
  await b?.close();
  server.close();
  for (let i = 0; i < 10 && existsSync(work); i++) { try { rmSync(work, { recursive: true, force: true }); } catch { await sleep(500); } }
}
console.log(`${done - failed > 0 ? done - failed : 0} of ${done} checks passed in ${Math.round((Date.now() - started) / 1000)} s`);
process.exit(failed ? 1 : 0);
