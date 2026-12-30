# Mod merger

Merges Nightwatch Co-op mod folders into one new mod folder that the launcher's Mods page lists.

```
python -I -B -X utf8 merger.py merge --game <game dir> --out <new mod folder> --log <log file> --mod <dir> [--mod <dir> ...]
```

- `--mod` order is the merge order: when two mods change the same thing, the later one wins. A conflict never stops
  the merge.
- `--out` must not exist. The merge writes into `<out>.tmp`, renames it at the end and deletes it on failure.
- Each log line goes to the log file and to stdout (UTF-8). Prefixes: `CONFLICT`, `NOT MERGED`, `MERGED` (one per
  merged file), `COPIED`, `LEFT OUT` (a texture file the game does not have, when nothing in it fits the merged model),
  `INFO`, `WARNING` (the result will not work right: "Names a script uses" below). The last line is `DONE <n> files, <n> conflicts, <n> not merged`. Exit 0 on success; otherwise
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
| BND4 (format 0x74) | an inner file | Matched by file name when names are unique (a mod's engGB msgbnd may say engUS inside), else by path; the game's path is kept. Inner PARAM, FMG, TPF, TAE, HKX, hks, luainfo, luagnl, talk scripts and BND4 merge by content. Others: later mod wins with a CONFLICT line. |
| TPF | a texture or compressed block | For PS4 BC1, BC3, BC4, BC5 and BC7 textures with matching metadata and length, edits merge per block in tiled storage order, including mipmaps. Overlapping edits use the later block and report a count. The item icon sheets merge per icon: "How the icon sheets merge" below. Other layouts, replacements and deletions resolve per texture. |
| HKX (64-bit Havok 2014.1) | a behaviour object or animation registration | Original objects must still match in order by class and name. The merger combines appended children, copies their referenced objects, and checks the graph after writing it. Conflicting edits to one object use the later version. Character and project lists accept appended animation names and paths. New objects of one name are told apart by their order. A new clip a mod puts between the game's in a `CustomManualSelectorGenerator` goes behind them (the game finds those by name), unless it is the first or shares the name of one of the game's. The game has room for 8,192 clips, Nightwatch 0.3.0 and later for 16,384: past the first an `INFO ... NEEDS NIGHTWATCH` line says so, and reaching the second, an ambiguous layout or a failed check keeps the later file whole and reports why. |
| EMEVD | event ID, then instruction | Constructors (events 0 and 50) merge like text, 3-way: edits, insertions and deletions at different places all stay, insertions at one place follow each other in merge order, and what two mods add alike appears once. Where two mods edit the same instruction, the later mod's run of edited lines wins; where both start one event in one slot with different arguments, the later call stays; each with a CONFLICT line. The result is taken only if every line still runs for the same reasons as in the mod it came from: the skips (which count lines), gotos and conditions before it. If not, or if a mod's constructor waits, ends early or has parameter bindings, the later mod's whole event wins. Two mods whose additions depend on each other's flags are not detected. In other events, independent edits to fixed instruction slots merge if flags and parameter bindings agree; different event shapes resolve per event. An event one mod edits and another no longer starts gets a CONFLICT line. Incompatible file metadata keeps the later file. |
| MSB | a map record (model, event, region, part), then a field | Additions, removals, renames and field edits of all mods merge; every reference between records follows the record it names. The file is written fresh, read back and checked. Rules and limits: "How a map merges" below. |
| TAE (TAE3, little-endian 64-bit) | animation ID, then event slot | Changes to different event slots combine when event types, groups and file metadata match. Changes to the same event use the later version. Structural changes resolve per animation. An animation a mod only re-sorted (an editor does that when it saves) does not count as changed beside another mod's edit. Compatible tables added by multiple mods start with an empty set of animation IDs. The result is read back and checked against its sources. |
| hks (text) | a top-level statement (function), then a line | Change detection uses `hks_base.json`: hashes of the community decompile (per statement and per code line) and its env/act name table, generated by `gen_hks_base.py` (the decompile is not shipped). A game string the table names (`"アクションリクエスト"`) reads as its name (`ActionRequest`) and a named constant (`Arm_R2`, `TRUE`) as its number, so a mod written either way compares the same, and a mod that leaves out those assignments does not delete them. A condition (`if` / `elseif` line) whose `or` terms mods add, remove or widen in different places becomes one line with all of it: where two mods' lines differ, one of them still has the game's text, and the hash of the game's line tells which. Otherwise a function two mods change differently merges line by line. Where both change the same or touching lines, the later mod's lines win with one CONFLICT line each (function, line in the merged function, each side's first line) and an `INFO` line with the lines kept and lost. Whole statements or `elseif` branches that mods only add at one place all stay (`INFO` line): statements in merge order, branches with the later mod's first. Not when that would not be sound Lua or would mean something else: an `else`, one condition twice, a `local` the other mod's lines would read, half a block. A function one mod deletes and another changes: later wins. Comments and white space are no change. For a file not in the table, the first mod's text is the base (INFO line). |
| luainfo (in `script\*.luabnd`) | a goal entry: ID, battle or logic | The map's list of AI goals. New goals of every mod are kept, each after the entry it follows in its mod; the list is never sorted. An entry's flags and names stay together: two mods that change one entry differently, or one deletes it, give a CONFLICT and the later mod's entry. The result is read back and checked. |
| luagnl (in `script\*.luabnd`) | a name | The list of the map scripts' globals. New names of every mod are kept and a name any mod takes out is taken out; nothing can conflict. Read back and checked. |
| Talk script (`t*.esd` in `script\talk\*.talkesdbnd`) | a state's condition or command | State machines (groups) by id, states by what they hold. Additions of all mods stay, new states and groups under one id get numbers of their own, and transitions follow the state they name. Menu rows are checked to lead where they led. The result is read back and checked. Rules and limits: "How a talk script merges" below. |
| Lighting (`.gparam` in `param\drawparam`, loose and in `.gparambnd`) | a value of a set | A set is an id within a group (light, fog, bloom...); every value of it is its own unit, a colour is one. New sets of every mod stay, sorted by id. The result is read back and checked. Rules: "How a lighting file merges" below. |
| `nightwatch\*.json` | a row key | Same rules as the engine: hit_effects (attacker_speffect, base_fx / sp_attribute), weapon_clip_groups (weapon), sounds (event; WAVs copied, a name clash goes under `merged/<mod>/`), animated_attachments (the whole row, part in any case). Rows are checked as the engine checks them: a bad row is left out alone (the engine would drop that mod's whole table), a key listed twice in one table keeps the later row, and the merged table keeps the engine's limits (rows, 1 MiB) by leaving out the earliest mods' rows first; each with an `INFO` line. `nightwatch.json` is written: requires = the highest input, features = the union. |

DCX files are unpacked, merged and re-packed as DFLT, zlib level 4 (see Speed), with the game file's
DCX header (the last mod's for a file the game has not). Two DCX files with the same content count as the same file.

## Pieces that belong together

`together.py` looks at the mods' files before they merge and takes out what would split a pair. Without such a split the
files merge as if it were not there.

**A model and its textures** (character, part, object and effect binders). A texture fits the merged model when every
material that draws it is also in the model its mod has (the game's, if the mod changes none): the same shader and texture
list, for a glow map the same strength (GX03), and no new UVs (1 step of 1/2048 is rounding, up to
1 % of a material's points may be new). Bones, dummy points, moved vertices, normals and removed meshes do not count, so a
retexture and a mod that edits only those both stay. What does not fit goes, with one `CONFLICT` line:

- The later mod has the model: an earlier mod's textures for the changed materials are left out, with all textures drawn
  together with them. Its other textures merge as usual.
- The later mod has only textures, for the game's model: when it paints something in every material the earlier mod's model
  changed, it wins, and the game's model comes back for them. That needs nothing else to depend on the new model: the same
  bones and dummy points as the game's, and no other changed file (ragdoll, cloth) in its binder. Otherwise the new
  model stays with its own textures: a small repaint does not cost a whole model, and a model with new bones does not lose
  what its animations move.

The textures some characters keep in `chr\<id>_2.tpf.dcx` count as part of `chr\<id>.chrbnd.dcx`, also when each mod
ships only one of the two. Not covered: a part's `_l` version is judged on its own, like any other binder; textures a
model takes from elsewhere (`parts\common_body.tpf.dcx`, map models with the map's textures); a model in a format the
reader does not know (`INFO` line, merged as if nothing were wrong).

**An animation clip and its events** (`c<id>.tae` and `a000_<animation>.hkx` in one `chr\<id>.anibnd.dcx`). When an
earlier mod made a clip longer or shorter and changed its events, and a later mod's events win that animation as a
whole, the clip is the later mod's too (the game's, if it changed none), with an `INFO` line. Edits that combine event by
event, and clips of the same length, stay as they are. The player's animations (`c0000`, events and clips in different
files) and weapon animations inside a part are not covered.

**A sound bank** (`sound\<bank>.fev` and its `<bank>.fsb`, or its `<bank>_<language>.fsb` files; the `.fev` holds their hashes).
They all come from the last mod that changes one of them; what only an earlier mod changed is left out, so the game's own is
used, with one `CONFLICT` line.

**Names a script uses** (`check_names.py`, after the merge). A behaviour script (`action\script\*.hks`) works through the names of
variables and events in the behaviour graph (`chr\*.anibnd.dcx`). When the graph does not have a name, the script stops
there without a word, and the attack does nothing, often for every weapon. So every name a mod adds to a graph is looked up in the merged one.
A missing or cut name that a merged script holds gives a `WARNING` line, any other an `INFO` line. It happens when two
mods both add a name: the table is one object, so the later mod's wins.

## How a map merges

`msb_layout.py` reads and writes the format, `merge_msb.py` merges. Editors renumber a map's lists when they add or remove
records, so numbers are never compared: a mod's record is paired with the game's by name, then entity id, equal content
and place (a renamed part keeps those), and a reference is read as the record it names.

- **Order.** The game's records keep their order; a new one goes behind the last of its type, a new region to the end.
  Own numbers, model instance counts and all references are written afresh. A mod's own sorting of the lists is dropped.
- **Fields.** A field only one mod changed is taken; for two different values the later mod's wins with a `CONFLICT` line
  naming the record and the field. One unit each: a list (patrol points, spawned parts, a draw group mask); a new model
  with the ids and animations that go with it; the place, once two mods move a record (the loser's turn, collision, groups
  and route go with its place). Changes under 0.001 count as an editor's rounding.
- **Removed.** A record one mod removes and another edits: the later of them decides, with a `CONFLICT` line. A record
  that is removed but still named by another mod's record stays, in either order, with a `CONFLICT` line naming the user.
- **Reused parts.** A mod that gives a spare part a new model, place and entity id has made another thing of it. If
  another mod edits the same part, the reused one becomes a new part of its own (`CONFLICT` line for the old one).
- **Added twice.** The same thing from two mods (equal, or one name with one entity id or place) becomes one record, the
  later mod's. Different new parts with one name: the earlier mod's gets the next free number (`INFO`). Different things
  with one new entity id: the later mod's keeps it, the earlier mod's new record is left out (`CONFLICT`).
- **Unknown data.** A record type, value or layout that no map of the game has, and a collision's light map spot when the
  Environment events change: if any list changes, the map falls back to the later mod's file.

The fields that hold a number of another record are below. In all 2,709 maps of the game their values are inside the list
or -1, and every file rebuilds byte-identical from its fields. The proof is in the game's own state versions of a map
(`m24_00_00_00` / `_01`; 16 pairs), where FromSoftware added and removed records: each of these fields shifts its number
and still names the same record, and no other field shifts. (A connect collision's number stays the same there while the
part list shifts; a released mod that adds collisions shifts it.)

| Record | Field (block + offset) | Counts |
|---|---|---|
| part | model (head +0x1c) | the model list |
| object, dummy object / enemy, dummy enemy | collision (type data +0x8 / +0x1c) | the part list |
| enemy, dummy enemy | patrol (type data +0x20, 16-bit); move points (+0x28, 8 x 16-bit) | patrol events only; the region list |
| connect collision | collision (type data +0x0) | Collision parts only |
| every event | part, region (base data +0x0, +0x4) | the part list, the region list |
| treasure / object action | part (type data +0x8 / +0x4) | the part list |
| generator | spawn regions (+0x30, 8), spawned parts (+0x50, 32) | the region list, the part list |
| spawn point, navmesh / wind effect | region (+0x0 / +0x4) | the region list |
| patrol / platoon / multi-summon | points (+0x10, 32 x 16-bit) / parts (+0x10, 32) / regions (+0x4, 4 x 16-bit) | the region / part / region list |

Outside the MSB, scripts use entity ids, cutscenes and navmesh lists use names, and the light, probe and navmesh files of a
map serve several state versions with different lists. The exception is `map\breakobj\<map>.breakobj.dcx`: one entry per Object part, in the order
of the Object parts. So the game's objects keep their numbers: a new object goes behind them or takes a removed one's
place; when a removal still shifts them, an `INFO` line says so. A mod that ships its own breakobj file for a map
where it inserted objects between the game's is not supported: the merged map numbers those objects differently.

## How a talk script merges

`esd_layout.py` reads and writes the format, `merge_esd.py` merges. A script is a set of groups (state machines); a state
runs its entry commands, then tests its conditions in order, and the first that holds leads to the next state. All 271
talk scripts of the game write back byte-identical.

- **What is a change.** Text compilers write every test another way (no registers, no nested transitions, other number
  codes) and number the states anew when one is taken out. Tests are compared by what they compute, states are paired by
  what they hold and then by id, so a mod that went through such a tool only counts with its real edits.
- **States.** A state one mod changed is taken as it is. In a state both changed, conditions and commands merge like
  lines. One line changed in two ways: the later mod's, with a `CONFLICT` line naming script, group, state and both mods.
  States are numbered 0, 1, 2... again: the game's, then the later mod's new ones, then the earlier mods'.
- **Conditions.** Where both mods add one and both can hold at once, a `CONFLICT` line says which is tested first (the
  later mod's when they stand at one place). A test that reads a register another mod's version does not set gets the
  value itself.
- **Commands.** Menu rows, flags and debug labels stand side by side. Of anything else (a dialog, a shop, a group call) one
  mod may add to a list; when both do, the list is the later mod's (`CONFLICT`).
- **One transition through states of both mods** (`rows -> A's gate -> menu` and `rows -> B's gate -> menu`, how a menu row
  behind a flag is added): it leads through both, one after the other, when each mod's states only lead back to where the
  transition led. The mod that moves Leave behind its row comes last.
- **Menu rows.** `c1_20()` empties the list, `c1_19(number, text, flag)` adds a row, `f23()` is the picked row's number. When
  two mods add different rows under one number to one menu, the earlier mod's row and its tests get the next free number
  (`INFO`). Two new rows with one text id: the later mod's stays (`CONFLICT`), as only one mod's text can be shown.
- **Checks.** After the merge every row that can stand in a menu must lead where it led in its mod, no two mods' rows may
  share a number, no row may be listed twice, every change of the later mod must be reachable, and a group must get the
  values it reads. If not, or if one mod takes out a state that the other changes, the later mod's whole group wins, and
  when that does not help its whole script, with a `CONFLICT` line and an `INFO` line that says why.
- **Not detected.** Two mods that use one new flag for different things, and new text ids of dialogs that two mods share (a
  `CONFLICT` line of the text file names those).

What the menu commands mean was read from the game's scripts. 109 states compare `f23()` with row numbers, 433 times. For
365 of them exactly one row with that number can be in the list by then, for 18 one of two rows that take turns, 40 name
rows that this copy of a shared script never lists, and 10 stand in lists with computed numbers. A state never runs more
than one group, and no register is read before its own state sets it.

## Speed

Two mods of 870 files (3.3 GB) merge in 10 s on 8 cores and 26 s on 4, most of the rest being the disk. What keeps it so:

- Files several mods ship are merged in other processes (`merge_files`, the largest first), as Python runs one thread at a time.
  Below 32 MB of such files threads do it, as a process takes half a second to start. If a process dies, its files are merged
  in the main one. Files of one mod are copied in threads, without reading the game's file unless the sizes agree.
- The icon moves run while the other files merge; only `common.tpf`, the gameparam and the large pictures wait for them.
- Merged files are packed with zlib level 4 (`common.dcx_write`), 1 to 5 % larger than level 9, and from 8 MB on in chunks side by
  side that join into one ordinary zlib stream. A file rewritten only to be read again is stored, not packed.
- `unpack` keeps what it unpacked while one file merges (`keep_unpacked`).

## How the icon sheets merge

`MENU_Icon_GGSSS` in `menu\common.tpf.dcx` (BC7, 1024 wide, one mip level) is a grid of 80 x 80 icons, 12 a row, 144 a
sheet; icon id = GG * 1000 + (SSS - 1) * 144 + place. An editor that adds one icon re-encodes the whole sheet, so most
blocks get other bytes for the same picture. `merge_icons.py` therefore decides per icon, wherever two mods' bytes differ:

- **Redrawn or re-encoded.** The blocks are decoded (with the save editor's `bc7.py`) and compared with the game's: the
  largest difference of a block's 16 points, in 255ths, colour weighted by alpha. An icon with 16 blocks or more that are
  16 or more off is redrawn. Measured on 389 changed icons of two released mods: re-encoding alone is at most 14 off in 99 %
  of the blocks and gives at most 9 blocks over 16 in one icon; every redrawn icon, a mere recolouring too, has at least 63.
- **Whole icons.** The icon is the last mod's that redraws it, all 400 blocks, so two drawings never mix. When several mods
  redraw it, a `CONFLICT` line gives the icon ids, unless they drew the same.
- **Running over.** Blocks within 4 of a border do not count when the same mod's drawing goes on across that border: an icon
  drawn too large does not take its neighbour from another mod.
- **What gives way** beside another mod's new icon gets an `INFO` line: the icons and the largest difference, or the number of
  blocks. When no mod redraws an icon, or only one mod changes its bytes, the merge per block applies and faint edits stay.

Not covered: other menu pictures and other formats (merged per block; a mod that re-encoded the whole picture and is last still
wins every block).

### Two mods' new icons in one slot

`move_icons.py` runs before the merge. When two mods draw an icon id the game's items do not use, for different items, the last
one keeps the id and the earlier mod's icon goes to a free slot, with its large picture (`menu_knowledge_<id>.tpf.dcx`, renamed)
and the `iconId` of its items; item ids never change. Only the item tables name these ids. One `INFO` line per icon.

- Mods that give the id to the same item, or drew the same picture, move together. Two drawings for one item, one of the game's
  icons, and a mod without item tables (a repaint) stay a clash: the later mod wins.
- A drawing none of its mod's items uses (left over from a removed item) gives way to a used one.
- A free slot is on a sheet of the same group (goods, weapons, armour), empty in the game, without a large picture, and used by
  no item of the game or a mod; the first place of a group is never taken. Without one the later mod wins. Rune and gem icons
  are named by an offset and do not move.

## How a lighting file merges

`merge_gparam.py` reads and writes the format (layout in its header). All 128 lighting files of the game write back
byte-identical. Ids are what the maps and cutscenes name, so they never change.

- **Values.** A value only one mod changed is taken; for two different ones the later mod's wins with a `CONFLICT` line naming
  group, set and field. A float up to 8 steps of the last bit off is an editor's rounding: it gives way to a real edit and is
  no conflict (measured: at most 6, the next larger change over 1,000).
- **Sets.** One new id from two mods with different values: the later mod's whole set (`CONFLICT`). A set one mod removes and
  another edits: the later of them decides for the whole set (`CONFLICT`).
- **Types.** A mod may correct a field's type byte (the game's files mark `CCD-Size`, a float, as a whole number). When the mod
  changes that field's values as well and another mod does too, the file is not merged.
- **Editor data** (the notes per set, the list of ids behind them, an unknown block) merges the same way; notes that differ
  get an `INFO` line.
- **Refused**, the later mod's whole file wins: a file with other groups or fields than the game's (a few mods ship files in
  an older layout), a value type the game does not use, another version.

## What does not merge

The later mod's whole file wins, with a `NOT MERGED` line: unsupported
Havok files, maps the reader does not know in full (see above), models, effects, compiled AI scripts, menu files, BND4
binders in other formats (shader binders), and a merge unit that cannot be read. A file only one mod ships is copied (`COPIED`). Files beside a mod's game files
(readme, images, `nocturne.json`) are not copied (INFO line).

## Tests

```
C:/msys64/clang64/bin/python.exe -I -B -m unittest discover -s tools/merger/tests
```

`tests/test_merger.py`, `tests/test_records.py`, `tests/test_constructors.py`, `tests/test_maps.py`,
`tests/test_movesets.py`, `tests/test_talk.py`, `tests/test_together.py`, `tests/test_ailist.py`,
`tests/test_icons.py`, `tests/test_move_icons.py` and `tests/test_gparam.py` use synthetic files
(`test_maps.py` also reads a sample of the game's maps when they are here). `tests/test_game_roundtrip.py` runs
`roundtrip.py` over the game (`BB_QA_GAME` or `C:\Games\CUSA03173`; skipped without it, a few minutes): every BND4, PARAM,
FMG, TPF, TAE, AI list, talk script and lighting file must write back byte-identical, every map must come
byte-identical out of a merge without changes, and every TAE animation must copy and read back the same. Event files and behaviour graphs must read, and write back with the same content.
