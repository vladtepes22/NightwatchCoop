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

const listings = new WeakMap();
/** {name in lower case: handle} of a folder, read once. */
async function list(folder) {
  if (!listings.has(folder)) {
    const found = new Map();
    for await (const [name, handle] of folder.entries()) found.set(name.toLowerCase(), handle);
    listings.set(folder, found);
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
  if (!await root.getDirectoryHandle("DVDROOT_PS4").catch(() => null)) return (path) => child(root, path, "file");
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
/** Where a mod's game files start, as merger.py's content_root finds it: {folder, prefix} or null. */
async function contentRoot(folder) {
  for (const wrapper of ["", "app0", ...SERIALS]) {
    const base = wrapper ? await child(folder, wrapper, "directory") : folder;
    if (base && await child(base, "dvdroot_ps4", "directory")) return { folder: base, prefix: "" };
  }
  const entries = [...await list(folder)].filter(([name]) => !name.startsWith("."));
  const folders = entries.filter(([, h]) => h.kind === "directory");
  if (folders.length && folders.every(([name]) => GAME_FOLDERS.has(name))) return { folder, prefix: "dvdroot_ps4/" };
  if (folders.length === 1 && entries.every(([name, h]) => h.kind === "directory" || LOOSE.test(name))) return contentRoot(folders[0][1]);
  return null;
}
/** Every file under a folder: [[path, handle]]. */
async function walk(folder, at = "") {
  const parts = await Promise.all([...await list(folder)].map(([, h]) => h.kind === "file" ? [[at + h.name, h]] : walk(h, at + h.name + "/")));
  return parts.flat();
}
/** The game files of a mod, lower case under dvdroot_ps4. */
async function gameFiles(folder) {
  const root = await contentRoot(folder);
  if (!root) return null;
  const keys = new Set();
  for (const [path] of await walk(root.folder)) {
    const full = (root.prefix + path).toLowerCase();
    if (full.startsWith("dvdroot_ps4/")) keys.add(full.slice(12));
  }
  return keys.size ? keys : null;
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
    const inside = [...await list(folder)].filter(([, h]) => h.kind === "directory").map(([name]) => name);
    const named = SERIALS.map((s) => s.toLowerCase()).find((s) => inside.includes(s));
    base = named && await child(folder, named);
    if (!base || !await child(base, "dvdroot_ps4", "directory")) {
      if (folder.name.toLowerCase() === "dvdroot_ps4") throw new Error("That is the dvdroot_ps4 folder itself. Pick the folder it is in.");
      throw new Error(`No game files in "${folder.name}". Pick the folder that has dvdroot_ps4 inside.`);
    }
    for (const name of [named + "-update", named + "-patch"]) {
      const beside = await child(folder, name, "directory");
      if (beside && await child(beside, "eboot.bin", "file") && await child(beside, "dvdroot_ps4", "directory")) { update = beside; break; }
    }
  }
  if (!await child(base, "dvdroot_ps4/param/gameparam/gameparam.parambnd.dcx", "file"))
    throw new Error(`"${base.name}" has a dvdroot_ps4 folder, but its game files are missing or still packed.`);
  state.game = { base, update, version: await version(update ?? base) };
}
async function useUpdate(folder) {
  if (!await child(folder, "dvdroot_ps4", "directory")) throw new Error(`No game files in "${folder.name}". Pick the update's folder that has dvdroot_ps4 inside.`);
  state.game = { ...state.game, update: folder, version: await version(folder) };
}
async function addMods(folder) {
  const found = [];
  const own = await gameFiles(folder);
  if (own) found.push({ handle: folder, keys: own });
  else {
    const inside = [...await list(folder)].filter(([name, h]) => h.kind === "directory" && !name.startsWith(".") && !name.endsWith(".tmp"));
    for (const [, handle] of inside) {
      const keys = await gameFiles(handle);
      if (keys) found.push({ handle, keys });
    }
    if (found.length) state.target ??= folder;
  }
  if (!found.length) throw new Error(`No mods in "${folder.name}". A mod is a folder with dvdroot_ps4 inside, or with folders like chr, param or parts.`);
  const fresh = [];
  for (const mod of found) {
    if (state.mods.some((m) => m.handle.name.toLowerCase() === mod.handle.name.toLowerCase())) continue;
    fresh.push({ ...mod, name: mod.handle.name, on: !!own });
  }
  if (!fresh.length) throw new Error(own ? `"${folder.name}" is already in the list.` : `Every mod in "${folder.name}" is already in the list.`);
  state.mods.push(...fresh);
}
/** How many files more than one ticked mod ships. */
function shared() {
  const seen = new Map();
  for (const mod of picked()) for (const key of mod.keys) seen.set(key, (seen.get(key) ?? 0) + 1);
  return [...seen.values()].filter((n) => n > 1).length;
}
function nameProblem(name) {
  if (!name) return "Type a name for the new mod.";
  if (/[<>:"/\\|?*\x00-\x1f]/.test(name) || /^\.|\.$|\.tmp$/i.test(name) || /^(con|prn|aux|nul|com\d|lpt\d)(\.|$)/i.test(name)) return "That cannot be a folder name.";
  if (name.length > 60) return "That name is too long.";
  return "";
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
  state.busy = "";
  draw();
}
const plain = (error) => ({
  NotAllowedError: "The browser was not allowed to use that folder. Try again and choose Allow, or Save changes, when it asks.",
  SecurityError: "The browser does not open that folder. Move your files out of system folders such as Program Files.",
  NotFoundError: "A file or folder is gone. It may have been moved or renamed. Pick it again.",
  QuotaExceededError: "The disk is full. Free some space and merge again.",
  NotReadableError: "A file could not be read. Close the game and other programs that use it, then try again.",
}[error?.name] ?? error?.message ?? String(error));
const pick = (id, mode = "read") => showDirectoryPicker({ id, mode });

// --- the merge ---------------------------------------------------------------------------------------------------------
const packed = (id) => fetch("data:application/octet-stream;base64," + $(id).textContent.trim()).then((r) => r.body.pipeThrough(new DecompressionStream("gzip"))).then((s) => new Response(s).arrayBuffer());
let spare = null;
/** A worker with the merger loaded; one is kept warm. */
function engine() {
  const worker = new Worker(URL.createObjectURL(new Blob([$("worker").textContent], { type: "text/javascript" })), { type: "module" });
  const ready = (async () => {
    const parts = {};
    for (const node of document.querySelectorAll("script[data-part]")) parts[node.dataset.part] = { type: node.dataset.type, bytes: await packed(node.id) };
    const up = new Promise((done, fail) => {
      worker.onmessage = ({ data }) => data.ready ? done() : fail(new Error(data.crash));
      worker.onerror = (e) => fail(new Error(e.message || "The merger could not start in this browser."));
    });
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
    return handle && ["dvdroot_ps4/" + key, await handle.getFile()];
  }));
  return files.filter(Boolean);
}

const UNFINISHED = "UNFINISHED MERGE - delete this folder.txt";
async function mergeNow() {
  const name = state.name.trim(), order = picked(), target = state.target;
  // Asked first, while the click still counts for the browser.
  if ((await target.requestPermission?.({ mode: "readwrite" }) ?? "granted") !== "granted") throw new DOMException("", "NotAllowedError");
  listings.delete(target);
  if ((await list(target)).has(name.toLowerCase())) throw new Error(`"${target.name}" already has a folder named "${name}". Type another name.`);
  const run = state.run = { at: 0, of: 0, file: "", lines: [], stopped: false, started: performance.now() };
  state.step = 3;
  draw();
  const { worker, ready } = spare ?? engine();
  spare = null;
  let made = null;
  try {
    await ready;
    const files = (mod) => walk(mod.handle).then((all) => Promise.all(all.map(async ([path, h]) => [path, await h.getFile()])));
    const update = state.game.update && [...await gameFor(state.game.update, order), ["eboot.bin", new Blob([])]];
    // The merger lets the last mod win; the page's number 1 is that one.
    const mods = await Promise.all([...order].reverse().map(async (mod) => ({ name: mod.name, files: await files(mod) })));
    const game = await gameFor(state.game.base, order);
    if (run.stopped) return;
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
    const save = async (path, data) => {
      const cut = path.lastIndexOf("/");
      const file = await (await folder(path.slice(0, Math.max(cut, 0)))).getFileHandle(path.slice(cut + 1), { create: true });
      const stream = await file.createWritable();
      await stream.write(data);
      await stream.close();
    };
    await save(UNFINISHED, "This merge did not finish. Delete this folder and merge again.\r\n");
    await new Promise((done, fail) => {
      let open = 0, last = false;
      run.stop = () => fail(new DOMException("", "AbortError"));
      worker.onerror = (e) => fail(new Error(e.message));
      worker.onmessage = async ({ data }) => {
        if (data.crash) return fail(new Error(data.crash));
        const { step } = data;
        open++;
        run.lines.push(...step.lines);
        if (step.error) return fail(new Error(step.error));
        if (step.of) [run.at, run.of] = [step.at, step.of];
        run.file = [...step.files, ...step.copies].at(-1)?.[0].replace("dvdroot_ps4/", "") ?? run.file;
        last ||= step.done;
        progress();
        try {
          await Promise.all([...step.files, ...step.copies].map(([path, bytes]) => save(path, bytes)));
        } catch (error) { return fail(error); }
        worker.postMessage({ saved: step.size });
        if (!--open && last) done();
      };
      worker.postMessage({ merge: { game, update, mods, name } });
    });
    await out.removeEntry(UNFINISHED);
    made = null;
    state.result = results(run, order, name, target);
    say(`${name} is ready.`);
  } finally {
    worker.terminate();
    if (made) await target.removeEntry(name, { recursive: true }).catch(() => {});
    listings.delete(target);
    state.run = null;
    spare = engine();
  }
}

/** The log as the result page shows it. */
function results(run, order, name, target) {
  const groups = new Map(), whole = [];
  for (const line of run.lines) {
    const clash = line.match(/^CONFLICT (\S+) (.*?): (.*) -> (.*) wins$/) ?? line.match(/^CONFLICT (\S+)()(.*)$/);
    if (clash) {
      const kind = kindOf(clash[1]);
      if (!groups.has(kind)) groups.set(kind, []);
      groups.get(kind).push({ file: clash[1], what: clash[2], sides: clash[3], winner: order.find((m) => (clash[4] ?? "").includes(m.name))?.name ?? "" });
    } else if (line.startsWith("NOT MERGED ")) {
      const [, file, rest] = line.match(/^NOT MERGED (.*?): (.*)$/) ?? [, line.slice(11), ""];
      whole.push({ file, what: "", sides: rest, winner: rest.match(/-> (.*?) wins/)?.[1] ?? "" });
    }
  }
  const files = Number(run.lines.at(-1)?.match(/^DONE (\d+)/)?.[1] ?? run.of);
  const sorted = [...groups].sort((a, b) => b[1].length - a[1].length);
  return { name, target: target.name, files, groups: sorted, clashes: sorted.reduce((n, g) => n + g[1].length, 0), whole, order: order.map((m) => m.name),
    seconds: Math.round((performance.now() - run.started) / 1000), log: run.lines.join("\r\n") + "\r\n" };
}

// --- the screens -------------------------------------------------------------------------------------------------------
const button = (label, onclick, more = {}) => el("button.b" + (more.go ? ".go" : ""), { type: "button", onclick, disabled: !!(more.disabled || state.busy) }, label);
const go = (step) => { state.step = step; state.error = ""; draw(true); };
const problem = () => state.error && el("p.bad", { role: "alert" }, icon("warning"), el("span", {}, state.error));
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
    const node = el("button", { type: "button", disabled: !!state.run || !!state.busy || i > (open < 0 ? 3 : open), onclick: () => { if (i < 3) state.result = null; go(i); } }, step.title, el("span", {}, step.answer()));
    if (i === state.step) node.setAttribute("aria-current", "step");
    return node;
  })())));
}

