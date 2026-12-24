# The mod merger as a web page

One offline `.html` file for people without Nightwatch or Python: the merger's own Python runs in the page (Pyodide). It needs
Edge or Chrome, as only they let a page write a folder.

```
npm pack pyodide@314.0.8        # unpack it; build.py checks the files' sums
C:/msys64/clang64/bin/python.exe -I -B -X utf8 tools/merger/web/build.py <its package folder> "Nightwatch Mod Merger.html"
```

- `page.html`, `page.css`, `page.js`: the four steps and all reading and writing of folders. Colours and type are the launcher's
  Eldritch theme; icons are Fluent System Icons.
- `worker.js`: starts Pyodide in a worker and hands files back and forth. `driver.py`: runs `merger.steps` there, one file at a time.
- Files one mod ships never enter Python: the page writes them from disk to disk. The others are written to the worker's memory,
  saved and dropped, so about 1.2 GB is the most a merge of two 3 GB mods needs in Python.
- Number 1 in the page wins; the merger's order is the other way round (the last mod wins), so the page reverses the list.
- A merge that stops or fails removes the folder it made, once its last open file is closed. While it runs the folder holds a
  file that says so; the page does not offer such a folder as a mod.
- The page keeps the folders, ticks and order in the browser (IndexedDB) for the next visit; the browser asks the player again
  before it opens them.
- The page's Content Security Policy blocks every connection.

`check.mjs` drives the built page in a headless Edge or Chrome on tiny made-up mods, in about a minute: folders, order, the merge
against the desktop merger's, the result, Stop, a full disk, names that are taken, files that go away. The question whether the
page may save stays untested, as only a person can answer it.

```
PYTHON=C:/msys64/clang64/bin/python.exe node tools/merger/web/check.mjs "Nightwatch Mod Merger.html" <msedge.exe or chrome.exe> <new work folder, not under AppData>
```
