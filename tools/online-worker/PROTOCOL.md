# Nightwatch online protocol, version 1

The wire contract between the launcher (`launcher/windows/BloodborneLauncher/Core/Online/`) and the Worker
(`tools/online-worker/`). Section 1 (crypto formats) is fixed: both sides implement it byte for byte and prove it with
the shared vectors in `tools/online-worker/test/vectors/`. Sections 2-6 (routes, frames, limits) are the Worker's.

Plans this follows: `work/briefs/friends.md`, `work/briefs/friends-security.md` (not in the repo).

## 1. Crypto formats (fixed)

Notation: `||` concatenation; `"abc"` ASCII bytes without a terminator; `u8(n)`, `u16be(n)`, `u64be(n)` integers;
`b64u` = base64url without padding (RFC 4648 section 5). All binary values travel as b64u strings in JSON. Decoders
reject padding, other alphabets, and any length other than the exact one named.

### 1.1 Keys and ids

- Curve P-256 for both ECDSA and ECDH. Public keys: SEC1 uncompressed, 65 bytes (`0x04 || X || Y`).
- Each identity has two key pairs: a signing pair (`sign_pub`) and an ECDH pair (`dh_pub`).
- `key_id = SHA-256(sign_pub)[0..16]` (16 bytes).
- `dh_sig = ECDSA-Sign(sign_priv, "nw-dh-v1" || dh_pub)`: binds the ECDH key to the identity. Every receiver of a
  `dh_pub` checks it against the `sign_pub` it belongs to.
- Signatures: ECDSA P-256 with SHA-256, IEEE P1363 form `r || s`, 64 bytes. Verifiers accept both low-S and high-S
  (never use a signature as a replay id; replay ids are nonces).

### 1.2 Friend code

`NWF-` followed by 16 symbols of the alphabet `0123456789ABCDEFGHJKMNPQRSTVWXYZ` (the party-code alphabet), shown in
groups of four: `NWF-XXXX-XXXX-XXXX-XXXX`. The 16 symbols are the 80 bits `SHA-256(sign_pub)[0..10]`, most significant
bit first, 5 bits per symbol. Parsing: ASCII only (any character outside U+0020-U+007E refuses the input, checked
before case folding: U+017F would otherwise fold to `S`), case-insensitive, spaces (U+0020) and dashes ignored, the
`NWF` prefix required, exactly 16 symbols of the alphabet, nothing else. The code is self-certifying: a launcher that receives a `sign_pub` for a code
recomputes the code and refuses a mismatch.

### 1.3 KDFs

- HKDF: RFC 5869 with SHA-256. `HKDF(ikm, salt, info, L)`; `HKDF-Expand(prk, info, L)`.
- PBKDF2: PBKDF2-HMAC-SHA256, 600,000 iterations unless named otherwise.

### 1.4 AEAD

AES-256-GCM, 12-byte random nonce, 16-byte tag. Sealed form: `nonce(12) || ciphertext || tag(16)`.
Associated data for every AEAD use:

`aad = "nw" || u8(1) || u8(kind) || context(16) || recipient(16)`

`context` and `recipient` are 16-byte ids named per use (16 zero bytes where none applies). Kinds:

| kind | use | context | recipient |
|---|---|---|---|
| 1 | mailbox outer layer (every mailbox blob) | mailbox id | zeros |
| 2 | guest code sealed to the host's session key | mailbox id | zeros |
| 3 | relay candidates sealed to a guest | mailbox id | guest tag |
| 4 | host-signed party message (VPN move, come along) sealed per member | mailbox id | member tag |
| 5 | friend status body (content key) | sender key_id | zeros |
| 6 | friend status content-key wrap | sender key_id | friend key_id |
| 7 | friend request / accept note (name) | sender key_id | recipient key_id |
| 8 | invite | sender key_id | recipient key_id |
| 9 | lobby channel (code release, password gate) | row id | guest key_id |
| 10 | join request (failed join, piece F) | mailbox id | zeros |

Plaintexts are UTF-8 JSON objects that always carry `"t"` (creation time, Unix ms) and `"id"` (b64u of 16 random
bytes). Receivers drop a plaintext older than 300 s or newer than now + 120 s, and an `id` seen in the last 600 s.
Exception, kinds 5 and 6 (friend status): a status is cached by the Worker and handed to a friend who connects
later, so it may be old. The status plaintext carries `"t"` and `"seq"` (unsigned integer, increased by the sender
on every change); a receiver accepts a status only if `(seq, t)` is newer than the last one it saw from that sender
(compare `seq` first, then `t`), and applies neither the age rule nor the `id` rule to kinds 5 and 6.