function gameScreen() {
  const { game } = state, old = game?.version && parseFloat(game.version) < 1.09;
  const choose = () => attempt("Reading the folder…", async () => useGame(await pick("game")));
  return [
    el("h2", {}, "Where is your game?"),
    el("p.lead", {}, "Pick the folder of your own game dump, usually named CUSA followed by five digits. Every mod is compared with these original files. They are only read, never changed."),
    el("div.body", {},
      game && el("div.card", {}, icon("check"), el("div", {}, el("b", {}, game.base.name), el("small", {}, [game.version ? `Version ${game.version}` : "Game files found", game.update && `with the update in ${game.update.name}`].filter(Boolean).join(", "))), el("div.end", {}, button("Change", choose))),
      old && el("p.bad.soft", {}, icon("warning"), el("span", {}, `This is version ${game.version}, and mods are made for 1.09. If the 1.09 update is in a folder of its own, add it. `)),
      old && el("p.note", {}, button("Add the update's folder", () => attempt("Reading the folder…", async () => useUpdate(await pick("update"))))),
      problem()),
    actions(game ? button("Next", () => go(1), { go: true }) : button(state.busy || "Choose the game folder", choose, { go: true }), !game && el("span.hint", {}, "You can also drop the folder here.")),
  ];
}

function modsScreen() {
  const add = () => attempt("Looking for mods…", async () => addMods(await pick("mods")));
  const ticked = picked().length;
  return [
    el("h2", {}, "Which mods do you want to merge?"),
    el("p.lead", {}, state.mods.length ? "Tick two or more. The mods themselves are not changed." : "Pick the folder your mods are in, or one mod at a time. The mods themselves are not changed."),
    el("div.body", {},
      state.mods.length > 0 && el("ul.mods", {}, ...state.mods.map((mod) => el("li.card", {},
        el("label", {}, el("input", { type: "checkbox", checked: mod.on, onchange: (e) => { mod.on = e.target.checked; refresh(); } }), el("span", {}, el("span.name", {}, mod.name), el("small", {}, count(mod.keys.size, "file")))),
        el("div.end", {}, el("button.icon", { type: "button", ariaLabel: `Remove ${mod.name} from the list`, title: "Remove from the list", onclick: () => { state.mods = state.mods.filter((m) => m !== mod); draw(); } }, icon("remove")))))),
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
      const next = e.clientY > from ? row.nextElementSibling : row.previousElementSibling;
      if (next) {
        const box = next.getBoundingClientRect(), down = next === row.nextElementSibling;
        if (down ? e.clientY > box.top + box.height / 2 : e.clientY < box.top + box.height / 2) {
          const before = row.offsetTop;
          down ? next.after(row) : next.before(row);
          from += row.offsetTop - before;
          [...order.children].forEach((r, i) => (r.querySelector(".n").textContent = i + 1));
        }
      }
      row.style.transform = `translateY(${e.clientY - from}px)`;
    };
    const drop = () => {
      removeEventListener("pointermove", onmove);
      removeEventListener("pointerup", drop);
      removeEventListener("pointercancel", drop);
      const names = [...order.children].map((r) => r.querySelector("b").textContent);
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
  if (!state.named) state.name = picked().slice(0, 2).map((m) => m.name.replace(/\s*v?\d+(\.\d+)*$/i, "")).join(" + ").slice(0, 60);
  const start = button(`Merge ${count(picked().length, "mod")}`, () => { const bad = nameProblem(state.name.trim()); if (bad || !state.target) { state.error = bad || "Choose where to save the new mod."; return draw(); } return attempt("Starting…", mergeNow); }, { go: true });
  const change = () => attempt("Opening…", async () => { state.target = await pick("save", "readwrite"); });
  return [
    el("h2", {}, "Name your new mod"),
    el("p.lead", {}, `${picked().map((m) => m.name).join(", ")}, with ${picked()[0].name} winning. The new mod is a folder of its own.`),
    el("div.body", {},
      el("label.field", {}, el("span", {}, "Name"), el("input", { type: "text", value: state.name, maxLength: 60, spellcheck: false, autocomplete: "off", oninput: (e) => { state.name = e.target.value; state.named = true; }, onkeydown: (e) => { if (e.key === "Enter") start.click(); } })),
      el("div.field", {}, el("span", {}, "Saved in"), el("div.row", {}, state.target && el("span.where", {}, state.target.name), button(state.target ? "Change" : "Choose a folder", change))),
      problem()),
    actions(button("Back", () => go(2)), start, el("span.hint", {}, "The browser will ask if it may save there.")),
  ];
}
function runScreen() {
  return [
    el("h2", {}, "Merging"),
    el("p.lead", {}, "Big mods take a few minutes. Keep this page open until it is done."),
    el("div.body", {}, el("progress", { id: "bar", ariaLabel: "Merge progress" }), el("div.now", {}, el("span", { id: "doing" }, "Reading the mods"), el("span", { id: "far" }))),
    actions(el("button.b", { type: "button", onclick: () => { state.run.stopped = true; state.run.stop?.(); } }, "Stop")),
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
function group(title, side, items) {
  return el("details", {}, el("summary", {}, icon("down"), title, el("span", {}, side)), el("ul", {}, ...items.slice(0, 300).map((item) =>
    el("li", {}, item.what || item.file, item.winner && [": ", el("em", {}, item.winner), " won"], el("small", {}, item.what ? item.file : item.sides))),
    items.length > 300 && el("li", {}, `${items.length - 300} more are in the full log.`)));
}
function resultScreen() {
  const r = state.result;
  const save = () => { const a = el("a", { href: URL.createObjectURL(new Blob([r.log], { type: "text/plain" })), download: `${r.name} merge log.txt` }); a.click(); setTimeout(() => URL.revokeObjectURL(a.href), 1000); };
  return [
    el("h2", {}, `${r.name} is ready`),
    el("p.lead", {}, `It is in ${r.target}, with ${count(r.files, "file")}. Turn it on in your launcher and turn off ${r.order.length === 2 ? "the two mods" : `the ${r.order.length} mods`} it was made from.`),
    el("div.body", {},
      el("h3", {}, r.clashes ? `${count(r.clashes, "clash", "clashes")} where mods changed the same thing` : "No clashes: every change of every mod is in it"),
      ...r.groups.map(([kind, items]) => {
        const wins = new Map();
        for (const i of items) if (i.winner) wins.set(i.winner, (wins.get(i.winner) ?? 0) + 1);
        const top = [...wins].sort((a, b) => b[1] - a[1]);
        return group(kind, `${items.length}` + (top.length === 1 ? `, ${top[0][0]} won` : ""), items);
      }),
      r.whole.length > 0 && el("h3", {}, `${count(r.whole.length, "file")} could not be combined`),
      r.whole.length > 0 && group("Taken whole from one mod", String(r.whole.length), r.whole)),
    actions(button("Save the full log", save), button("Merge other mods", () => { state.result = null; state.named = false; go(1); })),
  ];
}

const SCREENS = [gameScreen, modsScreen, orderScreen, mergeScreen];
function draw(moved) {
  rail();
  $("panel").replaceChildren(...SCREENS[state.step]().flat().filter(Boolean));
  if (state.run) progress();
  if (moved === true) { scrollTo(0, 0); $("panel").focus({ preventScroll: true }); }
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
    for (const folder of folders) await addMods(folder);
  });
});
addEventListener("beforeunload", (e) => { if (state.run) e.preventDefault(); });

if ("showDirectoryPicker" in window) {
  draw();
  setTimeout(() => (spare ??= engine()), 300);
} else {
  rail();
  $("panel").append(el("h2", {}, "Open this page in Edge or Chrome"), el("p.lead", {}, "This browser cannot save folders for a web page, so it cannot write the merged mod. Edge comes with Windows: right-click the file, choose Open with, then Microsoft Edge."));
}
