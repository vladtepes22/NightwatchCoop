# Linux and Steam Deck (Proton)

Nightwatch runs through Steam's Proton; there is no native Linux build.

1. Extract the zip to a folder in your home, for example `~/Games/NightwatchCoop`, and put your game
   dump beside it (`~/Games/CUSA03173`).
2. In Steam (Desktop Mode on a Deck): **Games → Add a Non-Steam Game to My Library → Browse**, pick
   `Nightwatch Co-op.exe`.
3. The new entry's **Properties → Compatibility**: tick **Force the use of a specific Steam Play
   compatibility tool** and choose **Proton 10** (or newer).
4. Start it from Steam. In the launcher, choose the game folder: Linux folders are under the `Z:` drive
   (`Z:\home\<you>\Games\CUSA03173`; on a Deck `Z:\home\deck\...`).

Mods should work as on Windows (the game reads their files in place, as on an exFAT drive).

Linux support was built without a Deck to test on: please report anything that differs from Windows.
The map generator may not work under Proton yet.

For the Nightwatch VPN on Linux see [Nightwatch VPN](nightwatch-vpn.md#on-linux-and-steam-deck-proton).