Recipient tags (the `recipient` of kinds 3 and 4, and the mailbox's blob address, 1.9): a guest or member makes a
fresh ECDH pair per join and sends its public key `J` (65 B) sealed inside its guest code (kind 2);
`tag = SHA-256("nw-tag-v1" || J)[0..16]`. The host derives the same tag from the `J` it opened.

### 1.5 Seal to a public ECDH key

`Seal(R_pub, kind, context, recipient, plaintext)`: a fresh ephemeral P-256 pair `e`;
`shared = ECDH(e_priv, R_pub)` (the 32-byte X coordinate); `k = HKDF(shared, salt = e_pub || R_pub,
info = "nw-seal-v1", 32)`; output `e_pub(65) || AEAD(k, aad(kind, context, recipient), plaintext)`.
`Open` reverses it with `R_priv` and refuses an `e_pub` that is not a valid curve point.

### 1.6 Friend channel key

For identities A and B: `ikm = ECDH(A.dh_priv, B.dh_pub)`; `salt = SHA-256(lo || hi)` where `lo` / `hi` are the two
`sign_pub` values ordered bytewise; `k_AB = HKDF(ikm, salt, "nightwatch/friend/v1", 32)`. Both sides get the same key.

### 1.7 Friend status

A random 32-byte content key `ck`. `body = AEAD(ck, aad(5, sender key_id, zeros), status json)`. For each friend F:
`wrap_F = AEAD(k_AF, aad(6, sender key_id, F.key_id), ck)` (60 bytes). The frame carries `body` once and the wraps
keyed by friend key_id; the Worker forwards each friend only its own wrap.

### 1.8 Mailbox id and key

The party code gives the guest the secret bytes (6, or 4 with a password), the port and whether a password is set.

```
P      = u8(len(secret)) || secret || u16be(port) || u16be(len(pw)) || pw      # pw = UTF-8 of NFC(password), "" if none
master = PBKDF2(P, salt = "nightwatch/mailbox/v1", 600000, 32)
mbox   = HKDF-Expand(master, "id", 16)        # the mailbox id the Worker sees
mkey   = HKDF-Expand(master, "aead", 32)      # outer layer key (kind 1), never sent
```

(`HKDF-Expand` here takes `master` as the PRK directly.) The code form (Internet, LAN, VPN) is not an input: every
form of one party maps to one mailbox. Every blob the Worker holds for a mailbox is `AEAD(mkey, aad(1, mbox, zeros),
inner)`, so a reader of the Worker learns nothing without the code.

### 1.9 Host hello

Inner (before the outer layer), JSON:
`{"t", "id", "sign_pub", "dh_pub", "dh_sig", "sess_pub", "sig"}` where `sess_pub` is a fresh ECDH public key per
hosting session and `sig = ECDSA-Sign(sign_priv, "nw-hello-v1" || mbox || sess_pub || u64be(t))`.
Because the Worker cannot open the outer layer, ownership of the slot is proven separately: the hello post carries
`owner_pub` (= `sign_pub`, plain) and a signature over `"nw-mbox-own-v1" || mbox || u64be(ts) || nonce` (`nonce`:
16 random bytes; `ts`: Unix ms); `take` and the mailbox socket authenticate with the same key.
Blobs for one guest or member are addressed to its tag (1.4: `SHA-256("nw-tag-v1" || J)[0..16]` over its per-join
ECDH key `J`); blobs for the host are addressed to `"host"`.

### 1.10 Signed HTTP calls

Header `NW-Sig: 1.<key_id b64u>.<ts ms>.<nonce b64u (16 B)>.<sig b64u>` where
`sig = ECDSA-Sign(sign_priv, "nw-http-v1\n" || method || "\n" || path || "\n" || ts || "\n" || nonce_b64u || "\n" ||
hex(SHA-256(body)) || "\n" || key_id_b64u)` (`ts` as decimal ASCII, hex lowercase; `path` is the URL path without a
query, e.g. `/v1/friends/list`: the Worker refuses any URL with a query). Window +-120 s; a 401 answer carries
`server_ms` so a skewed launcher retries once with an offset. Nonces remembered 240 s; a repeat is 409. The call
also carries the header `NW-Pub: <sign_pub b64u>` (2.2), so the Worker can verify before it asks the Hub anything.

### 1.11 WebSocket challenge

First frame from the server: `{"type":"challenge","nonce": b64u(32 B)}`. Answer:
`{"type":"auth","key_id","sig"}` with `sig = ECDSA-Sign(sign_priv, "nw-ws-v1" || nonce || key_id)`; 10 s deadline;
nothing else is accepted before it.

### 1.12 Password gate (lobby)

`K_pw = PBKDF2(UTF-8 NFC(password), salt = "nightwatch/gate/v1" || row_salt(16), 600000, 32)`;
`answer = HMAC-SHA256(K_pw, "nw-gate-v1" || nonce(32) || guest key_id || row_id(16))`. Compared in fixed time.

## 2. HTTP

### 2.1 General rules

- Base URL: `https://api.nightwatchlauncher.com` (built-in default; the update check may name another `https://`
  base: a line `<!-- nw-online-server: https://host -->` in the GitHub release notes, used from the launcher's next
  start; `BB_ONLINE_SERVER` for tests, where `http://` is allowed for a loopback host only). Local: `npm run dev` serves
  `http://127.0.0.1:<port>`.
- Every route sits under `/v1/`. A URL with a query string, an unknown path, or a known path with another method
  answers **404** `{"error":"not_found"}` (no Durable Object is called).
- POST bodies: `Content-Type: application/json` (a `; charset=...` suffix is allowed), one UTF-8 JSON object, at most
  **4096 bytes** (**8192** on `/v1/friends/*`), counted on the wire with or without `Content-Length`.
- Each route has a **fixed key set**. An unknown key, a missing key, a wrong type or range, or nesting deeper than 4
  (the body object is depth 1) is refused before anything else happens. Integers are JSON numbers that are safe
  integers (no fractions, no strings, nothing above 2^53 - 1).
- Binary values are b64u of an **exact** length (1, "Notation"); the Worker also refuses non-canonical text (unused
  trailing bits not zero), which no correct encoder produces. Lengths: key id, mailbox id, tag, slot, row id, salt,
  ask id, HTTP / owner nonce 16 B; public keys 65 B; signatures 64 B; challenge nonce 32 B; `blob` 28-2048 B;
  `note` 28-512 B; status `body` 28-2048 B; `wraps` a multiple of 76 B.
- Answers are JSON with `Cache-Control: no-store` (except `GET /v1/lobby`). An error is
  `{"error":"<code>"}`, plus `"field":"<key>"` when one key of our schema is at fault, plus `"server_ms"` on `stale`.
  No error ever repeats input. Codes: section 5.
- Launchers ignore unknown fields in answers and unknown frame types (6).

### 2.2 Signed calls

Routes marked **signed** carry two headers:

```
NW-Sig: 1.<key_id b64u>.<ts ms>.<nonce b64u, 16 B>.<sig b64u>     (1.10)
NW-Pub: <sign_pub b64u, 65 B>
```

The Worker checks, in order: header forms; `|now - ts| <= 120 s` (else **401** `stale` with `server_ms`);
`key_id == SHA-256(NW-Pub)[0..16]` and the signature over 1.10's message with `path` = the URL path (else **401**
`bad_sig`); the per-key rate limit; then the Hub checks the nonce (**409** `replay`) and that the key is registered
with this `sign_pub` (**403** `not_registered`; not for `register`). The signed body bytes are exactly the bytes
sent. Launcher rules: a fresh random nonce per call, never reused; on `stale` set `offset = server_ms - local_ms`
and retry once with `ts = local_ms + offset` and a new nonce; on `replay` retry once with a new nonce; on
`not_registered` call `register`, then retry.

### 2.3 Routes

