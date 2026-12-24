// The merger's Python in a worker. Messages in: {merge: {...}}, {saved: bytes}. Out: {ready}, {step}, {crash}.
let py, waiting = 0, wake = null;
const LIMIT = 192 << 20; // bytes handed to the page and not yet saved before the merge waits

async function boot({ parts, sources, driver }) {
  // Pyodide asks for its files by address: they are in the page.
  const real = self.fetch.bind(self);
  self.fetch = (what, options) => {
    const name = String(what.url || what).split("/").pop();
    return parts[name] ? Promise.resolve(new Response(parts[name].bytes, { headers: { "Content-Type": parts[name].type } })) : real(what, options);
  };
  const address = (name) => URL.createObjectURL(new Blob([parts[name].bytes], { type: parts[name].type }));
  const { loadPyodide } = await import(address("pyodide.mjs"));
  const { default: createPyodideModule } = await import(address("pyodide.asm.mjs"));
  py = await loadPyodide({ indexURL: "https://page.invalid/", createPyodideModule, stdLibURL: "https://page.invalid/python_stdlib.zip",
    lockFileContents: new TextDecoder().decode(parts["pyodide-lock.json"].bytes), packageBaseUrl: "https://page.invalid/" });
  for (const [path, text] of Object.entries(sources)) {
    py.FS.mkdirTree(path.slice(0, path.lastIndexOf("/")));
    py.FS.writeFile(path, text);
  }
  py.runPython(driver);
  postMessage({ ready: true });
}

function mount(at, files) {
  py.FS.mkdirTree(at);
  py.FS.mount(py.FS.filesystems.WORKERFS, { blobs: files.map(([name, data]) => ({ name, data })) }, at);
}

async function merge({ game, update, mods, name }) {
  mount("/game", game);
  if (update) mount("/game-update", update);
  const source = new Map();
  for (const mod of mods) {
    mount("/mods/" + mod.name, mod.files);
    for (const [path, file] of mod.files) source.set("/mods/" + mod.name + "/" + path, file);
  }
  py.globals.get("start")(py.toPy(mods.map((m) => m.name)), name);
  const step = py.globals.get("step");
  for (;;) {
    const state = JSON.parse(step());
    const files = state.files.map(([path, target]) => {
      const bytes = py.FS.readFile(path);
      py.FS.unlink(path);
      return [target, bytes.buffer];
    });
    const copies = state.copies.map(([path, target]) => [target, source.get(path)]);
    const size = [...files.map((f) => f[1].byteLength), ...copies.map((c) => c[1].size)].reduce((a, b) => a + b, 0);
    waiting += size;
    postMessage({ step: { ...state, files, copies, size } }, files.map((f) => f[1]));
    if (state.done || state.error) return;
    // Let messages in, and wait while the disk is behind.
    while (waiting > LIMIT) await new Promise((r) => (wake = r));
    await 0;
  }
}

self.onmessage = async ({ data }) => {
  try {
    if (data.boot) await boot(data.boot);
    else if (data.merge) await merge(data.merge);
    else if ("saved" in data) { waiting -= data.saved; wake?.(); }
  } catch (error) {
    postMessage({ crash: String(error?.message || error).slice(-600), name: error instanceof DOMException ? error.name : "" });
  }
};
