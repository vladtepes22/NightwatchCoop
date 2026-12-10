# Co-op check (scripts/coop_check.py)

`python scripts/coop_check.py --game GAME_DIR --user USER_DIR` tells a player what is wrong with this PC for a party
before the game starts. It only reads. `--json` prints the same as data; a failing check says how to fix it.

| Check | What it looks at | Stops the start? |
|---|---|---|
| game | `game_check.problem()`: the clean 1.09 executable, the files unpack | a wrong, patched or unreadable eboot exits 1; the rest warn |
| patches | the enabled patches (`out/party_patch_hash.txt`) against the required co-op hook sites (`patches/coop-sites.json`, [coop_sites.md](coop_sites.md)) | no, it names the patch and the site |
| save | `user\savedata_party` has readable slots (`tools/party/save_decode.py`), no `.bbtmp` left from an interrupted write, and the newest backup in `save_backups` is under 14 days old | an unreadable slot is a failure to read about, not a stop |
| network | the party port (`BB_PARTY_PORT`, default 9307) can be bound on TCP and UDP | no |

## The fingerprint

One line, computed without the game running, from what the join handshake hashes:

```
bbport 0.8.2 | eboot 071df19c8880 | params 4e1b0c77aa21 | patches 91d3b7c0e2a4 | mods 000000000000 | sites 532edec0ed6d
```

Two players paste their lines to each other; `--compare "<their line>"` names every part that differs in the words of the
join refusal ("another game version or dump", "turn on the same patches as the host", ...). `sites` is the co-op hook
site table (`patches/coop-sites.json`): the full hook set (`coop::InstalledHooks`) exists only in a running game, so the
handshake still decides; this catches a different build before the guest knocks.

Tests: `tests/test_coop_check.py` (fixture folders: clean, wrong eboot, overlapping patch, broken save, busy port).

The launcher logs the same lines (`[CO-OP CHECK]`) when PLAY is pressed in a party mode (host or join). The check runs
on a background thread, so the window never waits for it, and it never blocks the start. `sites` hashes the table with
CRLF read as LF, so a checkout with Windows line endings gives the same value.
