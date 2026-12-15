# Hosting and joining

Everything about parties in one place. The short version is in the [README](../README.md#play-co-op).

All of it happens on the launcher's **Play page**. The switch at the top has three choices: **Solo**,
**Host** and **Join**.

## The words used here

- **Party type** (Host): **Online** connects players over the internet. **Local** is for a local network;
  your own VPN (Radmin, Hamachi, Tailscale, ZeroTier) counts as local.
- **Online features**: the friends list, the lobby and automatic codes. One switch, on by default: on the
  Host tab beside **Max invaders**, on the Join tab under **Advanced networking and troubleshooting**.
- **Nightwatch relay**: A join that cannot connect directly goes through the Nightwatch relay by itself. More in [Online features and your data](online-privacy.md#the-nightwatch-relay).

## Host a game

1. Play page → **Host**, then set:
   - **Party type:** **Online** or **Local**.
   - **Player limit:** how many players.
   - **Password (optional):** see [Passwords and who can join](#passwords-and-who-can-join).
2. Press **Host**. Allow the Windows Firewall prompt the first time.
3. Load a save, or start one, as usual.
4. **Online:** friends find your party in the lobby on their Join page, or you **Invite** them from the
   friends list. **Local:** press **Copy LAN code** and send the code to your friends. It stays
   the same in later sessions.

An Online party asks your router to open the party port (9307) by UPnP, and tries IPv6 and hole punching
when that fails. You don't need to set anything up for this.

## Join a game

1. Install the same release as the host. Everyone needs exactly the same build and gameplay mods.
2. Play page → **Join**, then one of:
   - pick the party in the **Lobby**. It lists Online parties;
   - press **Join** beside a hosting friend in the friends list;
   - **Local:** pick the party in the list, or paste the host's code or address under **Join by host
     code or address**.
3. Continue a save, or create a new character.

## New characters

A new character plays its own prologue first: the clinic, the first death and the first visit to the
Hunter's Dream. Once it has both starting weapons and travels to any lamp, it joins the party by itself.
Until then it shows as "joining" or "Prologue".

## Passwords and who can join

- An **Online** party is always listed in the lobby. Without a password it is open to everyone there.
  With one it shows a lock and everyone types the password, friends too. Players you invite join without
  it.
- Under **Local**, **Show my party in the lobby browser** lists the party on your local network. With it off, only people with your code can join.
- As in any peer-to-peer game, players in your party can see your IP address. A party listed without a
  password gives it to anyone who presses Join.

## Friends

Your name at the top right of the launcher opens the friends list, with your own card on top. Click the
name to change it (1-16 letters, numbers, `_` or `-`).

- Press **Copy my friend code** (`NWF-...`) and send it to a friend, or add a friend by theirs.
- The list shows who is online or hosting. **Join** a hosting friend in one click, or **Invite** friends
  while you host. In the game: System > Party Settings > Party: friends, requests.
- **Appear offline** hides you.
- Removing or blocking someone gives your party a new code.

Guests no longer paste a guest code to the host, and a guest who can't reach the host can be helped by
another member automatically.

What the server behind these features stores: [Online features and your data](online-privacy.md).

## If friends can't connect

Only the **host** needs a reachable port; guests never do. Try these in order:

1. **Read the Network line** on the host's Play page while the game runs. It says whether the port is
   open, and why not.
2. **Press Fix firewall** (Play page > Advanced networking and troubleshooting) on the host if Windows Firewall is the cause.
3. **Let someone else host.** A player whose port is open can host for everyone.
4. **Open the port yourself** (optional): in the host's router, allow UPnP for the host PC, or forward
   **9307, TCP and UDP**, to it. Then restart the game.

A join that cannot connect directly goes through the Nightwatch relay by itself.

## Party rules

Enemy health scaling, voting on lamp travel, shared or personal lamps and the rest are the host's
settings: [My party settings](../engine/docs/party/my_party_settings.md).