| Route | Auth | Body | Answer |
|---|---|---|---|
| `GET /v1/info` | none | - | `{"versions":[1],"server_ms"}` |
| `POST /v1/id/register` | signed | `{"dh_pub","dh_sig"}` | 201 `{"key_id","code","existing":false}`; 200 the same with `true` |
| `POST /v1/id/lookup` | signed | `{"code"}` | `{"key_id","sign_pub","dh_pub","dh_sig"}` |
| `POST /v1/friends/list` | signed | `{}` | `{"friends","incoming","outgoing","blocked"}` |
| `POST /v1/friends/request` | signed | `{"to","note"}` | `{"state":"pending"\|"friends"}` |
| `POST /v1/friends/accept` | signed | `{"from","note"}` | `{"state":"friends"}` |
| `POST /v1/friends/decline` | signed | `{"from"}` | `{}` |
| `POST /v1/friends/remove` | signed | `{"key_id"}` | `{}` |
| `POST /v1/friends/block` | signed | `{"key_id"}` | `{}` |
| `POST /v1/friends/unblock` | signed | `{"key_id"}` | `{}` |
| `POST /v1/mbox/put` | none | `{"mbox","to","blob","slot"?}` | `{"id"}` |
| `POST /v1/mbox/fetch` | none | `{"mbox","tag"}` | `{"hello","blobs"}` |
| `POST /v1/mbox/hello` | owner | `{"mbox","owner_pub","ts","nonce","sig","blob"}` | `{}` |
| `POST /v1/mbox/take` | owner | `{"mbox","owner_pub","ts","nonce","sig"}` | `{"blobs"}` |
| `GET /v1/lobby` | none | - | `{"rows","server_ms"}` (cached 10 s) |
| `POST /v1/stats/join` | none | `{"outcome"}` | `{}` |
| `GET /v1/stats` | `Authorization: Bearer <STATS_TOKEN>` | - | `{"server_ms","online_now","max_online","max_daily_players","max_weekly_players","days","weeks"}` (private, never cached) |
| `GET /v1/ws/presence` | socket (3.2) | - | 101 |
| `GET /v1/ws/mbox` + `NW-Mbox` header | socket (3.3) | - | 101 |

**register.** `dh_sig` must verify (1.1) against `NW-Pub` (else 400 `bad_dh_sig`). The same `sign_pub` with the same
`dh_pub` again answers 200 `existing: true` (safe to repeat); with another `dh_pub` 409 `exists`; another key whose
80-bit code is already taken 409 `code_taken`; the 6th new identity from one address in a UTC day 429
`register_limit`. A launcher registers once, at the first start with online features on, before its first socket.

**lookup.** `code` is any spelling 1.2 accepts (at most 64 characters): 400 `bad_code`, 404 `unknown_code`. The
launcher recomputes the code and the key id from the returned `sign_pub` and checks `dh_sig` before using anything.

**friends/list.** `friends`: `[{"key_id","sign_pub","dh_pub","dh_sig","since","note"}]` where `since` is Unix ms at
day precision and `note` is the friend's own note to you (from its request or its accept; null if none).
`incoming`: `[{"key_id","t","note","sign_pub","dh_pub","dh_sig"}]` (pending requests to you, oldest first).
`outgoing`: `[{"key_id","t"}]`. `blocked`: `[key_id]`. Every key in an answer is checked by the launcher (code,
`dh_sig`) as after `lookup`.

**Notes.** `note` (28-512 B) is the sender's name for the recipient: kind 7 AEAD under the friend channel key
`k_AB` (1.6; the sender has the recipient's `dh_pub` from `lookup`, the recipient the sender's from `list`), context =
sender key id, recipient = recipient key id, plaintext `{"t","id","name"}`. The Worker checks only its length.

