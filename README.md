# Nightwatch Co-op

**Play the whole of Bloodborne, and all Chalice Dungeons, together with friends, on PC.** Seamless co-op for up to now 6 hunters:
no bells, no summon signs, no fog walls. Deaths, boss kills and lamp travel don't end the session,
and everyone's save keeps the progress. Free and open source. Needs your own game dump (update
1.09); no game files included.

[Download a release](https://github.com/vladtepes22/NightwatchCoop/releases) · [Install](#install) ·
[Watch gameplay](https://www.youtube.com/watch?v=bYavrI0ca94) · [Report a problem](#reporting-a-bug) ·
[Discord](https://discord.gg/sBK9FKKeup)

## Features

- **Seamless co-op for up to 6 hunters.** Play through the whole game together, all the way
  through NG+ and beyond.
- **Your party, your rules.** Enemy health scaling by party size, party voting on lamp travel,
  rot, shared or personal lamps and more.
- **Easy to connect.** Host **Online** and friends find your party in the lobby or join it from the
  friends list, no registration: UPnP, IPv6 and hole punching first, the optional
  [Nightwatch VPN](#nightwatch-vpn) only when you say yes. Or **VPN / LAN**: your own VPN or local
  network, with one code to share.
- **Made for PC.** 120 FPS and beyond, ultrawide, popular community patches, DLSS and FSR upscaling,
  frame generation, and cheats you can switch on or off.
- **Optional lighting.** Ten extra effects, all off until you switch them on (Graphics page, the
  in-game menu or the game's Options screen): better ambient occlusion, improved reflections, deeper
  surfaces, contact, soft sun and point light shadows, indirect lighting, volumetric sunlight, fog
  around lamps, and experimental ray traced lighting on graphics cards that support it.
- **Your controls.** Remap every key and gamepad button.
- **Chalice Dungeons together.** Explore every Chalice Dungeon that ships with the game as a party,
  or pick one of about 200 community glyphs (Noxde's list) right at the Ritual Altar.
- **Faster loading.** Shorter loading screens and fades, and an optional one-time conversion of your
  game files (Engine page) that loads them faster still.
- **An in-game map**, made from your own game files (see [The map](#the-map)).
- **Splitscreen** on one PC through Nucleus Co-op: Play page → Splitscreen mode gives each window a
  compass-only party HUD, no name tags and errors-only party messages.
- **Save editor** for single-player and party saves (stats, echoes, insight, items, weapons, armour,
  flags), with automatic backups.
- **Mods that stay optional.** Nightwatch includes [Nocturne](https://www.nexusmods.com/bloodborne/mods/747), a mod that introduce many new weapons, hunter tools, and more.
- **A fully functional, seamless ready built in Randomizer with more than 30 options to customize from**
  (Workshop → Randomizer): gems get stronger the further into the game you find them, and the Insight
  shop sells blood stones as you beat Cleric Beast, the Shadows, the One Reborn and the Wet Nurse.

## What you need

- **Windows 10 or 11, 64-bit**, or **Linux / Steam Deck through Proton** (see below), and a GPU supporting
  **Vulkan 1.3**, with current drivers. The CPU needs AVX (every Steam Deck has it).
  Vulkan support alone does not guarantee playable performance.
- **Your own decrypted Bloodborne dump**: the `CUSA03173` folder (or another retail release) with
  **update 1.09 copied over the base game**.
- **The clean `eboot.bin` from that 1.09 update**, exactly as dumped. **Pre-patched eboots are not
  supported** (a "60 FPS" / "1080p 60 FPS" package, or any eboot.bin already patched by another
  tool): Nightwatch makes the 60 FPS, the resolution and every co-op change itself, and each of
  them is made for the clean 1.09 bytes. On a pre-patched eboot they are left out where it
  differs: the game runs at **30 FPS** and a co-op party is held at 30. The launcher's game folder
  line warns about it after the first start.
- For co-op: **everyone on the same Nightwatch release** and the same mods.

## Install

1. Download `NightwatchCoop-v0.3.4-beta.3-win64.zip` from
   [Releases](https://github.com/vladtepes22/NightwatchCoop/releases).
2. Right-click the zip → **Extract All…** → choose a normal folder, for example `C:\Games`.
   Not `Program Files` or OneDrive.
3. Open the extracted `NightwatchCoop` folder and run **`Nightwatch Co-op.exe`**.
   If Windows shows "Windows protected your PC", click **More info → Run anyway** (the files are
   not code-signed; only run a zip from this repository's Releases page). (`Bloodborne.exe` starts
   the game straight away with your launcher settings, e.g. from Steam.)
4. Choose your game folder: the one with `eboot.bin` in it.

### Linux and Steam Deck (Proton)

Nightwatch runs through Steam's Proton; there is no native Linux build.

1. Extract the zip to a folder in your home, for example `~/Games/NightwatchCoop`, and put your game
   dump beside it (`~/Games/CUSA03173`).
2. In Steam (Desktop Mode on a Deck): **Games → Add a Non-Steam Game to My Library → Browse**, pick
   `Nightwatch Co-op.exe`.
3. The new entry's **Properties → Compatibility**: tick **Force the use of a specific Steam Play
   compatibility tool** and choose **Proton 10** (or newer).
4. Start it from Steam. In the launcher, choose the game folder: Linux folders are under the `Z:` drive
   (`Z:\home\<you>\Games\CUSA03173`; on a Deck `Z:\home\deck\...`).

Mods should work as on Windows (the game reads their files in place, as on an exFAT drive). For the
Nightwatch VPN on Linux see [On Linux and Steam Deck](#on-linux-and-steam-deck-proton). This is the
first release with Linux support and it was built without a Deck to test on: please report
anything that differs from Windows. The map generator may not work under Proton yet.

## Co-op in four steps

1. Everyone installs this release ([Install](#install)) and starts `Nightwatch Co-op.exe`.
2. **Host:** Play page → **Host** (beside the button), party type **Online**, pick the **Player limit** → **Host**.
3. **Friends:** Play page → **Join** → pick the host's party in the **Lobby**, or **Join** it from the friends list.
4. Continue a character and you appear next to the host (a new character plays its own prologue
   first, then joins by itself).

Can't connect? The host's **Network line** (Play page) says why: see
[If friends can't connect](#if-friends-cant-connect).

**Guides:** [Install](#install) · [The map](#the-map) · [Host a game](#host-a-game) ·
[Join a game](#join-a-friends-game) · [If friends can't connect](#if-friends-cant-connect) ·
[Nightwatch VPN](#nightwatch-vpn) · [Saves](#where-the-saves-are) · [Reporting a bug](#reporting-a-bug) ·
[My party settings](engine/docs/party/my_party_settings.md) · [Credits](#credits)


### Quick FAQ

- **Does it use official servers?** No. Co-op connects players' PCs Peer to Peer.
- **Can I keep my solo character?** Solo and co-op saves are separate; read [Saves](#where-the-saves-are) before copying characters.
- **I connected, but it says "In Prologue"** New characters finish their own prologue first; see [Host a game](#host-a-game).

## The map

In the game, **hold Options / Start** (a tap still opens the game's menu) or press **M**. The map
shows where you stand and which way you face, the place you are in, lit lamps, ladders, gates, the
NPCs that are there now and your party.

| | Controller | Keyboard and mouse |
| --- | --- | --- |
| Pan | Right stick | Drag, arrow keys |
| Zoom | L2 / R2 | Wheel, - / + |
| Look at your lit lamps (any area) | L1 / R1 | Q / E |
| Back to you | Triangle | C |
| Height shading | Square | H |
| Point at an icon for its name | Left stick | Mouse |
| Close | Circle, Options / Start | Esc, M |

Optional, under Display › Map: **pickups** still lying in the world (Blood Vials, Insight items,
weapons and attire, Coldblood) and **boss reveal** (an area's map stays hidden until its boss is
dead). Change the map button under **Controls** (the undo arrow puts it back). Chalice Dungeons
have no map.

## Host a game

1. Open the **Co-op** tab (your name is at the top right of the launcher: click it to change it; 1-16
   letters, numbers, `_` or `-`):
   - **Mode:** Host
   - **Player limit:** how many players.
   - **Party type:** **Online** (over the internet) or **VPN / LAN** (your own VPN or a local network).
   - **Password (optional):** an Online party is always listed in the lobby. Without a password it is open to
     everyone there; with one it shows a lock and everyone types it, friends too. Players you invite join without
     it. As in any P2P game, players in your party can see your IP address. Under **VPN / LAN**, **Show my party
     in the lobby browser** lists it on your VPN / local network; off, only people with your code can join.
   - **Online** asks your router to open the party port (9307) for you by UPnP (Advanced networking, on by
     default), and tries IPv6 and hole punching when that fails.
2. Press **Host** on the Play page. Allow the Windows Firewall prompt the first time.
   If friends still cannot connect, press **Fix firewall issues** on the Play page.
3. Load a save, or start one, as usual.
4. Online: friends find your party in the Join page's lobby, or you **Invite** them from the friends list.
   VPN / LAN: copy the **LAN / VPN code** on the Play page and send it to your friends.

The code stays the same in later sessions.

New characters play their own prologue first (the clinic, the first death, the first Hunter's
Dream visit). Once a player has both starting weapons and teleports to any lamp, the party joins up
by itself; until then a joining player shows as "joining" or "Prologue".

## Join a friend's game

1. Install this same release (everyone needs exactly the same build and gameplay mods).
2. Open the **Co-op** tab:
   - **Mode:** Join
   - Pick your friend's party in the **Lobby** (Online parties, and parties on the Nightwatch VPN marked "VPN"),
     or press **Join** beside a hosting friend in the friends list. It asks for the password if the party has one,
     and you join automatically.
   - **VPN / LAN:** pick the party in the list, or paste the host's code or address under **Join by host code or address**.
3. Continue an old save, or create a new character (and finish the prologue)

## Friends, public lobby and automatic codes (online features)

With **Online features** on (Play > Advanced networking; on by default):

- **Friends:** your name at the top right opens your friends list, with your own card on top (click the name
  to change it). Share **My friend code**
  (`NWF-...`), add a friend by theirs, and see who is online or hosting. **Join** a hosting friend in one
  click, or **Invite** friends while you host (also in game: System > Party Settings > Party: friends, requests). Choose
  **Appear offline** to hide. Removing or blocking someone gives your party a new code.
- **Lobby:** every Online party appears in the Join page's lobby list, with the VPN parties (marked "VPN").
  A passworded party shows a lock and asks everyone for the password, friends too; an invite skips it. As in any
  P2P game, players in your party can see your IP address.
- **Automatic codes:** guests no longer paste their guest code to the host, and a guest who can't reach the
  host can be helped by another member automatically.
- **When a join fails:** the game asks in game whether to move the party to the Nightwatch VPN. Every player
  is asked first; nothing switches on its own.

What the server sees: Cloudflare sees your PC's IP address while online features are on (as any website
does); the server uses it in memory for its limits and never stores or logs it. The server stores your
launcher's public keys and friend code, the day it first registered and the month it was last online (unused
for a year: deleted), who is friends with whom, pending friend requests (with the time sent; they expire after
30 days) and blocks. No names: the name you send with a request is encrypted for that player. While you host it
also keeps, until about 10 minutes after you stop, a hash of your party's mailbox and your key, so nobody else
can take your party code's place meanwhile. Codes, passwords, statuses and invites travel end-to-end encrypted,
held in memory only, never logged. Deleted data stays in Cloudflare's backups for up to 30 days. It counts
players per day and per week without a list of who: launchers go into a sketch keyed with a server secret that
has no entry per player and is deleted when that day or week ends (anyone holding both the secret and the
stored data could only guess whether a given player was among them). These statistics (players, peak online,
how joins connected) are private, not published. A party in the public lobby shows its party name to everyone,
and one listed without a password gives your IP address to anyone who presses **Join** (as PS4 parties did).
Turn **Online features** off for no contact at all; codes by hand, LAN and VPN work as before.

## If friends can't connect

Only the **host** needs a reachable port; guests never do. Try these in order:

1. **Check the Network line** on the host's Play page while the game runs: it says whether
   the port is open, and why not.
2. **Open the port:** in the host's router, allow UPnP for the host PC, or forward **9307, TCP and
   UDP**, to it. Then restart the game.
3. **Let someone else host:** a player whose port is open can host for everyone.

<a name="nightwatch-online"></a>

## Nightwatch VPN

The Nightwatch VPN is an optional, private network for co-op. It is an [OpenVPN](https://openvpn.net)
network run for this project: the launcher installs OpenVPN once (one Windows administrator prompt),
and **Connect** on the Play page joins the network. Hosts and guests then reach each other without
any port forwarding, and the parties on it show up in the Join page's lobby, marked "VPN".

- **Optional.** An **Online** party connects directly first and uses the VPN only when you say yes to a
  question (a friend can't reach you) or press **Connect**; **VPN / LAN** needs none of it. Nothing
  connects until then, and closing the launcher ends the connection.
- **Idle.** With the launcher in the background and no game running for 10 minutes, the connection
  drops, and it comes back when you return to the launcher, pick Host or Join, or press Play. If you
  press Disconnect, it stays off until you press Connect.
- **No account.** The launcher makes a private key on your PC (kept encrypted for your Windows user,
  never sent) and asks the server for a certificate that lasts a few days and renews itself.
- **What we can see:** that a certificate is in use, your public IP address while connected, and
  how much traffic passes. The party link between host and guest is encrypted; set a party password
  so other players on the network cannot join or read it.
- **What it cannot do:** the network's firewall lets players reach each other only on the party port
  and with ping, so another player cannot reach the rest of your PC through it.
- **Removing it.** **Uninstall**, next to Connect on the Play page, removes OpenVPN and its network
  components (one Windows administrator prompt). Your private key stays on your PC for a later
  install. An OpenVPN you installed yourself is left alone; remove that one in Windows Settings.

### On Linux and Steam Deck (Proton)

OpenVPN's Windows drivers cannot load under Wine, so there the tunnel is
[NetworkManager](https://networkmanager.dev)'s OpenVPN. **Install** (or **Connect**) on the Play page
makes your key as usual and writes it, with the profile, to `~/.local/share/nightwatch-vpn`; a helper
script (`nightwatch-vpn-linux.sh`, written beside the files) adds one NetworkManager connection called
**Nightwatch** and starts and stops it. The launcher runs the script itself from inside Proton. What you may
have to do once, by hand:

- **Install NetworkManager's OpenVPN plugin** if it is missing. SteamOS 3.8 ships it; on an older SteamOS
  (or if an update removed it), on a Steam Deck in Desktop Mode, in Konsole:
  `sudo steamos-readonly disable`, `sudo pacman-key --init && sudo pacman-key --populate`,
  `sudo pacman -S --needed networkmanager-openvpn`, `sudo steamos-readonly enable`. On other
  distributions: `network-manager-openvpn` (Debian, Ubuntu) or `NetworkManager-openvpn` (Fedora).
  Without NetworkManager's plugin, `sudo bash ~/.local/share/nightwatch-vpn/nightwatch-vpn-linux.sh up`
  starts the tunnel with plain `openvpn` (and `... down` ends it).
- **Run the script yourself** if the launcher says it cannot start it from inside Proton: it shows the
  exact line with a **Copy** button, and notices when the tunnel is up.

The connection is never started by itself, carries no Internet traffic and no DNS, and **Uninstall**
removes it and the key files.

## Where the saves are

In your `NightwatchCoop` folder:

| What | Folder |
|---|---|
| Single-player saves | `user\savedata\` |
| Co-op (party) saves | `user\savedata_party\` |
| Automatic party save backups | `user\save_backups\` |

To keep playing a character from another install, copy its `user\savedata` folder into this one's
`user\`. The Play page can copy your single-player saves into the party saves (the old party
saves are backed up first), check the party saves after a session, and undo the last session.

## Reporting a bug

Easiest: the launcher's title-bar logs menu → **Copy last 2 logs** puts both log files on the
clipboard (addresses, user folder, player name and passwords hidden); paste them into our Discord Server, our Bot instantly fetches your logs, makes a bug report then deletes them from the server.

### Help us cut shader stutter

Every package ships a shader catalog: on a first start the game builds those shaders before you play.
Areas nobody has sent us yet still stutter the first time. After playing a good while (new areas
especially), open the launcher's **Launcher** page → **Shader catalog** → **Export catalog** and post
the zip in our Discord. It holds only which shaders the game used and your graphics card's model, no
game files and nothing about you. We merge them into the next release, so everyone with the same kind
of card stutters less. Steam Deck, Intel and AMD catalogs help the most.

## Credits

| | |
|---|---|
| Seamless co-op | [visy/bloodborne_pc_windows_port](https://github.com/visy/bloodborne_pc_windows_port), v0.8.3 (`bd16fe3f4`) |
| **Lantern Engine by Awaken (https://github.com/Awakenchan/LanternEngine)** | the engine and launcher this project started from. Nightwatch Co-op is a modified version, not an official Lantern Engine release |
| Optional lighting (ambient occlusion, indirect lighting, contact and soft sun shadows, improved reflections, deeper surfaces, volumetric sunlight, fog around lamps, point light shadows), shadow resolution choices and motion blur quality | [fromsoftserve/BBFSS](https://github.com/fromsoftserve/BBFSS) by fromsoftserve, by way of Lantern Engine |
| Save editor: | [Noxde/Bloodborne-save-editor](https://github.com/Noxde/Bloodborne-save-editor) by Noxde |
| The map: its generator, drawing, art and controls | [Hunter's Atlas](https://github.com/MikeTat1988/HuntersAtlas) by MikeTat1988 |
| Engine starting point | [DarkIzuku/bloodborne_pc](https://github.com/DarkIzuku/bloodborne_pc) (built on [bbport](https://github.com/deadinside28/bloodborne_pc) and [shadPS4](https://github.com/shadps4-emu/shadPS4)) |
| Party hardening (0.8.3): per-type link frame size limits, a name no longer taking a kept slot from another address, a kick also banning the token and public address, the host's cheat watch (report only), the hook-site table and its eboot check, `coop_check.py`, the support-report upload and its receiver, fuzz targets, game datagram admission by source | CLS_AMG (BBSC), in visy's 0.8.3 |
| The host's cheat watch (idea, limits and wording, cut down to the vitals a peer-to-peer host receives) | the Yharnam Together team (shadNet, GPL-2.0-or-later), credited by CLS_AMG |
| Image allocation that finds no device memory: unused textures released and the allocation tried again (0.8.3) | Mrsuss60, from [bloodborne_pc_windows_port](https://github.com/Mrsuss60/bloodborne_pc_windows_port) 32892b5a (GPL-2.0-or-later) |
| Older CPU support (AMD FX, Intel 2nd/3rd generation Core) | the translation plan and its checks from [Supermedo/bloodborne_pc](https://github.com/Supermedo/bloodborne_pc), with the CPU part of T0ug's Ivy Bridge work there, as integrated by visy (GPL-2.0-or-later) |
| Renderer crash fixes | adapted from [AwesomeObserver](https://github.com/AwesomeObserver/bloodborne_pc) and [deadinside28](https://github.com/deadinside28/bloodborne_pc) |
| Game patches: 60 FPS, camera and engine patches | Kyo, yogesh1239, Lance McDonald, illusion, emoose, auser1337 |
| Online backend (in the engine, not used: this build plays offline) | [droogie/bbhost](https://github.com/droogie/bbhost) |
| VPN tunnel for online play (the official installer, unmodified) | [OpenVPN](https://github.com/OpenVPN/openvpn), GPL-2.0 |
| Upscalers | FSR on Vulkan: [FireBurn/FSR-Vulkan](https://github.com/FireBurn/FSR-Vulkan) and AMD's signed FidelityFX SDK 2.4 for Vulkan (FSR 4.1.2 on Radeon, 3.1.6 elsewhere); FSR 4.1.1 on NVIDIA and Intel: [fsr4vk](https://github.com/dvj5411/fsr4vk); DLSS: NVIDIA DLSS SDK |
| In-game Settings screen (the tabbed Settings book from the pause menu: Display, Sound, Enhancements, Controls with key and gamepad remapping, Party, System) | [zarok-lazarus](https://github.com/zarok-lazarus) |
| Libraries | [LibAtrac9](https://github.com/Thealexbarney/LibAtrac9) (sound), [Dear ImGui](https://github.com/ocornut/imgui) (in-game menu), [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB) (controller mappings), [WPF-UI](https://github.com/lepoco/wpfui) (launcher UI) |
| Playtesting | yorochi, Mal1216, Zarok, Banana U Pidžami and visy: thank you! |
| Video | Zarok, for helping make the [YouTube video](https://www.youtube.com/watch?v=bYavrI0ca94) |

## License

The combined package is GPL-3.0-or-later (see [LICENSE](LICENSE)). Lantern Engine's own code is under the GPL v3 or later with additional terms
(GPL-3.0 section 7, see [NOTICE](NOTICE)): its attribution "Lantern Engine by Awaken
(https://github.com/Awakenchan/LanternEngine)" stays with every copy, and Nightwatch Co-op is a
modified version of it, not an official Lantern Engine release. visy's co-op is GPL-3.0-or-later;
code from shadPS4, bbport and bloodborne_pc keeps its GPL-2.0-or-later notices (a copy of that
license is in [engine/licenses/GPL-2.0.txt](engine/licenses/GPL-2.0.txt)). Third-party components
retain their own licenses in the package's `licenses/` folder. The package also ships the official, unmodified
OpenVPN 2.7.7 installer under GPL-2.0 (see [NOTICE](NOTICE) for its source).
