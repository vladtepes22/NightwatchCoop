"""Runs the merger inside the web page's worker (Pyodide). The page mounts the game at /game and the mods at /mods; the
merger writes to memory under /out, and after each file the worker takes what is there and hands it to the page, which
saves it. So only one file at a time is in memory, and a file one mod ships goes from disk to disk without coming here.

A worker has one thread and cannot start processes: the merger's pools are replaced by one that runs a job when its
result is asked for, which keeps the merge in step with the saving."""
import concurrent.futures
import json
import os
import sys
import types


class Later:
    def __init__(self, function, args):
        self.function, self.args = function, args

    def result(self):
        return self.function(*self.args)


class OneByOne:
    def __init__(self, *args, **kwargs):
        pass

    def __enter__(self):
        return self

    def __exit__(self, *error):
        pass

    def submit(self, function, *args):
        return Later(function, args)

    def map(self, function, *items):
        return map(function, *items)

    def shutdown(self, **options):
        pass


try:
    import concurrent.futures.process  # noqa: F401
except ImportError:  # no processes in a browser: the name is all the merger needs
    process = types.ModuleType("concurrent.futures.process")
    process.BrokenProcessPool = type("BrokenProcessPool", (concurrent.futures.BrokenExecutor,), {})
    sys.modules[process.__name__] = concurrent.futures.process = process
concurrent.futures.ThreadPoolExecutor = OneByOne
sys.path.insert(0, "/tool/merger/source")
import merger  # noqa: E402

merger.WORKERS = 1
OUT, LOG = "/out/", "/merge.log"
_copies, _lines = [], []


def _copy(source, target):
    _copies.append((source, _saved_as(target)))


def _saved_as(path):
    for root in (OUT + ".tmp/", OUT + "/"):
        if path.startswith(root):
            return path[len(root):]
    raise ValueError(path)


merger.shutil.copyfile = _copy


class Output:
    """The merger's stdout: whole lines for the page."""

    def write(self, text):
        if text.strip():
            _lines.append(text.rstrip("\n"))

    def flush(self):
        pass


def _take():
    """What the worker gets after a step: log lines, copies and the files written, as JSON."""
    written = []
    for root in (OUT + ".tmp", OUT):
        for here, _, names in os.walk(root):
            if ".moved-icons" in here:
                continue
            written += [os.path.join(here, n) for n in names if n != merger.TMP_MARK]
    found = {"lines": _lines[:], "copies": _copies[:], "files": [(p, _saved_as(p)) for p in written]}
    _lines.clear()
    _copies.clear()
    return found


def start(mods, name):
    """`mods`: folder names under /mods in merge order. `name`: the new mod's."""
    global _merge, OUT
    sys.stdout = Output()
    OUT = "/out/" + name  # the merged mod's nightwatch.json holds the folder's name
    args = types.SimpleNamespace(game="/game", out=OUT, log=LOG, mod=["/mods/" + m for m in mods])
    _merge = merger.steps(args)


def step():
    """One file further. Returns JSON: {"done", "at", "of", "error", "lines", "copies", "files"}."""
    state = {"done": False}
    try:
        state["at"], state["of"] = next(_merge)
    except StopIteration:
        state["done"] = True
    except merger.Failure as error:
        state["error"] = str(error)
    except MemoryError:
        state["error"] = "The merge needs more memory than the browser gives it. Merge fewer mods at a time."
    except Exception as error:  # noqa: BLE001  (shown on the page)
        state["error"] = "%s: %s" % (type(error).__name__, error)
    state.update(_take())
    return json.dumps(state)