**friends/request.** Answers: `friends` when already friends or when `to` had a pending request to you (the two
requests become a friendship; each side's note goes to the other); `pending` otherwise. A repeat while pending only
replaces the note (not counted). When `to` has blocked you the answer is also `pending` and nothing is stored.
Errors: 400 `self`, 404 `unknown_identity`, 409 `you_blocked` (you blocked `to`: unblock first), 409 `friend_cap`
(you have 200 friends), 429 `request_limit` (10 an hour, 50 a day), 429 `target_full` (`to` has 50 pending).

**friends/accept.** 404 `no_request` without a pending request from `from`; 409 `friend_cap` when either side has
200. **decline** always answers `{}`. **remove** drops both edges and any request between the two. **block** does
the same and stores the block (400 `self`, 404 `unknown_identity`); **unblock** deletes it. Online parties get
`friends_changed` (both sides) and `offline` (removed / blocked pairs) on their presence sockets.

**mbox/put.** `to` is `"host"` or a tag (1.4). `blob` is the outer layer (kind 1, 1.8). `slot` (optional, 16 random
bytes the sender keeps per purpose, e.g. one per join attempt) replaces that slot's live blob instead of adding one,
so a sender re-posting every ~20 s holds one place. A host blob is pushed to the owner's mailbox sockets and, once
sent to one, removed; otherwise it waits for `take` or for its 120 s. Errors: 429 `mbox_rate` (60 writes a minute,
puts and hellos together), 429 `mbox_full` (32 live blobs).

**mbox/fetch.** `hello` is `{"owner_pub","blob"}` of the live hello or null; `blobs` are `[{"id","blob"}]` addressed to
`tag` (not removed: they expire 120 s after their last put). A joining guest polls this every ~2 s until it is in.

**mbox/hello, mbox/take.** "owner" auth = 1.9's `owner_pub` + `sig` over `"nw-mbox-own-v1" || mbox || u64be(ts) ||
nonce` in the body; the Worker checks the window (401 `stale`) and the signature (401 `bad_sig`), the mailbox the
nonce (409 `replay`). hello: 409 `slot_taken` while another key owns the slot (the live hello's key, or the key of
an open owner socket); a hello lives 120 s after its last post, and as long as its owner holds a mailbox socket.
take: answers and removes the waiting host blobs; 403 `not_owner` for any other key or when nobody owns the slot.

**lobby.** `rows` are the public rows of 3.4. The answer may be up to 10 s old. Fetch it about every 15 s, only
while the Join page is open.

**stats/join.** `outcome`: `direct`, `ipv6`, `member_relay`, `vpn`, `failed` or `refused`. One call per finished
join attempt (how it ended), nothing else: no identity, no party. 429 `stats_limit` past 30 a day from one address.

**stats** (private; replaces the public `GET /v1/stats/joins` of 10 Dec, which now answers 404). Readable only with
`Authorization: Bearer <token>`, where the token is the Worker secret `STATS_TOKEN` (`wrangler secret put
STATS_TOKEN`, at least 32 characters, e.g. `openssl rand -base64 33`; never in the repo; `.dev.vars` for `npm run
dev`). The Worker compares SHA-256 of both in constant time before anything else: a missing or wrong token, another
scheme, or no (or a shorter) secret configured answers exactly like an unknown route (**404** `not_found`, no
rate-limit answer, no object call). Reader: `NW_STATS_TOKEN=<token> npm run stats` (`scripts/stats.mjs`; server from
`NW_ONLINE_SERVER`, default the base URL). Answer:

```
{"server_ms", "online_now": n,
 "max_online": {"day", "online"}, "max_daily_players": {"day", "players"}, "max_weekly_players": {"week", "players"},
 "days":  [{"day": "YYYY-MM-DD", "players", "peak_online",
            "joins": {"direct", "ipv6", "member_relay", "vpn", "failed", "refused"}}],   # last 30 UTC days, oldest first
 "weeks": [{"week": "YYYY-Www", "players"}]}                                            # last 12 ISO weeks, oldest first
```

- `online_now`: identities with an authenticated presence socket now (several sockets of one identity count once).
- A **player** is an identity whose presence socket authenticated (online features on) in that UTC day / ISO week
  (Monday-Sunday). `players` counts them once per day and once per week; the current day and week are running
  values. A player online across midnight counts for both days.
- `peak_online`: that day's highest `online_now`.
- `max_*`: all-time highs over the closed totals and the running values; on a tie the later day / week. With no
  data they name the current day / week with 0.
- Days and weeks without data are listed with zeros.

How players are counted without keeping who (Hub, 7):
- Each open period (the current UTC day, the current ISO week) gets a random 32-byte salt when its first player
  arrives, stored in `period_salts` for that period only.
- On each authentication the Hub inserts `b64u(HMAC-SHA256(salt, key id)[0..16])` into the day's and the week's set
  (`period_seen`, one `INSERT OR IGNORE` statement), unless this identity was already counted today in memory (then
  nothing is written). A repeat after a restart is ignored by SQLite (no row written).
- On the first event of a new UTC day (a socket open or frame, a statistics call; no timers), every period that is
  no longer current is closed: its row count goes into `daystats` / `weekstats` (counts only), then its hashes and
  its salt are deleted, in one transaction. The identities still online are then counted for the new day and week.
- Without the salt a hash cannot be tied to a key id, and the salt is gone when its period ends; the totals hold no
  ids, addresses or names. Point-in-time recovery (8) can bring deleted rows back for 30 days, so a reader of the
  storage could still match a key id against a period's hashes within that window.

**Sockets.** `GET` with `Upgrade: websocket`; 426 `upgrade_required` without it. Presence: 429 `too_many_sockets` (8
live from one address) or `banned`. Mailbox: header `NW-Mbox: <mailbox id b64u>` (the id never goes into the URL),
400 `bad_field` without a valid one, 429 `mbox_sockets` (16 live) or `banned`.

`GET /v1/dev/counters` exists only under `wrangler dev` with `NW_DEV=1` (load tests); production answers 404.
`NW_DEV=1` also lets a request choose its client address with `NW-Dev-IP`; production ignores that header.

## 3. Sockets and frames

### 3.1 Common

- Frames are text, one JSON object each, with a `"type"`; at most **16384 bytes**. A binary frame closes with 1003.
- Every socket has a token bucket of **10 frames, one back per second** (the auth frame counts). An empty bucket or
  an oversized frame closes with **1008** and bans for **10 minutes** (presence: the key id, or the address before
  auth; mailbox: the address, for that mailbox).
- The first server frame is `{"type":"challenge","nonce"}` (32 B). The first client frame must be `auth` (3.2, 3.3)
  within **10 s**. Wrong answer or any other frame: close 4001; too late: 4002.
- A refused frame gets `{"type":"error","code","field"?,"ref"}` (`ref` = the refused frame's type); the socket stays.
- `{"type":"resync"}` from the server: the object restarted and lost its memory (hibernation, eviction, deploy).
  Send your state again: presence, your status frame(s) and lobby row; mailbox owner, your hello. Asks are gone.
- Keep-alive: WebSocket protocol pings (`ClientWebSocket.KeepAliveInterval`, e.g. 30 s) are answered by the platform
  and are free. The exact text `{"type":"ping"}` is answered `{"type":"pong"}` by the platform's auto-response without
  running our code (for clients without protocol pings). No other app-level pings.
- Reconnect with backoff and jitter (1, 2, 4 ... 60 s, each +-50 %), so a deploy does not bring every launcher back
  in one second. After 1008 wait 10 minutes. After 4000 do not reconnect on your own (a newer window of the same
  identity took the place). After 4003 register (2.3), then connect.
- Server frame types a launcher does not know are ignored.

| Close code | Reason text | Meaning |
|---|---|---|
| 1003 | `binary` | binary frame |
| 1008 | `rate`, `too_big`, `banned` | token bucket empty, frame over 16 KiB, key or address banned |
| 4000 | `replaced` | a 4th socket of the same identity opened; this was the oldest |
| 4001 | `auth_failed`, `auth_required` | bad signature, or a first frame that is not `auth` |
| 4002 | `auth_timeout` | no `auth` within 10 s |
| 4003 | `not_registered` | the key id is not registered |

### 3.2 Presence socket (`/v1/ws/presence`)

`auth`: `{"type":"auth","key_id","sig"}` with `sig` per 1.11. Answer `{"type":"ready","server_ms","sockets"}`;
`sockets` > 1 means the identity is also open elsewhere (at most 3: a 4th closes the oldest with 4000).

Online, as friends see it: at least one socket open **and** a non-hidden status published. A socket without a
status yet reads as offline; so does "appear offline".

| Client frame | Fields | Effect |
|---|---|---|
| `status` | `body` (kind 5, 28-2048 B), `wraps` (optional: 0-100 entries, packed) | replaces your status; each online friend with an entry gets it |
| `status` | `hidden: true` (no other field) | appear offline: friends get `offline`; nothing is forwarded; invites to you are dropped |
| `status_more` | `wraps` (1-100 entries) | adds entries to your current status (above 100 friends; 200 in all) |
| `invite` | `to`, `blob` (kind 8, 28-2048 B) | forwarded only between mutual friends to a recipient who is online and not hidden; otherwise dropped, with no answer either way |
| `lobby_set` | `row` (3.4) | posts or replaces your lobby row; answer `lobby_ok {"row_id"}` |
| `lobby_clear` | - | removes your row; answer `lobby_ok {"row_id":null}` |
| `ask`, `ask_msg`, `ask_reply`, `ask_end` | 3.4 | lobby code release and password gate |

`wraps` is one b64u string: entries of `key_id(16) || wrap(60)` (76 B each, 1.7). Entries for keys that are not your
friends are dropped. Send `status` on change only, and again after `ready`, `resync` and `friends_changed` (a new
friend has no wrap until you send one). A status of more than 100 friends goes as `status` + `status_more`.

| Server frame | Fields | Meaning |
|---|---|---|
| `status` | `from`, `body`, `wrap` | a friend's status with your wrap (also sent right after `ready`, from the cache, for each online friend whose status has a wrap for you) |
| `offline` | `from` | that friend closed its last socket, went hidden, or the friendship ended |
| `invite` | `from`, `blob` | an invite |
| `friends_changed` | - | your friend list or requests changed: call `friends/list` |
| `resync` | - | 3.1 |
| `lobby_ok`, `ask`, `ask_msg`, `ask_reply`, `ask_end` | 3.4 | lobby |
| `error` | `code`, `field`?, `ref` | 3.1; codes in 5 |

The receiver of a `status` applies 1.4's `(seq, t)` rule: the cached copy it gets after `ready` may be old.
Invites: 30 per 10 minutes per identity (error `invite_limit`).

### 3.3 Mailbox socket (`/v1/ws/mbox`)

Held by the hosting launcher and by party members (friends.md A); a joining guest polls `mbox/fetch` instead.
`auth`: `{"type":"auth","key_id","sig","sign_pub","tag"?}`: 1.11's signature plus `sign_pub` (the mailbox has no
directory; any key, registration not needed). A member passes its `tag` (1.4) to get blobs addressed to it.
Answer `{"type":"ready","owner","server_ms"}`: `owner` is true when `sign_pub` owns the slot (1.9, 2.3).
Right after `ready`: the owner gets every waiting host blob (and they count as taken); a non-owner gets the live
hello (`hello`) and the waiting blobs for its tag.

| Client frame | Fields | Answer |
|---|---|---|
| `hello` | `blob` | `hello_ok` or error `slot_taken` / `mbox_rate`; refreshes or takes the slot with the socket's key |
| `put` | `to`, `blob`, `slot`? | `put_ok {"id"}` or error `mbox_rate` / `mbox_full` (as `mbox/put`) |
| `take` | - | `take_ok {"blobs"}` or error `not_owner` |

Server pushes: `blob {"id","to","blob"}` (host blobs to the owner, tagged blobs to that tag's sockets), `hello
{"owner_pub","blob"}` (to non-owners when a hello is posted), `resync`. 16 sockets per mailbox.

### 3.4 Lobby rows, asks and the gate

`lobby_set.row`, all keys required unless marked:

| Key | Type | Notes |
|---|---|---|
| `row_id` | 16 B | random per hosting session; used in the gate (1.12) and AAD kind 9 |
| `route` | `"internet"` \| `"vpn"` | `vpn`: a party on the Nightwatch VPN route (shown "VPN") |
| `pw` | bool | a password is set; then `salt` is required, else it must be absent |
| `salt` | 16 B, optional | `row_salt` of 1.12 |
| `players`, `max` | int 1-8, int 2-8 | `players <= max` |
| `build` | text 1-64 of `!`-`~` | the party build id |
| `mods` | text <= 256 | cleaned by the Worker: NFC, no control / format / private-use / unassigned code points, at most 2 combining marks in a row, whitespace collapsed, cut to 32 text elements |
| `name` | optional, `[A-Za-z0-9_-]{1,16}` | the party name (public, as on the LAN list) |
| `rand` | bool | randomized world (the world code travels only with the released code) |
| `rules` | list of <= 32 ints 0-255 | start-up rule ids |
| `area`, `phase`, `ng` | int 0-2^32-1, 0-255, 0-99 | ids the launcher maps to text |
| `sess_pub` | 65 B | the host's session ECDH key for this row |
| `sess_sig` | 64 B | `ECDSA-Sign(sign_priv, "nw-lobby-v1" \|\| row_id \|\| sess_pub)`, checked by the Worker |

A row lives while the socket that posted it is open. One row per identity (a new `row_id` replaces the old row), 2
per address, 500 in all; errors `row_taken`, `lobby_ip_limit`, `lobby_full`, `not_registered`, or `bad_field` with
`field`. Public row (in `GET /v1/lobby`): the fields above (`mods` cleaned) plus `host` (key id), `sign_pub`, `tail`
(the last 4 symbols of the host's friend code) and `since` (ms). A guest checks `sess_sig` against `sign_pub`, and
for a friend's row that `sign_pub` is the friend's.

Code release and gate: the Worker forwards between the guest's and the host's presence sockets, keyed by an ask id
(16 random bytes from the guest), and sees only sealed blobs (2048 B max).

| Frame (sender) | Fields | Delivered as |
|---|---|---|
| `ask` (guest) | `ask`, `row`, `blob` | to the row's socket: `ask {"ask","row","from","sign_pub","blob"}` |
| `ask_reply` (host) | `ask`, `blob`, `end`? | to the guest's socket: `ask_reply {"ask","blob","end"}`; `end: true` closes the ask |
| `ask_msg` (guest) | `ask`, `blob` | to the host: `ask_msg {"ask","blob"}` |
| `ask_end` (either) | `ask` | to the other side: `ask_end {"ask","code":"closed"}` |

The Worker ends an ask with `ask_end {"ask","code"}`: `no_row`, `own_row`, `ask_taken`, `ask_limit`, `gate_limit`,
`no_ask` (unknown, ended or not yours), `expired` (60 s after the ask), `gone` (the other socket closed).
Caps: asks 10 an hour per guest, 20 per address, 60 per host; `ask_msg` 10 an hour per guest and host (gate attempts).

Suggested use (launcher side; the Worker does not check it): the `ask` blob is `Seal(sess_pub, 9, row_id, guest
key_id, {"t","id","want","reply_pub"})` with a fresh `reply_pub`; host answers are `Seal(reply_pub, 9, row_id, guest
key_id, ...)`. No password: one `ask_reply` with `end: true` carries the code (and a world code). Password: the host
replies with a 32-byte nonce, the guest's `ask_msg` carries the 1.12 answer, the host waits 1 s and replies with the
code or a refusal (`end: true`), counting wrong answers itself (security 4 G).

## 4. Limits

| What | Limit | Where |
|---|---|---|
| Requests per address | 120 / 60 s; unauthenticated routes and socket opens 60 / 60 s | Worker, rate-limit binding (approximate, per location) |
| Requests per key id | 60 / 60 s | Worker, binding |
| Body | 4096 B; 8192 B on `/v1/friends/*`; depth 4 | Worker |
| Signed call window, nonce memory | +-120 s, 240 s | Worker, Hub / Mailbox |
| New identities | 5 per address per UTC day | Hub (memory) |
| Friends, pending requests | 200 per identity; 50 pending to one target | Hub (SQLite) |
| Friend requests | 10 an hour, 50 a day per sender | Hub (memory, never below the pending rows in SQLite) |
| Invites | 30 per 10 min per identity | Hub (memory) |
| Frames | 16384 B; 10 per socket, one back per second; 1008 + 10 min ban | Hub, Mailbox |
| Auth | 10 s | Hub, Mailbox |
| Presence sockets | 3 per identity (4th closes the oldest); 8 per address | Hub |
| Status | body 2048 B; 100 entries per frame; 200 in all | Hub |
| Mailbox | blobs 2048 B, 120 s, 32 live, 60 writes / min, 16 sockets | Mailbox |
| Lobby | 1 row per identity, 2 per address, 500 in all; list cached 10 s | Hub, Worker |
| Lobby asks | 10 / h per guest, 20 / h per address, 60 / h per host; 10 gate messages / h per guest and host; 60 s per ask | Hub |
| Join statistics | 30 per address per day | Hub (memory) |
| Statistics read | `STATS_TOKEN` (32+ characters); 120 / 60 s per address after the token matched | Worker |
| CPU per request | 50 ms (`limits.cpu_ms`) | platform |

All per-address and per-identity counters in memory restart when an object restarts; the SQLite caps do not.

## 5. Error codes

| Code | HTTP | Meaning | Launcher |
|---|---|---|---|
| `not_found` | 404 | unknown route, method or a query string | bug: never retry |
| `bad_json` | 400 | not UTF-8 JSON, or not an object | bug |
| `too_deep` | 400 | nesting over 4 | bug |
| `unknown_key` / `missing_key` / `bad_field` | 400 | schema (with `field` for the last two) | bug |
| `bad_content_type` | 415 | not `application/json` | bug |
| `too_large` | 413 | body over the cap | bug |
| `upgrade_required` | 426 | socket route without `Upgrade` | bug |
| `stale` | 401 | timestamp outside +-120 s (`server_ms` given) | retry once with the offset |
| `bad_sig` | 401 | bad header, key id or signature | bug or a damaged key: show an error |
| `replay` | 409 | nonce seen in the last 240 s | retry once with a new nonce |
| `not_registered` | 403 | the key is not registered | register, retry |
| `bad_dh_sig`, `exists`, `code_taken` | 400, 409, 409 | register refused | `exists`: a damaged second copy of the key; `code_taken`: make a new identity |
| `register_limit` | 429 | 5 new identities from this address today | try tomorrow |
| `bad_code`, `unknown_code` | 400, 404 | lookup | tell the player |
| `self`, `unknown_identity`, `you_blocked`, `no_request` | 400, 404, 409, 404 | friend calls | tell the player |
| `friend_cap`, `request_limit`, `target_full` | 409, 429, 429 | friend caps | tell the player |
| `slot_taken` | 409 | another key owns the hello slot | "someone else is using your party code" + New party code |
| `not_owner` | 403 | take by a non-owner | post the hello first |
| `mbox_rate`, `mbox_full`, `mbox_sockets` | 429 | mailbox caps | back off 10-30 s; host: use `take` |
| `rate_limited` | 429 | Worker binding | back off 60 s |
| `too_many_sockets`, `banned` | 429 | socket caps | back off; banned: 10 min |
| `stats_limit` | 429 | statistics cap | drop the event |
| `internal` | 500 | unexpected | back off, retry later |
| frame errors | - | `unknown_type`, `bad_field`, `missing_key`, `unknown_key`, `bad_json`, `no_status`, `too_many_wraps`, `invite_limit`, `row_taken`, `lobby_ip_limit`, `lobby_full`, `not_registered` | bug or cap |

## 6. Version policy

- The protocol version is **1**. It is carried by the URL path of every call and socket (`/v1/...`), by the
  `NW-Sig` prefix (`1.`), by the AAD version byte and by every `-v1` label of section 1. A frame belongs to the
  version of its socket's path.
- Within v1 only additive changes: new routes, new answer fields, new server frame types, new optional request keys.
  The Worker is deployed first; launchers ignore what they do not know. Because key sets are fixed, a launcher sends
  a new optional key only to a Worker that lists the feature in `GET /v1/info` (a `features` list will be added the
  first time this happens). Section 1 never changes within v1.
- A breaking change is v2: new paths next to `/v1/`, and the Worker keeps answering v1 while launchers of v1 are in
  use (at least one year after the release that moves to v2, as with a domain change; the SQLite data is shared).
- `GET /v1/info` `versions` lists what the Worker answers. A launcher whose version is not listed turns online
  features off and says that an update is needed.
- Storage only grows (`CREATE TABLE IF NOT EXISTS`, new columns with defaults); no migration drops data that an
  older launcher still needs.

## 7. Design notes (the Worker's choices)

- **One `Hub` object** (presence, friends directory, lobby, asks, join counters) instead of separate Presence and
  Directory objects: at ~1000 players one object is far below its limits (32,768 sockets, ~1000 requests / s),
  friend fan-out needs the friend edges next to the sockets, and a single SQLite keeps every friend check in one
  place. Sharding by key-id prefix is the way out if it is ever needed (friend fan-out would then cross objects).
- **`Mailbox`** objects, one per mailbox id (`idFromName(b64u(mbox))`), memory only, never storage.
- **Stored** (Hub SQLite, readable for 30 days after deletion through point-in-time recovery): `ids` (key id,
  `sign_pub`, `dh_pub`, `dh_sig`, friend code, day of registration), `edges` (owner, friend, day, the friend's
  sealed note), `reqs` (pending requests: from, to, time, sealed note), `blocks`, `joinstats` (day, outcome, count),
  `daystats` (day, players, peak online), `weekstats` (week, players), `stats_meta` (the last day checked), and for
  the current day and week only `period_salts` (period, random salt) and `period_seen` (period, salted hash of a
  key id), deleted when the period ends (2.3 stats).
  Nothing else. **Memory only**: sockets and their attachments (socket id, key id, challenge, token bucket, and the
  host's public lobby row, so a Hub that went idle lists it again on the request that wakes it), statuses,
  lobby rows, asks, mailbox blobs and hellos, nonces, and every per-address counter (addresses are map keys only,
  never in an attachment, never stored, never logged).
- **Logs**: invocation logs off (`observability.logs.invocation_logs = false`); the Worker writes one line
  `{"route","error":"internal"}` on an unexpected exception and nothing else.
- **State loss**: after a restart the objects rebuild their socket index from attachments and send `resync` at
  their first event; launchers send state again. Lost with memory: nonces (a signed call replayed within 120 s of a
  restart would run again; every signed call is idempotent), per-address counters, and the address of sockets opened
  before the restart (they no longer count toward 8 per address or 2 rows per address until they reconnect).
- **Tests**: `npm test` (Workers vitest pool: routes, objects, every "Negative (Worker)" case of security 5 that runs
  locally, state loss through `evictDurableObject`; then the vectors in Node). `npm run vectors` rewrites
  `test/vectors/js.json`. `npm run dev` + `npm run load` for the load scenarios (9).
- **Known limits of the design**: (1) a flood against one mailbox from many addresses reaches the Mailbox object on
  every request (load test: 3000 of 3000); only the zone's WAF rate rule stops it before billing. (2) A code holder
  can fill a mailbox's 16 socket places; the host then polls `take`. (3) Per-address limits trust
  `cf-connecting-ip`; CGNAT users share them (limits are sized for that).

## 8. Platform facts checked (developers.cloudflare.com, 10 Dec 2026)

Verified on the pages:
- Hibernation API: `ctx.acceptWebSocket(ws, tags?)` (max 32,768 sockets per object; tags 10 x 256 chars),
  `ctx.getWebSockets(tag?)`, handlers `webSocketMessage / webSocketClose / webSocketError`. After a short idle time
  the object is evicted from memory: in-memory state is reset and the constructor runs again at the next event.
- `ws.serializeAttachment(value)`: structured clone, **at most 16,384 bytes**, survives hibernation while the socket
  stays healthy, lost when either side closes.
- `ctx.setWebSocketAutoResponse(new WebSocketRequestResponsePair(req, res))`: request and response at most 2,048
  characters each; answered without waking the object and "will not incur additional wall-clock time, and so they
  will not be charged". Incoming protocol ping frames get automatic pongs, do not interrupt hibernation, and are not
  billed; outgoing messages are free; incoming messages bill at 20:1.
- Durable Objects (Paid): 1 M requests / month included, then $0.15 / M (HTTP, RPC sessions, WebSocket messages,
  alarms); 400,000 GB-s duration included, billed for 128 MB while active and not hibernatable; SQLite rows
  written 50 M / month included, then $1.00 / M; rows read 25 B included. Soft limit 1,000 requests / s per object;
  received WebSocket message up to 32 MiB. Validating in the Worker avoids billing invalid requests to the object.
- Workers (Paid): 10 M requests / month included, then $0.30 / M; 30 M CPU-ms included. A WebSocket upgrade is one
  request; messages routed through a Worker are not requests.
- Rate limiting binding: config `ratelimits: [{ name, namespace_id, simple: { limit, period } }]`, period 10 or 60
  s, per Cloudflare location, approximate; `env.X.limit({ key })` returns `{ success }`.
- Observability: `observability.logs.invocation_logs = false` turns invocation logs off; invocation logs would
  record the URL, method and request headers (fetch) for every request.
- Cache API: "Workers deployed to custom domains have access to functional `cache` operations"; `Set-Cookie`
  responses are never cached; `stale-while-revalidate` unsupported with `cache.put`.
- `workers_dev = false`, `preview_urls = false` and `routes: [{ pattern, custom_domain: true }]` are wrangler keys;
  `limits.cpu_ms` sets the CPU cap (Standard usage model).
- The vitest pool package was renamed `@cloudflare/vitest-plugin` (the old `@cloudflare/vitest-pool-workers` says
  it gets no updates); `evictDurableObject(stub)` hibernates sockets and resets memory (used for the state-loss
  tests).

Not verified (no page states it): whether WAF-blocked requests are billed; .NET `ClientWebSocket` keep-alive frame
type under Proton; how long an idle object stays in memory before it hibernates (the objects use no timers, so
they never block hibernation; the 10 s auth deadline is enforced at the next event); whether production caps
PBKDF2 iterations in WebCrypto (local workerd ran 600,000; the Worker never runs PBKDF2); that the Cache API works
in production on `api.nightwatchlauncher.com` (documented for custom domains; checked here only under
`wrangler dev`).

## 9. Load test and cost

`npm run dev`, then `NW_BASE=http://127.0.0.1:<port> npm run load -- 1000` (one PC, 10 Dec 2026, two runs with the same counts; Worker = requests
the Worker answered; DO = Durable Object calls the Worker made; frames = presence frames into / out of the Hub):

| Scenario | Result | Worker | DO | Frames in / out |
|---|---|---|---|---|
| register 1000 identities (5 per address) | 1000 x 201 | 1000 | 1000 | - |
| friend graph: 3000 requests + 3000 accepts | 6000 x 200 | 6000 | 6000 | - |
| 1000 presence sockets open and authenticate | 1000 ready | 1000 | 1000 | 1000 / 0 |
| 1000 initial statuses (6 friends each) | 6000 delivered | 0 | 0 | 1000 / 6000 |
| 1000 status changes over 60 s (~17 / s) | 6000 delivered | 0 | 0 | 1000 / 6000 |
| 1000 `{"type":"ping"}` keep-alives | 1000 pongs | 0 | 0 | 0 / 0 (auto-response) |
| 5000 junk requests from one address (~350-550 / s, the PC's limit) | 60 x 400, 4940 x 429 | 5000 | **0** | - |
| 1000 valid mailbox puts from one address | 32 x 200, 968 x 429 | 1000 | 60 | - |
| 3000 writes to one mailbox from 3000 addresses | 32 x 200, 2968 x 429 | 3000 | **3000** | - |
| 200 sockets from one address | 8 accepted | 200 | 60 | - |
| lobby flood: 100 identities on one address | 8 sockets, 2 rows | 100 | 60 | 16 / 0 |
| lobby cap: 600 hosts on own addresses | 500 rows, 100 `lobby_full`; list 277 KB | 601 | 601 | 1200 / 0 |
| lobby list read 100 times | all from the cache | 100 | **0** | - |
| one join through a mailbox (guest polls 2 s for 30 s) | host got the guest's blob | 19 | 19 | - |

Player statistics (`npm run load -- 100`, 10 Dec 2026, columns `stat_inserts` / `stat_rows` of the load output):
100 sockets authenticating = 100 insert statements, 200 rows (a day and a week row each); the same 100 identities
reconnecting that day = 0 statements. After a Hub restart a repeat runs its statement but SQLite writes no row
(checked in `test/stats.test.js`).

The 5000 requests / s of the plan were not reachable from one PC (~350-550 / s); what matters held: rejected junk never
reached an object, and one address could not get past 60 object calls a minute.

**Monthly model, 1000 daily players** (2 launcher sessions, 2 joins, 20 status changes, 5 minutes on the Join page
and 2 join-statistics events per player-day):

| Per player-day | Worker | DO (billed) |
|---|---|---|
| 2 presence sockets + 2 `friends/list` | 4 | 4 |
| ~25 frames in (auth, statuses, invites, resync answers) at 20:1 | 0 | 1.3 |
| 2 joins (19 each, measured) + the host's mailbox socket and frames | 42 | 42 |
| Join page: 20 lobby reads (cache misses at most) | 20 | <= 20 |
| 2 join statistics, ~1 friend call | 3 | 3 |
| Player statistics (counted inside the auth frame above) | 0 | 0 |
| **Total** | **~69** | **<= ~70** |

x 1000 players x 30 days = ~2.1 M Worker requests (10 M included: $0) and <= ~2.1 M DO requests (1 M included,
then $0.15 / M: <= $0.17). Duration: the objects keep no timers and use hibernatable sockets, so they are billed
only while handling events; even a Hub awake all month is 128 MB x 2.6 M s = 324,000 GB-s, inside the 400,000
included. SQLite: registrations, friend changes and ~60,000 join-statistics rows a month; player statistics write
one day row per player-day and one week row per player-week (the identity's first socket that day; later sockets
that day write nothing), deleted again when the period ends (deletes count as rows written), plus one row each
time a day's peak rises and three at each day's close: at 1000 daily players about 30,000 + 30,000 day rows, ~25,000
week rows (if ~3000 play in a week) and <= ~6000 peak rows, ~0.1 M a month in all, far inside the 50 M included.
CPU: two HMACs per player-day. Reads of `GET /v1/stats` are one Worker request and one object call each (owner only).
CPU: well inside the 30 M CPU-ms included. **Total: about $5.2 / month** (the $5 minimum plus cents); 5000 daily
players would be about $6.5.

What could cost more: a sustained flood. The Worker rejects it cheaply but every request is still a billed Worker
request: 100 requests / s for a month is ~259 M requests, ~$75. A flood against one mailbox from many addresses
also reaches the Mailbox object (~$39 more at 100 / s). Guards: the zone's WAF rate rule (blocked before the
Worker), the billing notifications, and these counters.

## 10. Launcher payloads (inside the sealed blobs; the Worker never sees them)

The launchers' side of the mailbox (`Core/Online/MailboxLogic.cs`, `MailboxSessions.cs`). Every plaintext has exactly
the keys named (plus `t` and `id`, 1.4); a receiver refuses any other key, a missing key or a wrong type.

| Blob | From -> to | Seal | Plaintext |
|---|---|---|---|
| host hello | host -> mailbox (`hello` frame on its socket, or `mbox/hello`) | outer only | 1.9; posted again every 60 s and after `ready` / `resync` |
| guest code | guest / member -> `"host"` (`mbox/put` with one `slot` per join) | kind 2 to the hello's `sess_pub` | `guest_code` (the game's BBG1 code, or its BBG6 one when it has none), `j` (65 B: the per-join key J), optional `guest_code6` (a BBG6 code beside a BBG1 one), optional `member: true` (sent once on entering the party, then on a change or every 5 min) |
| relay candidates | host -> the guest's tag (`mbox/put` with a slot per guest) | kind 3 to J, recipient = tag | `relay`: 1-4 BBG1 codes of members (newest first; at most 3 answers per guest per 10 min, only when the set changed) |
| to the host (piece F) | guest / member -> `"host"` (`mbox/put`, one slot per purpose) | kind 10 to the hello's `sess_pub` | `type` (`join`: a failed guest asks for the move; `follow` / `stay`: a member's answer to a move), `ref` (16 B: a join request's random id, or the move id answered), `name` (the sender's display name, cleaned), `j` (65 B: the sender's per-join key J; a join request makes a fresh one) |
| party message (piece F, come along) | host -> one tag (`mbox/put` with a slot per tag and type) | kind 4 to J, recipient = tag | `msg` (b64u of the JSON message below, at most 1100 B), `sig` (64 B: ECDSA by the host's `sign_priv` over `"nw-pmsg-v1"`, mbox, tag, `u64be(t)`, `id`, `msg`, concatenated) |

Only the host learns J (it travels inside the kind-2 seal), so a kind-3 blob that opens under J came from the host. The
host hands each distinct guest code to its game once per hosting session (`add_guest_code`, comma-joined batch, written
only after the game has read the previous command), at most max players + 4 distinct codes per 60 s. Who is a member is
the host's game's word, never the sender's (review S1): the host's party_status.json lists each connected member's link
address (`members[].addr`), and a sender is a member when one of its codes is at such an address (IPv4 exactly, IPv6 by
its /64), each game member once, the sender heard first winning an address. Only members are relay candidates and get
host-signed party messages; `member: true` is a repost marker only (a member's repost updates its relay candidate). The guest polls `mbox/fetch` every 2 s while its link is not up and
holds a mailbox socket with its tag once in the party. A member that relays does not need the guest's code from its own
launcher: the host's game forwards every code it was given to the members over the party link (`kRelayPunchEvent`,
`party_netroute.cpp` HostPunched), and they punch towards it.

Piece F (friends.md F; `Core/Online/Move/`). The signed message `msg` has exactly its type's keys: `{"type":"move","ref",
"host"}` (the party moves to the Nightwatch VPN; to a waiting guest it means the host said yes), `{"type":"code","ref",
"code"}` (the host's VPN party code: a BBP3 code or `ip:port` that must point into the tunnel /22), `{"type":"stay","ref"}`
(Keep playing, or the host's move failed), `{"type":"come_along","ref","host","target","party"[,"target_key"]}` (`party`:
the new host's status object, schema of 1.7, hosting with a code; `target_key`: that host's key id, 16 B, which the member's
join then expects to answer the new party's mailbox, as a join from the friends list does) and
`{"type":"no_room","ref","host","target"}`. A receiver opens it
with its J, then checks `sig` against the host key it pinned at the join (the hello it trusted) and drops anything that
does not verify, unseen; the 1.4 age and id rules apply to the outer `t` / `id`. The host takes at most 5 join requests a
minute per party and asks its player at most once per 30 s (requests in between join that question); it posts the code
again every 30 s for 10 minutes (a tag blob lives 120 s). Only the host learns a join request's J (it is sealed to the
hosting session's key), so its answers reach that guest alone.

The guest keeps its join request going until the host answers: the same `ref` (and J) is posted again into the same slot
every 20 s while its restarted game waits on the title (60 s; then the game plays alone) and every 30 s while it plays
alone, for as long as that game runs. A repost is a delivery retry, not a new request: the host drops a `ref` it has seen
(before the rate count), so its player is asked once per request; a host that restarted its hosting session may ask again.
`move` or `code` ends the reposts, and so does `stay`, the guest closing its game, or its launcher closing. A `code` that
reaches a guest playing alone restarts its game into the join (after a notice in game); `stay` never quits the guest's
game. Message kinds and keys are unchanged; the Worker sees only more `mbox/put` calls (at most 3 a minute per waiting
guest, under the mailbox's 60 writes a minute).
