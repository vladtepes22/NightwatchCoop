# Nightwatch relay server: deploy

The relay of last resort for co-op: when a guest reaches its host neither directly (IPv4, IPv6, hole punching) nor
through a party member, both games send their party traffic through this server. Everything they send is sealed end to
end (the engine's `gpu/shim/net/party_srelay.h`); the server forwards opaque UDP datagrams between the host and the
guests of one party and sees only who talks to whom and how much. It keeps nothing on disk and logs counts only.

One small Linux VPS is enough: a relayed player sends about 3 KB/s in play (15 KB bursts at a join), so 100 relayed
players are ~0.3 MB/s each way. CPU: one Ed25519 check per session opening, the rest is copying.

## 1. Keys (once, on a trusted PC with Node 24)

```
cd tools/relay-server
npm run keygen
```

It prints two lines:

- `RELAY_KEY` (private): goes into the Worker as a secret, `wrangler secret put RELAY_KEY` in `tools/online-worker`
  (paste it at the prompt; keep no copy anywhere else).
- `NW_RELAY_PUBKEY` (public): goes onto the VPS (step 3).

A new pair later: run it again, then

1. on the VPS put both public keys on the line, old and new, with a comma between them
   (`NW_RELAY_PUBKEY=<old>,<new>`), and restart the relay (sessions open again by themselves, step 9);
2. put the new `RELAY_KEY` into the Worker (`wrangler secret put RELAY_KEY`; a secret takes effect at once);
3. half an hour later (every token of the old key has expired after 20 minutes) take the old key off the line and
   restart the relay.

After a leak of the private key skip the waiting: put only the new public key on the VPS and restart, then put the new
secret. Players on the relay lose it until their launcher's next token (at most 8 minutes); direct connections are
not touched.

## 2. Packages and files on the VPS (Debian / Ubuntu)

```
# Node 24 (NodeSource; or the distribution's package if it is 24 or newer)
curl -fsSL https://deb.nodesource.com/setup_24.x | sudo bash -
sudo apt-get install -y nodejs
node --version            # v24.x

sudo useradd --system --no-create-home --shell /usr/sbin/nologin nwrelay
sudo mkdir -p /opt/nightwatch-relay
# copy server.js, relay.js, token.js and package.json from tools/relay-server (nothing else is needed; no npm install)
sudo cp server.js relay.js token.js package.json /opt/nightwatch-relay/
sudo cp nightwatch-relay.service /etc/systemd/system/
```

## 3. Configuration

`/etc/nightwatch-relay.env` (root-owned, mode 644: it holds only the public key):

```
NW_RELAY_PUBKEY=<the public line of step 1>
NW_RELAY_PORT=9410
```

Optional: `NW_RELAY_BIND` (default `0.0.0.0`), `NW_RELAY_STATS_S` (seconds between stats lines, default 60),
`NW_RELAY_LIMITS` (other limits than the defaults at the end of this file, as JSON with `relay.js` `DEFAULTS`' names,
e.g. `NW_RELAY_LIMITS={"byteRate":65536,"maxPerAddr":4}`; a wrong name or value stops the start with a message).

The VPS's clock must be right (tokens carry an expiry time): `timedatectl` should say `System clock synchronized: yes`
(Debian and Ubuntu do this by default with `systemd-timesyncd`). A clock more than a few minutes off refuses good
tokens as expired (refused by code 2) or as forged (1).

## 4. Firewall and DNS

- Open **UDP 9410** inbound (nothing else): `sudo ufw allow 9410/udp` (or the provider's firewall). Keep SSH as it is.
- DNS: an `A` record `relay.nightwatchlauncher.com` -> the VPS's IPv4 address, **DNS only** (the grey cloud in
  Cloudflare: the proxy carries no UDP). The launchers resolve the name; IPv4 only.

## 5. Start

```
sudo systemctl daemon-reload
sudo systemctl enable --now nightwatch-relay
systemctl status nightwatch-relay       # active (running), "listening on udp 0.0.0.0:9410"
```

## 6. Turn it on for players (the Worker)

Nothing reaches the relay until the Worker hands out its address. In `tools/online-worker/wrangler.jsonc` `vars` (or
the dashboard's variables), set

```
RELAY_ADDRS = "relay.nightwatchlauncher.com:9410"
```

and deploy the Worker (the owner does this by hand). With `RELAY_ADDRS` empty or missing, or without the `RELAY_KEY`
secret, every launcher gets "no relay" and behaves as without one. Moving the relay: change the DNS record (or
`RELAY_ADDRS`); turning it off: empty `RELAY_ADDRS`. No launcher or game update is needed for either.

## 7. Is it up?

- From any PC: `nc -u -w1 relay.nightwatchlauncher.com 9410 < /dev/null` says nothing either way (UDP); instead send a
  keepalive without a session and expect the 3-byte refusal `f9 78 03`:
  `printf '\xf9\x4b\x00\x00' | nc -u -w1 relay.nightwatchlauncher.com 9410 | xxd`
- On the VPS: `journalctl -u nightwatch-relay -n 5` shows the start line and the last stats line.

## 8. Stats

One line a minute in the journal (counts only, never an address or a party id):

```
journalctl -u nightwatch-relay | grep stats | tail -n 20
sudo systemctl reload nightwatch-relay      # SIGUSR1: one stats line now
```

`sessions` (hosts / guests / parties) are live now; the rest are the last minute: datagrams and bytes in and out,
sessions opened / refreshed / expired, refusals (`no session`: a client after a relay restart, it opens again by
itself; `no host`: a guest whose host is not on the relay; `rate dropped`: a session over its 500 datagrams or 256 KB
a second), junk (datagrams that are not ours), `address checks` (opens that got the cookie instead of a session: one
per real opening; many more than `opened` + `refreshed` means someone sends opens with forged source addresses, which
get nothing else), `send errors` (the system refused to send: a firewall rule for outgoing UDP, no route). `refused
by code` totals: 1 bad token, 2 expired, 3 no session, 4 no host, 5 full, 6 rate, 7 unknown peer.

What it should look like: about 3 KB a second each way per relayed guest, so `tx` is around 360 KB a minute per
guest. Tokens are free
for anyone who runs the launcher, so the relay can be used to carry other traffic between two PCs, up to the
per-session limits below. If `tx` is far above what the players explain: lower `byteRate` (`NW_RELAY_LIMITS`, 32768
is still ten times a player's need) and `maxPerAddr`, or turn the relay off for everyone (step 6: empty
`RELAY_ADDRS`). The relay logs no addresses by design; to see who sends, look on the VPS itself
(`sudo tcpdump -ni any udp port 9410 -c 200`) and block with the firewall.

## 9. Update

```
sudo cp server.js relay.js token.js package.json /opt/nightwatch-relay/
sudo systemctl restart nightwatch-relay
```

A restart drops every session; the games notice within ~20 s (their keepalive is refused), open again with their
token and carry on. Players see at most a few seconds' stall.

## Limits (relay.js DEFAULTS)

4096 sessions in all, 8 per IPv4 address, 8 guests per party (3 of them from one address); 500 datagrams and 256 KB per second per session; idle
expiry 60 s; 4 token checks per address per second (1000 in all); refusals and cookies 2 per address per second
(refusals 500 in all); no answer is ever larger than the datagram it answers.

Forged source addresses: an open is answered with a 10-byte cookie and must come again with it, so a session exists
only for an address that really receives there. The relay therefore never forwards to a third party, a stranger
cannot replace or use up another player's sessions, and no token is checked for a forged source. A source without a
session gets only that cookie or a 3-byte refusal.
