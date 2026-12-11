# Online features and your data

The friends list, the lobby and automatic codes use a small server run for this project. This page says
what it sees and stores. To have no contact with it at all, turn **Online features** off (Play page: on
the Host tab beside **Max invaders**, on the Join tab under **Advanced networking and troubleshooting**):
codes by hand and Local parties work as before.

The game itself is always peer to peer. Co-op never uses official servers.

## What other players see

- A party in the lobby shows its party name to everyone.
- Players in your party can see your IP address, as in any peer-to-peer game.
- A party listed without a password gives your IP address to anyone who presses **Join** (as PS4 parties
  did). Set a password to limit that to people who know it.

## Your IP address

Cloudflare, which hosts the server, sees your PC's IP address while online features are on, as any
website does. The server uses it in memory for its limits and never stores or logs it.

## What the server stores

- Your launcher's public keys and friend code.
- The day it first registered and the month it was last online. A launcher unused for a year is deleted.
- Who is friends with whom, pending friend requests (with the time sent; they expire after 30 days) and
  blocks.
- No names. The name you send with a friend request is encrypted for that player.
- While you host, and until about 10 minutes after you stop: a hash of your party's mailbox and your
  key, so nobody else can take your party code's place meanwhile.

Deleted data stays in Cloudflare's backups for up to 30 days.

## What it never keeps

Codes, passwords, statuses and invites travel end-to-end encrypted. They are held in memory only and
never logged.

## Statistics

The server counts players per day and per week without a list of who. Launchers go into a sketch keyed
with a server secret. The sketch has no entry per player and is deleted when that day or week ends;
anyone holding both the secret and the stored data could only guess whether a given player was among
them. These statistics (players, peak online, how joins connected) are private and not published.

## The Nightwatch relay

A join that cannot connect directly goes through the Nightwatch relay by itself. Only when a direct connection, IPv6 and a relay through another party member all failed does
the connection between that player and the host go through the relay server in Frankfurt; it sees which addresses
talk to each other and how much, and the game traffic itself stays encrypted between the players. To turn it off:
**Relay to Frankfurt server as a last measure** under **Advanced networking and troubleshooting** (off, a join
that cannot connect directly fails). It is off while Online features are off.
