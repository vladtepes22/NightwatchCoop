# Mod merger

Merges Nightwatch Co-op mod folders into one new mod folder that the launcher's Mods page lists.

```
python -I -B -X utf8 merger.py merge --game <game dir> --out <new mod folder> --log <log file> --mod <dir> [--mod <dir> ...]
```

- `--mod` order is the merge order: when two mods change the same thing, the later one wins. A conflict never stops
  the merge.
- `--out` must not exist. The merge writes into `<out>.tmp`, renames it at the end and deletes it on failure.
- Each log line goes to the log file and to stdout (UTF-8). Prefixes: `CONFLICT`, `NOT MERGED`, `MERGED` (one per
  merged file), `COPIED`, `INFO`. The last line is `DONE <n> files, <n> conflicts, <n> not merged`. Exit 0 on success; otherwise
  `ERROR <message>` on stderr and a non-zero exit.
- Base: the game's update folder first, then the game. The game is only read.
- Item names and param field names in the log are read from the game (and the mods) at merge time. The repo holds no
  game text or data.

## What merges

Every change is compared 3-way against the game's file. A file that only one mod changed is taken byte for byte.

| Files | Unit | Notes |
|---|---|---|
| PARAM (in `gameparam.parambnd` etc.) | a row field | Field layout from the game's paramdefs; each bitfield bit range is its own unit. The weapon gem segment mask also merges bit by bit. Other numbers are one unit each, so two mods that change different bits of one number conflict and do not mix. Without a paramdef that fits the row size, 4-byte words. Rows are keyed (id, nth occurrence); duplicates pair by equal content first. A new row goes after the last row with the next-lower id; the table is never re-sorted. ShopLineupParam: when mods add different new rows at one id, the later mod keeps the id and each earlier row moves to the next unused id in the same hundred (a shop lists every row of its range), with one `INFO` line naming each item; with no free id it is a CONFLICT that names the items. A row size that differs from the game's makes the table later-wins with one `NOT MERGED` line. Row names merge too (later wins); rows two mods name differently (often a translation) get one `INFO` line per table, not a CONFLICT each, as the game does not use row names. A new row two mods add differently is one CONFLICT naming the fields that differ (with each mod's values when three or fewer). A row one mod deletes and another changes: the later of them decides, with a CONFLICT line. |
| FMG | a text id | All output IDs and translations are read back and checked. Long texts in the log are cut near the first difference. |
| BND4 (format 0x74) | an inner file | Matched by file name when names are unique (a mod's engGB msgbnd may say engUS inside), else by path; the game's path is kept. Inner PARAM, FMG, TPF, TAE, HKX, hks, luainfo, luagnl and BND4 merge by content. Others: later mod wins with a CONFLICT line. |
| TPF | a texture or compressed block | For PS4 BC1, BC3, BC4, BC5 and BC7 textures with matching metadata and length, edits merge per block in tiled storage order, including mipmaps. Overlapping edits use the later block and report a count. Other layouts, replacements and deletions resolve per texture. |
| HKX (64-bit Havok 2014.1) | a behaviour object or animation registration | Original objects must still match in order by class and name. The merger combines appended children, copies their referenced objects, and checks the graph after writing it. Conflicting edits to one object use the later version. Character and project lists accept appended animation names and paths. A graph reaching 8,192 clips, an ambiguous layout or a failed check keeps the later file whole and reports why. This fallback can still exceed the game's limit. |
| EMEVD | event ID, then instruction | Constructors (events 0 and 50) merge like text, 3-way: edits, insertions and deletions at different places all stay, insertions at one place follow each other in merge order, and what two mods add alike appears once. Where two mods edit the same instruction, the later mod's run of edited lines wins; where both start one event in one slot with different arguments, the later call stays; each with a CONFLICT line. The result is taken only if every line still runs for the same reasons as in the mod it came from: the skips (which count lines), gotos and conditions before it. If not, or if a mod's constructor waits, ends early or has parameter bindings, the later mod's whole event wins. Two mods whose additions depend on each other's flags are not detected. In other events, independent edits to fixed instruction slots merge if flags and parameter bindings agree; different event shapes resolve per event. An event one mod edits and another no longer starts gets a CONFLICT line. Incompatible file metadata keeps the later file. |
| MSB | indexed, named record | Maps must have matching record order and sizes. Enemy think, NPC, talk and character IDs and region position and rotation can merge individually when other record bytes agree. Structural map edits keep the later map to preserve indices. |
| TAE (TAE3, little-endian 64-bit) | animation ID, then event slot | Changes to different event slots combine when event types, groups and file metadata match. Changes to the same event use the later version. Structural changes resolve per animation. Compatible tables added by multiple mods start with an empty set of animation IDs. The result is read back and checked against its sources. |
| hks (text) | a top-level statement (function), then a line | Change detection uses `hks_base.json`: hashes of the community decompile (per statement and per code line) and its env/act name table, generated by `gen_hks_base.py` (the decompile is not shipped). A game string the table names (`"アクションリクエスト"`) reads as its name (`ActionRequest`) and a named constant (`Arm_R2`, `TRUE`) as its number, so a mod written either way compares the same, and a mod that leaves out those assignments does not delete them. Independent weapon category checks added on the same line combine when undoing each expansion recovers the original line hash. Otherwise a function two mods change differently merges line by line. Where both change the same or touching lines, the later mod's lines win with one CONFLICT line each (function, line in the merged function, each side's first line). A function one mod deletes and another changes: later wins. Comments and white space are no change. For a file not in the table, the first mod's text is the base (INFO line). |
| luainfo (in `script\*.luabnd`) | a goal entry: ID, battle or logic | The map's list of AI goals. New goals of every mod are kept, each after the entry it follows in its mod; the list is never sorted. An entry's flags and names stay together: two mods that change one entry differently, or one deletes it, give a CONFLICT and the later mod's entry. The result is read back and checked. |
| luagnl (in `script\*.luabnd`) | a name | The list of the map scripts' globals. New names of every mod are kept and a name any mod takes out is taken out; nothing can conflict. Read back and checked. |
| `nightwatch\*.json` | a row key | Same rules as the engine: hit_effects (attacker_speffect, base_fx / sp_attribute), weapon_clip_groups (weapon), sounds (event; WAVs copied, a name clash goes under `merged/<mod>/`), animated_attachments (the whole row, part in any case). Rows are checked as the engine checks them: a bad row is left out alone (the engine would drop that mod's whole table), a key listed twice in one table keeps the later row, and the merged table keeps the engine's limits (rows, 1 MiB) by leaving out the earliest mods' rows first; each with an `INFO` line. `nightwatch.json` is written: requires = the highest input, features = the union. |

DCX files are unpacked, merged and re-packed as DFLT, zlib level 9 (files on a thread pool), with the game file's
DCX header (the last mod's for a file the game has not). Two DCX files with the same content count as the same file.

## What does not merge

The later mod's whole file wins, with a `NOT MERGED` line: unsupported
Havok files, models, effects, compiled AI scripts, menu files, BND4 binders in other formats (shader binders), and a
merge unit that cannot be read. A file only one mod ships is copied (`COPIED`). Files beside a mod's game files
(readme, images, `nocturne.json`) are not copied (INFO line).

## Tests

```
C:/msys64/clang64/bin/python.exe -I -B -m unittest discover -s tools/merger/tests
```

`tests/test_merger.py`, `tests/test_records.py`, `tests/test_constructors.py`, `tests/test_movesets.py` and
`tests/test_ailist.py` use synthetic files.
`tests/test_game_roundtrip.py` runs `roundtrip.py` over the game (`BB_QA_GAME` or `C:\Games\CUSA03173`; skipped without
it, one to two minutes): every BND4, PARAM, FMG, TPF, TAE and AI list must write back byte-identical, and every TAE
animation must copy and read back the same. Event files, maps and behaviour graphs must read, and write back with the
same content.
