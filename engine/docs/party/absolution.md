# Absolution: calming an NPC the player hit (0.8.3)

Player request: Bloodborne has no way to calm a friendly NPC you hit by accident, unlike Dark Souls (pay for
absolution) and Elden Ring (Celestial Dew). Setting `absolution`, off by default: *System > Party Settings > My party:
Your save > Absolution*, the launcher's My Party tab (*Your save*), `bbport.ini` `absolution`, env `BB_ABSOLUTION` at
start. Solo and party. Code: `gpu/shim/gamedata/derive_absolve.cpp` (the table), `gpu/shim/party/absolution_rules.h`
(the decisions, unit test `absolution-test`), `gpu/shim/party/absolution.cpp` (the game side). Smoke: phase `ab`,
group `absolution`.

No game id is typed into the code, the tests or the smoke phase: everything below is read from the player's own event
and talk scripts when the party tables are built (section `absolve` of `<user dir>/party_tables.txt`,
[gamedata.md](gamedata.md)). The ids in this page's examples are made up.

## 1. How the game stores "hostile because you hit it"

Read from the 1.09 scripts (every map's EMEVD with its EMELD names, the maps' talk ESDs):

- **A talking NPC's quest step is one flag of a one-hot range** of global event flags (20 per NPC, all inside
  1000-1999; in the saved flag pool, [event_flags.md](event_flags.md)). The map's init event reads the range at
  every load and places, hides, re-teams or kills the character by it.
- **There is no hit counter and no saved team type for it.** A character's team is set again at every load by the init
  event (`2004[2]`, team switch) from the step flag; the character's HP is not saved either (it is full at a load).
