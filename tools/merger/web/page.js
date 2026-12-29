"use strict";
// --- small helpers ---------------------------------------------------------------------------------------------------
const $ = (id) => document.getElementById(id);
const count = (n, one, many = one + "s") => `${n.toLocaleString("en")} ${n === 1 ? one : many}`;
/** An element: el("button.b.go", {onclick}, "Merge", child...) */
function el(tag, props = {}, ...children) {
  const [name, ...classes] = tag.split(".");
  const node = document.createElement(name);
  if (classes.length) node.className = classes.join(" ");
  for (const [key, value] of Object.entries(props)) {
    if (key.startsWith("aria") || key === "role" || key === "for") node.setAttribute(key.replace("aria", "aria-").toLowerCase().replace("--", "-"), value);
    else node[key] = value;
  }
  node.append(...children.flat().filter((c) => c != null && c !== false));
  return node;
}
function icon(name) {
  const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
  svg.setAttribute("class", "i");
  svg.setAttribute("aria-hidden", "true");
  const use = document.createElementNS("http://www.w3.org/2000/svg", "use");
  use.setAttribute("href", "#i-" + name);
  svg.append(use);
  return svg;
}
const say = (text) => ($("live").textContent = text);

// --- folders ---------------------------------------------------------------------------------------------------------
const GAME_FOLDERS = new Set("action adhoc chr event facegen font map menu movie msg mtd obj other param paramdef parts remo script sfx shader sound".split(" "));
const SERIALS = "CUSA03173 CUSA00900 CUSA00207 CUSA00208 CUSA00299 CUSA01363 CUSA03179 CUSA03014 CUSA03023".split(" ");
const LOOSE = /\.(txt|md|jpg|png|ini)$/i;

let listings = new WeakMap();
/** {name in lower case: handle} of a folder, read once. `all`: every handle, as names on some disks differ only in case. */
async function list(folder) {
  if (!listings.has(folder)) {
    const found = new Map(), all = [];
    for await (const [, handle] of folder.entries()) all.push(handle);
    all.sort((a, b) => a.name < b.name ? -1 : 1);
    for (const handle of all) if (!found.has(handle.name.toLowerCase())) found.set(handle.name.toLowerCase(), handle);
    listings.set(folder, Object.assign(found, { all }));
  }
  return listings.get(folder);
}
async function child(folder, path, kind) {
  let here = folder;
  for (const name of path.toLowerCase().split("/")) {
    if (here?.kind !== "directory") return null;
    here = (await list(here)).get(name);
  }
  return here && (!kind || here.kind === kind) ? here : null;
}
/** Finds files of a big folder by name. Listing the game's folders (27,000 files) takes over a minute; where the disk does
 * not tell upper from lower case, as on Windows, a name in lower case is asked for as it is. */
async function finder(root) {
  const { name } = await child(root, "dvdroot_ps4", "directory"), low = name.toLowerCase();
  if (!await root.getDirectoryHandle(name === low ? name.toUpperCase() : low).catch(() => null)) return (path) => child(root, path, "file");
  const folders = new Map([["", Promise.resolve(root)]]);
  const folder = (path) => {
    if (!folders.has(path)) {
      const cut = path.lastIndexOf("/");
      folders.set(path, folder(path.slice(0, Math.max(cut, 0))).then((up) => up && up.getDirectoryHandle(path.slice(cut + 1)).catch(absent)));
    }
    return folders.get(path);
  };
  const absent = (error) => { if (error.name === "NotFoundError" || error.name === "TypeMismatchError") return null; throw error; };
  return async (path) => {
    const cut = path.lastIndexOf("/"), up = await folder(path.slice(0, Math.max(cut, 0)));
    return up && up.getFileHandle(path.slice(cut + 1)).catch(absent);
  };
}
/** Where a mod's game files start, as merger.py's content_root finds it: {mod, folder, prefix} or null. `mod`: the folder
 * itself, or the one it wraps; the mod's own tables (nightwatch.json) are there. */
async function contentRoot(folder) {
  if ((await list(folder)).has(UNFINISHED.toLowerCase())) return null; // left by a page that was closed during a merge
  for (const wrapper of ["", "app0", ...SERIALS]) {
    const base = wrapper ? await child(folder, wrapper, "directory") : folder;
    if (base && await child(base, "dvdroot_ps4", "directory")) return { mod: folder, folder: base, prefix: "" };
  }
  const entries = (await list(folder)).all.filter((h) => !h.name.startsWith("."));
  const folders = entries.filter((h) => h.kind === "directory");
  if (folders.length && folders.every((h) => GAME_FOLDERS.has(h.name.toLowerCase()))) return { mod: folder, folder, prefix: "dvdroot_ps4/" };
  if (folders.length === 1 && entries.every((h) => h.kind === "directory" || LOOSE.test(h.name))) return contentRoot(folders[0]);
  return null;
}
/** Every file under a folder: [[path, handle]]. */
async function walk(folder, at = "") {
  const parts = await Promise.all((await list(folder)).all.map((h) => h.kind === "file" ? [[at + h.name, h]] : walk(h, at + h.name + "/")));
  return parts.flat();
}
/** A mod: {from: the folder picked, handle: the mod in it, name, keys: its game files, lower case under dvdroot_ps4}, or null. */
async function readMod(from) {
  const root = await contentRoot(from);
  if (!root) return null;
  const keys = new Set();
  for (const [path] of await walk(root.folder)) {
    const full = (root.prefix + path).toLowerCase();
    if (full.startsWith("dvdroot_ps4/")) keys.add(full.slice(12));
  }
  return keys.size ? { from, handle: root.mod, name: from.name, keys } : null;
}
/** The version in sce_sys\param.sfo ("01.09"), or "". */
async function version(folder) {
  const sfo = await child(folder, "sce_sys/param.sfo", "file");
  if (!sfo) return "";
  const data = await (await sfo.getFile()).arrayBuffer(), view = new DataView(data), text = new TextDecoder();
  if (data.byteLength < 20 || view.getUint32(0) !== 0x00505346) return "";
  const keys = view.getUint32(8, true), values = view.getUint32(12, true), total = view.getUint32(16, true);
  for (let i = 0; i < total && 36 + i * 16 <= data.byteLength; i++) {
    const at = 20 + i * 16, end = (from) => { let e = from; while (e < data.byteLength && view.getUint8(e)) e++; return e; };
    const key = keys + view.getUint16(at, true), value = values + view.getUint32(at + 12, true);
    if (text.decode(data.slice(key, end(key))) === "APP_VER") return text.decode(data.slice(value, end(value)));
  }
  return "";
}

