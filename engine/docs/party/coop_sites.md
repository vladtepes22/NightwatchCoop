# Co-op hook site table

Every place the party layer writes into the 1.09 game code is a *site*: a name (the install name the party version check
hashes), a feature, an offset, the bytes (or call target) expected there and whether the feature needs it.

- Table: `gpu/shim/party/coop_sites.h`. The install helpers take a site by name (`HookPrologue(sites::kX, handler)`) and
  still compare the bytes at run time, as before.
- `patches/coop-sites.json` is generated from it: `coop-sites-test --write-json patches/coop-sites.json`.
- `ninja -C out/gpu coop-sites-test && out/gpu/coop-sites-test.exe`: the table is well formed, unique names, no two
  writes overlap, every feature has a required site, the JSON is current.
- `BB_TEST_EBOOT=<eboot.bin or eboot.elf, 1.09> coop-sites-test.exe`: every site holds its original bytes, every call
  or jump goes to the named function. Skipped without the variable (no game file is in the repo or CI).
- `scripts/patches.py` reads the JSON and prints a warning naming the patch and the site when an enabled XML patch writes
  over a *required* site (`coop_site_report`).

Moved in file by file; the party layer is in (121 sites). Left inline: six whose name or address is only known while the game runs, and the
performance hooks outside gpu/shim/party. A site still written inline in its file is checked
only at run time. To move one: add it to the table (same name, same bytes), list it in `kAll`, replace the inline call by
the table overload, regenerate the JSON.