- **Hostility from hits is one step of that range**, written by a "hostile" event of the map script. Two shapes exist:

  | kind | the event waits for | then |
  |---|---|---|
  | `hp` | one OR group: `3[0]` flag T on, or `4[2]` the character's HP ratio at most a threshold below 1 (and, as a second group, its HP above 0) | `2004[2]` team switch of the character, `2003[22]` the whole step range off, `2003[2]` the hostile step on, `2000[5]` save request |
  | `talk` | `3[0]` one talk flag T (a 7xxxxxxx flag) alone | `2003[22]` a second small range off and `2003[2]` one or more of its flags on (a note of which group of steps the NPC was at; the init event reads it to pick the character's place), then the same step-range clear, hostile step and team switch |

  For `hp` rows T is set by a counter event of the same map: `3[23]` (the character damaged by the player) three
  times, one frame apart, then `2003[2]` T on. For `talk` rows T is set by the map's talk script: the state the
  script enters on the talk test 9 (`9 () == 1`; the scripts' own debug text for that branch is "attacked by the PC")
  has T as an argument of its entry command.
- **The step the NPC was at is gone the moment it turns hostile** (the range is cleared before the hostile step is
  set), and several friendly steps lead to the same hostile step, so it cannot be worked out afterwards.
- A hostile NPC that dies moves to its dead step (the map's death event: `4[0]` character dead, range off, dead step
  on): a set hostile step always means a living NPC.

**Story hostility looks different**, which is how it is told apart: a story turn is its own step of the range (not
the hit-hostile one), or its event waits for something that is not a hit: a region entered (`3[2]`), quest or boss
flags, a count of killed enemies, the time of day. Such events give no row. An event that mixes the hit itself
(`3[23]`) with quest conditions gives no row either, nor does one whose writes are not exactly "clear the range, set
one step" (plus flags turned off and the side note). On 1.09 nine rows come out (seven `hp`, two `talk`), all of them
talking NPCs that the player can anger by hitting them; hunters and NPCs that the story turns are not among them.

## 2. Design

- **Record** (always, whatever the setting says; it only writes bbport's own flags): while an NPC's range has no
  hostile step on, the one step that is on is remembered. When a hostile step comes on, that step is written as a
  record flag `60008000 + (step - 1000)`: a type-6 global group that no script of the game writes (the item ledger
  uses the next one), in the saved pool, never synced (the category table files 6000xxxx as `never_sync`). One record
  per range; a record left over when no hostile step is on (the NPC was killed while hostile) is dropped.
- **Absolution** (setting on): on the first steady frame after a loading screen that ends in the Hunter's Dream, in
  the player's own world: for every range with exactly one hostile step on and exactly one record, the hostile step
  goes off, the recorded step goes on, the scripts' trigger flags T and the side note range go off, the record goes
  off; a game save is requested. Nothing else is touched. On the next visit the map's own init event places the NPC
  by its step, friendly, with full HP, and its talk works as before the hits.
- **No record, no change.** An NPC that turned hostile before 0.8.3, or whose range is unclear (two steps, two
  records), is left as it is and the log says so. Guessing a step would change quest progress.

### Why the Hunter's Dream, and no price

Waking in the Dream is Bloodborne's rest: every lamp leads there, the world is rebuilt when you come back, and the
player cannot be in a fight with the NPC at that moment. The flags change while the NPC's map is not loaded, so the
character is never re-teamed live (no half-hostile AI, no talk script in an attacked state): the game's own init
event does all of it at the next load. A death is not a waking (the loading screen ends in the world), so dying next
to an angry NPC does not calm it. A price in Blood Echoes or Insight was left out on purpose: taking a currency
without a prompt would need its own confirmation UI, the player who asked hit an NPC by accident, and nothing is
gained by angering and forgiving an NPC (it is hostile only to the player's loss). Turning the setting on while
standing in the Dream forgives at once.

## 3. Co-op

Progress is shared both ways ([event_flags.md](event_flags.md), `party_progress`). Absolution stays inside that:

- It runs only in the player's **own world** (flag load mode 0: solo, a host, a guest at home). There the visible
  flags are the save's and the writes go through the game's SetEventFlag, so a **host's** forgiving is an ordinary
  host flag change: the progress sync sends both the cleared hostile step and the step put back (`npc_quest`,
  follow mode: both directions of a flag) to every guest whose save follows the host's NPC steps, and the world mirror
  shows the host's flags in the host's world. Nothing sends the old hostile step back: guests only send flags their
  own game sets.
- A **summoned guest** (load mode 1) never forgives: the visible flags are the host's world, and its own save's NPC
  steps are protected by the sync's own-save rule (savequit083). Only its recorder runs, on its own save pool, so a
  hostile step that the sync copied into its save has a record too. The guest's own NPCs are forgiven the next time
  it wakes in its own Dream with its own setting on.
- The covenant leaders' steps are per player while the host's rule *Covenant outcomes per player* is on: each
  player's own Absolution handles its own save, the sync does not copy them.

## 4. Limits

- Only NPCs that turn hostile on 0.8.3 or later (a record is needed).
- NPCs whose scripts have another shape are not covered (on 1.09: the NPC whose hostile event mixes hits with a
  quest condition, and the one that turns below half HP without a team switch).
- Solo, the recorder and the trigger run in the lamp travel tick: with `BB_LAMP_TRAVEL=0` and no party there is no
  tick and no Absolution.
- A talk script changed by a mod without any change of the event scripts is noticed (the talk files are part of the
  tables' key) and the table is derived again.

## 5. Proof

Unit tests: `absolution-test` (record, forgive, no record, unclear, dead and story steps untouched, the trigger),
`gamedata-test` `TestAbsolve` (both shapes, story shapes rejected, a made-up talk script with and without the
attacked test, damaged files), `party-gamedata-test` (the cache section). Live: smoke phase `ab`
(`python tools/mp/smoke_party.py --only absolution`), 2 players, 2026-12-10, 27 rows green: an `hp` row's NPC (a
covenant leader, friendly in the default test save) hit by the host until its hostile step came on (step recorded);
the Dream and back with the setting off (no change, still hostile); the setting on, the Dream (forgiven at the
waking, the toast on the loading screen), back: the NPC stands friendly and its normal talk lines play. The guest got
both changes as per-player covenant changes (kept out of its save) and never showed the NPC hostile.

Not proven live: a `talk` row (the default test save has no such NPC placed), a range of the shared `npc_quest`
kind reaching a guest's save, a summoned guest's own-save recorder, solo without a party.