// --- what the player has answered --------------------------------------------------------------------------------------
const state = { step: 0, game: null, mods: [], name: "", named: false, target: null, error: "", busy: "", run: null, result: null };
const picked = () => state.mods.filter((m) => m.on);
const KINDS = [
  [/^param\/drawparam/, "Lighting"], [/^param\//, "Stats and items"], [/^msg\//, "Text"], [/^event\//, "Events"],
  [/^script\/talk/, "Dialogue"], [/^script\//, "Enemy AI"], [/^map\/mapstudio/, "Maps"], [/^map\//, "Map models"],
  [/^menu\//, "Icons and menus"], [/^chr\/.*(anibnd|behbnd)/, "Animations"], [/^chr\//, "Characters"],
  [/^parts\//, "Weapons and armour"], [/^sfx\//, "Effects"], [/^obj\//, "Objects"], [/^sound\//, "Sound"],
  [/^action\//, "Player moves"]];
const kindOf = (path) => { const low = path.toLowerCase().replaceAll("\\", "/"); return KINDS.find(([test]) => test.test(low))?.[1] ?? "Other files"; };

async function useGame(folder) {
  let base = folder, update = null;
  if (!await child(folder, "dvdroot_ps4", "directory")) {
    // The folder that holds the game's folder, and its update's beside it.
    const inside = (await list(folder)).all.filter((h) => h.kind === "directory").map((h) => h.name.toLowerCase());
    const named = SERIALS.map((s) => s.toLowerCase()).find((s) => inside.includes(s));
    base = named && await child(folder, named);
    if (!base || !await child(base, "dvdroot_ps4", "directory")) {
      if (folder.name.toLowerCase() === "dvdroot_ps4") throw new Error("That is the dvdroot_ps4 folder itself. Pick the folder it is in.");
      throw new Error(`No game files in "${folder.name}". Pick the folder that has dvdroot_ps4 inside.`);
    }
    for (const name of [named + "-patch", named + "-update"]) { // in the merger's order
      const beside = await child(folder, name, "directory");
      if (beside && await child(beside, "eboot.bin", "file") && await child(beside, "dvdroot_ps4", "directory")) { update = beside; break; }
    }
  }
  if (!await child(base, "dvdroot_ps4/param/gameparam/gameparam.parambnd.dcx", "file"))
    throw new Error(`"${base.name}" has a dvdroot_ps4 folder, but its game files are missing or still packed.`);
  state.game = { base, update, version: await version(update ?? base) };
  state.result = null;
}
async function useUpdate(folder) {
  if (!await child(folder, "dvdroot_ps4", "directory")) throw new Error(`No game files in "${folder.name}". Pick the update's folder that has dvdroot_ps4 inside.`);
  state.game = { ...state.game, update: folder, version: await version(folder) };
  state.result = null;
}
async function addMods(folder) {
  const found = [], own = await readMod(folder);
  if (own) found.push(own);
  else {
    for (const inside of (await list(folder)).all) {
      if (inside.kind !== "directory" || inside.name.startsWith(".") || inside.name.toLowerCase().endsWith(".tmp")) continue;
      const mod = await readMod(inside);
      if (mod) found.push(mod);
    }
    if (found.length) state.target ??= folder;
  }
  if (!found.length) throw new Error(`No mods in "${folder.name}". A mod is a folder with dvdroot_ps4 inside, or with folders like chr, param or parts.`);
  const before = state.mods.length;
  let twin = "";
  for (const mod of found) {
    const known = state.mods.find((m) => m.name.toLowerCase() === mod.name.toLowerCase());
    if (!known) { state.mods.push({ ...mod, source: folder, on: !!own }); state.result = null; }
    else if (!await known.from.isSameEntry(mod.from)) twin = mod.name;
  }
  if (twin) throw new Error(`Another mod in the list is named "${twin}" too. Rename one of the two folders and add it again.`);
  if (state.mods.length === before) throw new Error(own ? `"${folder.name}" is already in the list.` : `Every mod in "${folder.name}" is already in the list.`);
}
/** How many files more than one ticked mod ships. */
function shared() {
  const seen = new Map();
  for (const mod of picked()) for (const key of mod.keys) seen.set(key, (seen.get(key) ?? 0) + 1);
  return [...seen.values()].filter((n) => n > 1).length;
}
function nameProblem(name) {
  if (!name) return "Type a name for the new mod.";
  if (/[<>:"/\\|?*\x00-\x1f]/.test(name) || /^\.|\.$|\.(tmp|lnk|local|scf|url)$/i.test(name) || /^(con|prn|aux|nul|com\d|lpt\d)(\.|$)/i.test(name)) return "That cannot be a folder name.";
  if (name.length > 60) return "That name is too long.";
  return "";
}

// --- the folders of last time -------------------------------------------------------------------------------------------
let last = null; // {base, update, sources, target, mods: [{name, on}]}: folders the browser keeps for the page
/** Runs one request on the page's own store in the browser. */
const stored = (mode, ask) => new Promise((done, fail) => {
  const open = indexedDB.open("nightwatch-mod-merger", 1);
  open.onupgradeneeded = () => open.result.createObjectStore("last");
  open.onerror = () => fail(open.error);
  open.onsuccess = () => {
    const db = open.result, work = db.transaction("last", mode);
    let asked;
    work.oncomplete = () => { db.close(); done(asked?.result); };
    work.onabort = () => { db.close(); fail(work.error); };
    try { asked = ask(work.objectStore("last")); } catch (error) { fail(error); } // something it cannot keep
  };
});
/** Keeps the folders and ticks for the next visit; what is not chosen yet stays as it was. */
async function remember() {
  const { game, mods, target } = state;
  if (!game) return;
  const now = { ...last, base: game.base, update: game.update };
  if (mods.length) Object.assign(now, { sources: [...new Set(mods.map((m) => m.source))], mods: mods.map(({ name, on }) => ({ name, on })), target });
  await stored("readwrite", (store) => store.put(now, "folders"));
  last = now;
}
/** Takes the folders of last time again. The browser asks the player first. */
async function useLast() {
  const { base, update, sources = [], target, mods = [] } = last;
  const asks = [[base, "read"], [update, "read"], [target, "readwrite"]];
  for (const source of sources) if (!await target?.isSameEntry(source)) asks.push([source, "read"]);
  // All at once, while the click still counts for the browser.
  const answers = await Promise.all(asks.filter(([folder]) => folder).map(([folder, mode]) => folder.requestPermission({ mode })));
  if (answers[0] !== "granted") throw new DOMException("", "NotAllowedError");
  await useGame(base);
  if (update) await useUpdate(update);
  if (!sources.length) return;
  state.step = 1;
  let first = null; // a folder that is gone does not keep out the others
  for (const source of sources) await addMods(source).catch((error) => (first ??= error));
  const at = (mod) => { const i = mods.findIndex((m) => m.name === mod.name); return i < 0 ? mods.length : i; };
  for (const mod of state.mods) mod.on = !!mods[at(mod)]?.on;
  state.mods.sort((a, b) => at(a) - at(b));
  state.target = target ?? state.target;
  if (first) throw first;
}

/** Runs something that can fail, with its error on the page. */
async function attempt(busy, work) {
  if (state.busy) return;
  state.busy = busy;
  state.error = "";
  draw();
  try { await work(); } catch (error) {
    if (error?.name !== "AbortError") state.error = plain(error);
  }
  remember().catch(() => {}); // a browser that keeps nothing merges all the same
  state.busy = "";
  draw();
}
/** An error for the player; `file` on it is the file it was about. */
const plain = (error) => ({
  AbortError: `The browser refused to save ${error?.file ? `"${error.file}"` : "a file"}. Choose another folder and try again.`,
  NotAllowedError: "The browser was not allowed to use that folder. Try again and choose Allow, or Save changes, when it asks.",
  SecurityError: "The browser does not open that folder. Move your files out of system folders such as Program Files.",
  NotFoundError: `${error?.file ? `"${error.file}"` : "A file or folder"} is gone. It may have been moved or renamed. Pick it again.`,
  QuotaExceededError: "The disk is full. Free some space and merge again.",
  NotReadableError: `${error?.file ? `"${error.file}"` : "A file"} could not be read. Close the game and other programs that use it, then try again.`,
  NoModificationAllowedError: `${error?.file ? `"${error.file}"` : "A file"} is in use. Close other programs that use the folder, then try again.`,
}[error?.name] ?? error?.message ?? String(error));
/** Notes on an error which file it was about. */
const about = (file, work) => work.catch((error) => { error.file ??= file; throw error; });
const pick = (id, mode = "read") => showDirectoryPicker({ id, mode });

// --- the merge ---------------------------------------------------------------------------------------------------------
const packed = (id) => fetch("data:application/octet-stream;base64," + $(id).textContent.trim()).then((r) => r.body.pipeThrough(new DecompressionStream("gzip"))).then((s) => new Response(s).arrayBuffer());
let spare = null;
/** A worker with the merger loaded; one is kept warm. */
function engine() {
  // A classic worker: a page opened from the disk may not start a module worker.
  const worker = new Worker(URL.createObjectURL(new Blob([$("worker").textContent], { type: "text/javascript" })));
  const up = new Promise((done, fail) => { // listens from the start: a worker that is refused says so at once
    worker.onmessage = ({ data }) => data.ready ? done() : fail(new Error(data.crash));
    worker.onerror = (e) => fail(new Error(e.message || "The merger could not start in this browser."));
  });
  up.catch(() => {});
  const ready = (async () => {
    const parts = {};
    for (const node of document.querySelectorAll("script[data-part]")) parts[node.dataset.part] = { type: node.dataset.type, bytes: await packed(node.id) };
    worker.postMessage({ boot: { parts, sources: JSON.parse($("sources").textContent), driver: $("driver").textContent } }, Object.values(parts).map((p) => p.bytes));
    await up;
    return worker;
  })();
  ready.catch(() => {});
  return { worker, ready };
}

/** The game files a merge can ask for: those the mods change, their other halves, and the tables behind names and icons. */
async function gameFor(root, mods) {
  const keys = new Set(["param/gameparam/gameparam.parambnd.dcx", "paramdef/paramdef.paramdefbnd.dcx", "menu/common.tpf.dcx", "msg/engus/item.msgbnd.dcx"]);
  for (const mod of mods) for (const key of mod.keys) {
    keys.add(key);
    const half = key.match(/^(chr\/c\d+)(\.chrbnd|_2\.tpf)((?:\.dcx)?)$/);
    if (half) keys.add(half[1] + (half[2] === ".chrbnd" ? "_2.tpf" : ".chrbnd") + half[3]);
  }
  const menu = await child(root, "dvdroot_ps4/menu", "directory");
  if (menu) for (const name of (await list(menu)).keys()) if (name.startsWith("menu_knowledge_")) keys.add("menu/" + name);
  const find = await finder(root);
  const files = await Promise.all([...keys].map(async (key) => {
    const handle = await find("dvdroot_ps4/" + key);
    return handle && ["dvdroot_ps4/" + key, await about(key, handle.getFile())];
  }));
  return files.filter(Boolean);
}

const UNFINISHED = "UNFINISHED MERGE - delete this folder.txt";
const STOPPED = new Error("Merge stopped. Nothing was saved.");
/** Removes a file or folder this merge made. A virus scanner can hold a new file for a moment. */
async function discard(from, name) {
  for (let tries = 10; tries--;) {
    try { await from.removeEntry(name, { recursive: true }); return true; } catch (error) { if (error.name === "NotFoundError") return true; }
    await new Promise((r) => setTimeout(r, 300));
  }
  return false;
}
async function mergeNow() {
  const name = state.name.trim(), order = picked(), { target, game } = state;
  // Asked first, while the click still counts for the browser.
  if ((await target.requestPermission?.({ mode: "readwrite" }) ?? "granted") !== "granted") throw new DOMException("", "NotAllowedError");
  for (const [folder, what] of [[game.base, "your game"], [game.update, "your game's update"], ...order.map((m) => [m.handle, `the mod "${m.name}"`])])
    if (await folder?.resolve(target)) throw new Error(`"${target.name}" is inside ${what}, which is never changed. Choose another folder for the new mod.`);
  const free = async () => {
    listings.delete(target);
    if ((await list(target)).has(name.toLowerCase())) throw new Error(`"${target.name}" already has a folder named "${name}". Type another name.`);
  };
  await free();
  const run = state.run = { at: 0, of: 0, file: "", lines: [], started: performance.now() };
  // Whatever ends the merge early, Stop included, goes through run.halt, and what the merge waits for ends with it.
  const halted = new Promise((_, fail) => (run.halt = fail)), or = (work) => Promise.race([work, halted]);
  halted.catch(() => {});
  state.step = 3;
  draw();
  const { worker, ready } = spare ?? engine();
  spare = null;
  const saves = [];
  let made = null, over = false, failed = null;
  try {
    await or(ready);
    listings = new WeakMap(); // the folders may have changed since they were picked
    const files = (mod) => walk(mod.handle).then((all) => Promise.all(all.map(async ([path, h]) => [path, await about(path, h.getFile())])));
    // The merger lets the last mod win; the page's number 1 is that one.
    const mods = await or(Promise.all([...order].reverse().map(async (mod) => {
      const now = await about(mod.name, readMod(mod.handle));
      if (!now) throw new Error(`"${mod.name}" has no game files any more. Take it out of the list.`);
      mod.keys = now.keys;
      return { name: mod.name, files: await files(mod) };
    })));
    const update = game.update && [...await or(gameFor(game.update, order)), ["eboot.bin", new Blob([])]];
    const base = await or(gameFor(game.base, order));
    await or(free()); // another program may have made that folder meanwhile, and the page removes only its own
    const out = made = await target.getDirectoryHandle(name, { create: true });
    const folders = new Map([["", Promise.resolve(out)]]);
    const folder = (path) => { // by lower-case path: mods spell a folder in different ways
      const key = path.toLowerCase();
      if (!folders.has(key)) {
        const cut = path.lastIndexOf("/");
        folders.set(key, folder(path.slice(0, Math.max(cut, 0))).then((up) => up.getDirectoryHandle(path.slice(cut + 1), { create: true })));
      }
      return folders.get(key);
    };
    const write = async (path, data) => {
      if (over) return;
      const cut = path.lastIndexOf("/"), up = await folder(path.slice(0, Math.max(cut, 0)));
      if (over) return;
      const file = await up.getFileHandle(path.slice(cut + 1), { create: true });
      const stream = await file.createWritable();
      try {
        if (over) return;
        await stream.write(data);
        await stream.close();
      } finally { await stream.abort().catch(() => {}); } // an open stream keeps the folder from being removed
    };
    const save = (path, data) => { const saved = about(path, write(path, data)); saves.push(saved); return saved; };
    await or(save(UNFINISHED, "This merge did not finish. Delete this folder and merge again.\r\n"));
    await or(new Promise((done) => {
      let open = 0, last = false;
      worker.onerror = (e) => run.halt(new Error(`The merger stopped with an error: ${e.message || "unknown"}`));
      worker.onmessage = async ({ data }) => {
        if (data.crash) return run.halt(data.name ? new DOMException("", data.name) : new Error(`The merger stopped with an error: ${data.crash}`));
        const { step } = data;
        open++;
        run.lines.push(...step.lines);
        if (step.error) return run.halt(new Error(step.error));
        if (step.of) [run.at, run.of] = [step.at, step.of];
        run.file = [...step.files, ...step.copies].at(-1)?.[0].replace("dvdroot_ps4/", "") ?? run.file;
        last ||= step.done;
        progress();
        try {
          await Promise.all([...step.files, ...step.copies].map(([path, bytes]) => save(path, bytes)));
        } catch (error) { return run.halt(error); }
        worker.postMessage({ saved: step.size });
        if (!--open && last) done();
      };
      worker.postMessage({ merge: { game: base, update, mods, name } });
    }));
    if (!await discard(out, UNFINISHED)) throw new DOMException("", "NoModificationAllowedError");
    made = null;
    state.result = results(run, order, name, target);
    say(`${name} is ready.`);
  } catch (error) { failed = error; }
  worker.terminate();
  // The browser does not remove a folder while one of its files is still open.
  over = true;
  await Promise.allSettled(saves);
  let left = "";
  if (made && !await discard(target, name)) {
    left = ` The unfinished folder "${name}" is still there: delete it yourself.`;
    // The note that says so may be gone already.
    await made.getFileHandle(UNFINISHED, { create: true }).then((f) => f.createWritable()).then(async (s) => { await s.write("This merge did not finish. Delete this folder.\r\n"); await s.close(); }).catch(() => {});
  }
  listings.delete(target);
  state.run = null;
  spare = engine();
  if (failed) {
    const text = left ? (failed === STOPPED ? "Merge stopped." : plain(failed)) + left : plain(failed);
    if (failed === STOPPED) say(text);
    throw new Error(text);
  }
}

/** The log as the result page shows it. A line: "CONFLICT <file> <what>: <mod> <what it does>, <mod> ... -> <winner> wins". */
function results(run, order, name, target) {
  const groups = new Map(), whole = [];
  const longest = (test) => order.map((m) => m.name).filter(test).sort((a, b) => b.length - a.length)[0] ?? "";
  // The winner is a mod, "<mod>'s model with ..." or "the game's model with <mod>'s textures"; one name may be in another.
  const winner = (text) => longest((n) => text === n) || longest((n) => text.startsWith(n + "'s ") || text.endsWith(` with ${n}'s textures`)) || longest((n) => text.includes(n));
  /** [what stands before the mods' part, that part]. Names and texts of the game may hold ": " too. */
  const split = (text) => {
    const at = order.flatMap((m) => [text.indexOf(`: ${m.name} `), text.indexOf(`: ${m.name},`)]).filter((i) => i >= 0), cut = at.length ? Math.min(...at) : text.indexOf(": ");
    return cut < 0 ? [text, ""] : [text.slice(0, cut), text.slice(cut + 2)];
  };
  /** The file a line starts with: up to the first space, or a longer name if a mod ships that. */
  const fileOf = (text) => {
    const ends = [...text.matchAll(/ |$/g)].map((m) => text.slice(0, m.index));
    return ends.find((f) => order.some((m) => m.keys.has(f.toLowerCase().replaceAll("\\", "/")))) ?? ends[0];
  };
  for (const line of run.lines) {
    if (line.startsWith("CONFLICT ")) {
      const [place, sides] = split(line.slice(9)), file = fileOf(place), cut = sides.lastIndexOf(" -> "), kind = kindOf(file);
      if (!groups.has(kind)) groups.set(kind, []);
      groups.get(kind).push({ file, what: place.slice(file.length + 1), sides: sides.slice(0, Math.max(cut, 0)), winner: cut < 0 ? "" : winner(sides.slice(cut + 4).replace(/ wins$/, "")) });
    } else if (line.startsWith("NOT MERGED ")) {
      const [file, sides] = split(line.slice(11));
      whole.push({ file, what: "", sides, winner: winner(sides.match(/ -> (.*?) wins \(/)?.[1] ?? "") });
    }
  }
  const clips = Number(run.lines.join("\n").match(/NEEDS NIGHTWATCH: (\d+) clips/)?.[1] ?? 0);
  const broken = run.lines.filter((l) => l.startsWith("WARNING ")).map((l) => l.slice(8).replace(/^./, (c) => c.toUpperCase()));
  const files = Number(run.lines.at(-1)?.match(/^DONE (\d+)/)?.[1] ?? run.of);
  const sorted = [...groups].sort((a, b) => b[1].length - a[1].length);
  return { name, target: target.name, files, clips, broken, groups: sorted, clashes: sorted.reduce((n, g) => n + g[1].length, 0), whole, order: order.map((m) => m.name),
    seconds: Math.round((performance.now() - run.started) / 1000), log: run.lines.join("\r\n") + "\r\n" };
}

// --- the screens -------------------------------------------------------------------------------------------------------
const button = (label, onclick, more = {}) => el("button.b" + (more.go ? ".go" : ""), { type: "button", onclick, disabled: !!(more.disabled || state.busy) }, label);
const go = (step) => { state.step = step; state.error = ""; draw(true); };
const problem = () => state.error && (state.error === STOPPED.message ? el("p.bad.soft", {}, icon("warning"), el("span", {}, state.error))
  : el("p.bad", { role: "alert" }, icon("warning"), el("span", {}, state.error)));
const actions = (...children) => el("div.actions", {}, ...children);

const STEPS = [
  { title: "Game", answer: () => state.game ? state.game.base.name : "Choose the folder", done: () => !!state.game },
  { title: "Mods", answer: () => picked().length ? count(picked().length, "mod") + " ticked" : "Choose two or more", done: () => picked().length > 1 },
  { title: "Order", answer: () => state.step === 2 ? "Choose who wins" : picked().length > 1 ? picked()[0].name + " wins" : "Choose who wins", done: () => picked().length > 1 },
  { title: "Merge", answer: () => state.run ? "Merging" : state.result ? "Done" : "Name it and start", done: () => !!state.result },
];
function rail() {
  const open = STEPS.findIndex((s) => !s.done());
  $("rail").replaceChildren(...STEPS.map((step, i) => el("li", {}, (() => {
    const node = el("button", { type: "button", disabled: !!state.run || !!state.busy || i > (open < 0 ? 3 : open), onclick: () => go(i) }, step.title, el("span", {}, step.answer()));
    if (i === state.step) node.setAttribute("aria-current", "step");
    return node;
  })())));
}

function gameScreen() {
  const { game } = state, old = game?.version && parseFloat(game.version) < 1.09;
  const choose = () => attempt("Reading the folder…", async () => useGame(await pick("game")));
  const again = !game && last;
  return [
    el("h2", {}, "Where is your game?"),
    el("p.lead", {}, "Pick the folder of your own game dump, usually named CUSA followed by five digits. Every mod is compared with these original files. They are only read, never changed."),
    el("div.body", {},
      game && el("div.card", {}, icon("check"), el("div", {}, el("b", {}, game.base.name), el("small", {}, [game.version ? `Version ${game.version}` : "Game files found", game.update && `with the update in ${game.update.name}`].filter(Boolean).join(", "))), el("div.end", {}, button("Change", choose))),
      old && el("p.bad.soft", {}, icon("warning"), el("span", {}, `This is version ${game.version}, and mods are made for 1.09. If the 1.09 update is in a folder of its own, add it. `)),
      old && el("p.note", {}, button("Add the update's folder", () => attempt("Reading the folder…", async () => useUpdate(await pick("update"))))),
      problem()),
    actions(again && button(state.busy || "Use last time's folders", () => attempt("Reading the folders…", useLast), { go: true }),
      game ? button("Next", () => go(1), { go: true }) : button(again ? "Choose the game folder" : state.busy || "Choose the game folder", choose, { go: !again }), !game && el("span.hint", {}, "You can also drop the folder here.")),
  ];
}

function modsScreen() {
  const add = () => attempt("Looking for mods…", async () => addMods(await pick("mods", "readwrite")));
  const ticked = picked().length;
  return [
    el("h2", {}, "Which mods do you want to merge?"),
    el("p.lead", {}, state.mods.length ? "Tick two or more. The mods themselves are not changed." : "Pick the folder your mods are in, or one mod at a time. The mods themselves are not changed."),
    el("div.body", {},
      state.mods.length > 0 && el("ul.mods", {}, ...state.mods.map((mod) => el("li.card", {},
        el("label", {}, el("input", { type: "checkbox", checked: mod.on, onchange: (e) => { mod.on = e.target.checked; state.result = null; refresh(); } }), el("span", {}, el("span.name", {}, mod.name), el("small", {}, count(mod.keys.size, "file")))),
        el("div.end", {}, el("button.icon", { type: "button", ariaLabel: `Remove ${mod.name} from the list`, title: "Remove from the list", onclick: () => { state.mods = state.mods.filter((m) => m !== mod); state.result = null; draw(); } }, icon("remove")))))),
      problem()),
    state.mods.length ? actions(button("Back", () => go(0)), button("Next", () => go(2), { go: true, disabled: ticked < 2 }), button(state.busy || "Add more mods", add), el("span.hint", { id: "need" }, ticked < 2 ? "Tick at least two mods." : ""))
      : actions(button("Back", () => go(0)), button(state.busy || "Choose the mods folder", add, { go: true }), el("span.hint", {}, "You can also drop folders here.")),
  ];
}
/** Ticks change the rail and the buttons only: the list keeps its place and its focus. */
function refresh() {
  rail();
  const ticked = picked().length;
  document.querySelector(".actions .go").disabled = ticked < 2;
  $("need").textContent = ticked < 2 ? "Tick at least two mods." : "";
}

function orderScreen() {
  const both = shared();
  const order = el("ol.order", {});
  const move = (mod, by) => {
    const mods = picked(), from = mods.indexOf(mod), to = from + by;
    if (to < 0 || to >= mods.length) return;
    mods.splice(to, 0, ...mods.splice(from, 1));
    state.mods = [...mods, ...state.mods.filter((m) => !m.on)];
    state.result = null;
    fill();
    rail();
    say(`${mod.name} is now number ${to + 1} of ${mods.length}.`);
  };
  const fill = () => order.replaceChildren(...picked().map((mod, i, all) => {
    const arrow = (by, label, name) => el("button.icon", { type: "button", ariaLabel: `Move ${mod.name} ${label}`, title: `Move ${label}`, disabled: by < 0 ? i === 0 : i === all.length - 1, onclick: () => {
      move(mod, by);
      const row = order.children[picked().indexOf(mod)], next = [...row.querySelectorAll("button")];
      (next[by < 0 ? 0 : 1].disabled ? next[by < 0 ? 1 : 0] : next[by < 0 ? 0 : 1]).focus();
    } }, icon(name));
    const row = el("li.card", {}, icon("dots"), el("span.n", {}, String(i + 1)), el("div", {}, el("b", {}, mod.name), el("small", {}, count(mod.keys.size, "file"))),
      el("div.end", {}, el("span.wins", {}, "wins a clash"), arrow(-1, "up", "up"), arrow(1, "down", "down")));
    row.onpointerdown = (e) => { if (e.button === 0 && !e.target.closest("button")) drag(e, row, mod); };
    return row;
  }));
  const drag = (start, row, mod) => {
    start.preventDefault();
    let from = start.clientY;
    row.classList.add("held");
    const onmove = (e) => {
      for (;;) { // a quick move passes several mods at once
        const next = e.clientY > from ? row.nextElementSibling : row.previousElementSibling;
        if (!next) break;
        const box = next.getBoundingClientRect(), down = next === row.nextElementSibling, middle = box.top + box.height / 2;
        if (down ? e.clientY <= middle : e.clientY >= middle) break;
        const before = row.offsetTop;
        down ? next.after(row) : next.before(row);
        from += row.offsetTop - before;
        [...order.children].forEach((r, i) => (r.querySelector(".n").textContent = i + 1));
      }
      row.style.transform = `translateY(${e.clientY - from}px)`;
    };
    const drop = () => {
      removeEventListener("pointermove", onmove);
      removeEventListener("pointerup", drop);
      removeEventListener("pointercancel", drop);
      const names = [...order.children].map((r) => r.querySelector("b").textContent);
      if (picked().some((m, i) => m.name !== names[i])) state.result = null;
      state.mods = [...names.map((n) => state.mods.find((m) => m.name === n)), ...state.mods.filter((m) => !m.on)];
      fill();
      rail();
      say(`${mod.name} is now number ${names.indexOf(mod.name) + 1} of ${names.length}.`);
    };
    addEventListener("pointermove", onmove);
    addEventListener("pointerup", drop);
    addEventListener("pointercancel", drop);
  };
  fill();
  return [
    el("h2", {}, "Which mod should win?"),
    el("p.lead", {}, "When mods change the same thing, number 1 wins, then number 2, and so on. Everything else from all of them is kept."),
    el("div.body", {}, order, el("p.note", {}, both ? `${count(both, "file")} ${both === 1 ? "is" : "are"} in more than one of these mods and will be combined.` : "No file is in more than one of these mods, so nothing can clash.")),
    actions(button("Back", () => go(1)), button("Next", () => go(3), { go: true }), el("span.hint", {}, "Drag a mod, or use its arrows.")),
  ];
}

function mergeScreen() {
  if (state.run) return runScreen();
  if (state.result) return resultScreen();
  if (!state.named) state.name = picked().slice(0, 2).map((m) => m.name.replace(/\s*v?\d+(\.\d+)*$/i, "")).join(" + ").slice(0, 60).replace(/[\s.+]+$/, "");
  const start = button(`Merge ${count(picked().length, "mod")}`, () => { const bad = nameProblem(state.name.trim()); if (bad || !state.target) { state.error = bad || "Choose where to save the new mod."; return draw(); } return attempt("Starting…", mergeNow); }, { go: true });
  const change = () => attempt("Opening…", async () => { state.target = await pick("save", "readwrite"); });
  return [
    el("h2", {}, "Name your new mod"),
    el("p.lead", {}, `${picked().map((m) => m.name).join(", ")}, with ${picked()[0].name} winning. The new mod is a folder of its own.`),
    el("div.body", {},
      el("label.field", {}, el("span", {}, "Name"), el("input", { type: "text", value: state.name, maxLength: 60, spellcheck: false, autocomplete: "off", oninput: (e) => { state.name = e.target.value; state.named = true; }, onkeydown: (e) => { if (e.key === "Enter") start.click(); } })),
      el("div.field", {}, el("span", {}, "Saved in"), el("div.row", {}, state.target && el("span.where", {}, state.target.name), button(state.target ? "Change" : "Choose a folder", change))),
      problem()),
    actions(button("Back", () => go(2)), start, el("span.hint", {}, "The browser may ask if it may save there.")),
  ];
}
function runScreen() {
  return [
    el("h2", {}, "Merging"),
    el("p.lead", {}, "Big mods take a few minutes. Keep this page open until it is done."),
    el("div.body", {}, el("progress", { id: "bar", ariaLabel: "Merge progress" }), el("div.now", {}, el("span", { id: "doing" }, "Reading the mods"), el("span", { id: "far" }))),
    actions(el("button.b", { type: "button", onclick: (e) => { state.run.halt(STOPPED); e.target.disabled = true; e.target.textContent = "Stopping…"; $("panel").focus({ preventScroll: true }); } }, "Stop")),
  ];
}
function progress() {
  const { run } = state;
  if (!run || !$("bar")) return;
  if (!run.of) return; // the bar runs without a value until the merger has read the mods
  $("bar").max = run.of;
  $("bar").value = run.at;
  $("doing").textContent = run.file ? kindOf(run.file) : "Comparing the icons";
  $("far").textContent = `${run.at.toLocaleString("en")} of ${run.of.toLocaleString("en")} files`;
}
/** A text with its file names and paths in the fixed-width type, where 0 and o differ. */
const typed = (text) => text.split(/(\S*(?:[\\/_]|\.[a-z])[^\s,]*)/i).map((part, i) => i % 2 ? el("code", {}, part) : part);
function group(title, side, items) {
  return el("details", {}, el("summary", {}, icon("down"), title, el("span", {}, side)), el("ul", {}, ...items.slice(0, 300).map((item) =>
    el("li", {}, typed(item.what || item.file), ...(item.winner ? [": ", el("em", {}, item.winner), " won"] : []), el("small", {}, item.what ? el("code", {}, item.file) : item.sides))),
    items.length > 300 && el("li", {}, `${items.length - 300} more are in the full log.`)));
}
function resultScreen() {
  const r = state.result;
  const save = () => { const a = el("a", { href: URL.createObjectURL(new Blob([r.log], { type: "text/plain" })), download: `${r.name} merge log.txt` }); a.click(); setTimeout(() => URL.revokeObjectURL(a.href), 1000); };
  return [
    el("h2", {}, `${r.name} is ready`),
    el("p.lead", {}, `It is in ${r.target}, with ${count(r.files, "file")}. Turn it on in your launcher and turn off ${r.order.length === 2 ? "the two mods" : `the ${r.order.length} mods`} it was made from.`),
    el("div.body", {},
      ...r.broken.map((text) => el("p.bad", { role: "alert" }, icon("warning"), el("span", {}, text))),
      r.clips > 0 && el("p.bad.soft", {}, icon("warning"), el("span", {}, `Play this mod in Nightwatch Co-op. It has ${r.clips.toLocaleString("en")} player animations, and the game itself has room for 8,192. Anywhere else some attacks freeze or play the wrong swing.`)),
      r.whole.length > 0 && el("h3.warn", {}, icon("warning"), `${count(r.whole.length, "file")} could not be combined`),
      r.whole.length > 0 && group("Taken whole from one mod", String(r.whole.length), r.whole),
      (r.clashes > 0 || !r.whole.length) && el("h3", {}, r.clashes ? `${count(r.clashes, "clash", "clashes")} where mods changed the same thing` : "No clashes: every change of every mod is in it"),
      ...r.groups.map(([kind, items]) => {
        const wins = new Map();
        for (const i of items) if (i.winner) wins.set(i.winner, (wins.get(i.winner) ?? 0) + 1);
        const top = [...wins].sort((a, b) => b[1] - a[1]);
        const all = top.length === 1 && top[0][1] === items.length;
        return group(kind, all ? `${items.length}, ${top[0][0]} won` : `${items.length}${top.length ? ": " : ""}${top.map(([n, won]) => `${n} won ${won}`).join(", ")}`, items);
      })),
    actions(button("Save the full log", save), button("Merge other mods", () => { state.result = null; state.named = false; go(1); })),
  ];
}

const SCREENS = [gameScreen, modsScreen, orderScreen, mergeScreen];
function draw(moved) {
  const held = document.activeElement;
  rail();
  $("panel").replaceChildren(...SCREENS[state.step]().flat().filter(Boolean));
  if (state.run) progress();
  if (moved === true) scrollTo(0, 0);
  if (moved === true || held && !held.isConnected) $("panel").focus({ preventScroll: true }); // the keyboard goes on from here
}

// --- start -------------------------------------------------------------------------------------------------------------
addEventListener("dragover", (e) => { if (e.dataTransfer.types.includes("Files")) { e.preventDefault(); $("panel").classList.add("drop"); } });
addEventListener("dragleave", (e) => { if (!e.relatedTarget) $("panel").classList.remove("drop"); });
addEventListener("drop", (e) => {
  e.preventDefault();
  $("panel").classList.remove("drop");
  if (state.run || state.busy || state.step > 1) return;
  const handles = [...e.dataTransfer.items].filter((i) => i.kind === "file").map((i) => i.getAsFileSystemHandle());
  attempt("Reading the folder…", async () => {
    const folders = (await Promise.all(handles)).filter((h) => h?.kind === "directory");
    if (!folders.length) throw new Error("Drop folders, not files. Unpack a mod's zip first.");
    if (state.step === 0) return useGame(folders[0]);
    let first = null; // one that cannot be added does not keep out the others
    for (const folder of folders) await addMods(folder).catch((error) => (first ??= error));
    if (first) throw first;
  });
});
addEventListener("beforeunload", (e) => { if (state.run) e.preventDefault(); });

if ("showDirectoryPicker" in window) {
  draw();
  stored("readonly", (store) => store.get("folders")).then((found) => { if (found && !last) { last = found; if (!state.busy) draw(); } }).catch(() => {});
  setTimeout(() => (spare ??= engine()), 300);
} else {
  rail();
  $("panel").append(el("h2", {}, "Open this page in Edge or Chrome"), el("p.lead", {}, "This browser cannot save folders for a web page, so it cannot write the merged mod. Edge comes with Windows: right-click the file, choose Open with, then Microsoft Edge."));
}
