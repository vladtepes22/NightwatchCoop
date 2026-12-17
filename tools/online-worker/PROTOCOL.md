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
| 4 | host-signed party message (come along) sealed per member | mailbox id | member tag |
| 5 | friend status body (content key) | sender key_id | zeros |
| 6 | friend status content-key wrap | sender key_id | friend key_id |
| 7 | friend request / accept note (name) | sender key_id | recipient key_id |
| 8 | invite | sender key_id | recipient key_id |
| 9 | lobby channel (code release, password gate) | row id | guest key_id |
| 10 | join request (the Nightwatch VPN move of launchers before the relay; none send it now) | mailbox id | zeros |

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
`server_ms` so a skewed launcher retries once with an offset (a launcher takes an offset of at most 48 hours: a
wrong time zone, a date one day off; further off it keeps its own clock, says so in its log and stays `stale`).
Nonces remembered 240 s; a repeat is 409. The call
also carries the header `NW-Pub: <sign_pub b64u>` (2.2), so the Worker can verify before it asks the Hub anything.

### 1.11 WebSocket challenge

First frame from the server: `{"type":"challenge","nonce": b64u(32 B)}`. Answer:
`{"type":"auth","key_id","sig"}` with `sig = ECDSA-Sign(sign_priv, "nw-ws-v1" || nonce || key_id)`; 10 s deadline;
nothing else is accepted before it.

### 1.12 Password gate (lobby)

`K_pw = PBKDF2(UTF-8 NFC(password), salt = "nightwatch/gate/v1" || row_salt(16), 600000, 32)`;
`answer = HMAC-SHA256(K_pw, "nw-gate-v1" || nonce(32) || guest key_id || row_id(16))`. Compared in fixed time.

### 1.13 Registration work

A new identity pays for its place with a proof of work (review, second pass P1: without it a few hundred sources
could use up the day's 2000 new identities and lock every new player out until 00:00 UTC):

```
work = SHA-256("nw-pow-v1" || key_id(16) || u32be(day) || n(8))
```

`day` = the server's Unix time in whole days (`floor(ms / 86,400,000)`, the UTC day), `n` = 8 bytes the launcher
chooses (a counter). The work shows **b bits** when the first `b` bits of `work` are zero (most significant bit of
byte 0 first). It is bound to one key id (it registers that identity and no other; one identity registers once) and
to one UTC day (it cannot be kept for later: valid on its day and for the first 10 minutes of the next, so a
launcher that started at 23:59:59 is not refused at 00:00:01). The bits asked are **18** to start with and rise with
the identities already made that UTC day (4, "Registration work"); both numbers are the Worker's (`src/limits.js`)
and reach the launcher in the refusal, so they change with a deploy and no launcher update. A launcher does up to
32 bits and treats more as "try later".

How it runs (2.3 register): a launcher registers without work first. A key the Worker knows is answered as always;
a new one gets **428** `pow_required` with `"pow":{"bits":b,"day":d}`. The launcher searches an `n` (on background
threads, below normal priority; expected `2^b` hashes) and repeats the call with `"pow":{"day":d,"n":<b64u 8 B>}`.
If the Worker meanwhile asks more (the day filled up, or midnight passed) it answers 428 again with the new
numbers; the launcher repeats this up to three times in one attempt. Work whose answer was lost on the way is kept
in memory and sent again at the next attempt if the day and the bits still fit.

Checks, in order: the Worker counts the zero bits (one SHA-256 over 37 bytes, from the key id in `NW-Sig`) before
any signature check and refuses less than the floor at once; the signature checks follow (so the key id is the
caller's); the Hub then refuses, before any write, work for another day or with fewer bits than it asks at this
moment. A call without `pow` costs what every other signed call from an unknown key costs (two signature checks and
one Hub read) and stores nothing.

What it does and does not do: the cost is per identity and unnoticed at the floor (measured over 50 runs on a 16-thread desktop: median 30 ms with 8 threads,
54 ms with one, worst 349 ms; about 0.2 s expected, 0.8 s at the tail, on one slow core at 1.5 M hashes / s; the last places of a busy day cost a slow PC minutes,
in the background). A flood pays the same per identity: filling a day (2000) is about 10^11 hashes, some CPU-hours on
a desktop where it was free before. SHA-256 is cheap on graphics cards (billions a second), so this does not stop a
determined attacker with one; it stops scripts and makes the day's last places the dearest. The day number is
public, so work for a coming day can be made ahead at the same cost; binding it to a value only the server knows
would need a secret or stored state and would not raise the cost. The stored ceiling (2.3) stays behind all of it.

## 2. HTTP

### 2.1 General rules

- Base URL: `https://api.nightwatchlauncher.com` (built-in default). The update check may name another base inside
  the project's domain: a line `<!-- nw-online-server: https://host -->` in the GitHub release notes, used from the
  launcher's next start. The launcher takes it only when it is `https`, on the default port, and the host is
  `nightwatchlauncher.com` or a name under it; anything else is refused with one log line and the address in use
  stays (the same rule is applied again to the saved address at every start). `BB_ONLINE_SERVER` in the launcher's
  environment is the developer's switch and is not bound to the domain: any `https://` base, or `http://` for a
  loopback host (tests; the end-to-end test modes pass their `http://127.0.0.1:<port>` directly). Local:
  `npm run dev` serves `http://127.0.0.1:<port>`.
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

The Worker checks, in order: header forms; on `register` with `pow`, the work's bits against the floor (1.13, else
**428** `pow_required`); `|now - ts| <= 120 s` (else **401** `stale` with `server_ms`);
`key_id == SHA-256(NW-Pub)[0..16]` and the signature over 1.10's message with `path` = the URL path (else **401**
`bad_sig`); the per-key rate limit; then the Hub checks the nonce (**409** `replay`), that the key is registered
with this `sign_pub` (**403** `not_registered`; not for `register`) and its nonce memory (**429** `rate_limited` when
full), and only then records the nonce (`register`: once the identity exists). The signed body bytes are exactly the
bytes sent. Launcher rules: a fresh random nonce per call, never reused; on `stale` set `offset = server_ms - local_ms`
and retry once with `ts = local_ms + offset` and a new nonce; on `replay` retry once with a new nonce; on
`not_registered` call `register`, then retry.

### 2.3 Routes

| Route | Auth | Body | Answer |
|---|---|---|---|
| `GET /v1/info` | none | - | `{"versions":[1],"server_ms"}` |
| `POST /v1/id/register` | signed | `{"dh_pub","dh_sig","pow"?}` | 201 `{"key_id","code","existing":false}`; 200 the same with `true`; 428 `{"error":"pow_required","pow":{"bits","day"}}` |
| `POST /v1/id/lookup` | signed | `{"code"}` | `{"key_id","sign_pub","dh_pub","dh_sig"}` |
| `POST /v1/friends/list` | signed | `{}` | `{"friends","incoming","outgoing","blocked"}` |
| `POST /v1/friends/request` | signed | `{"to","note"}` | `{"state":"pending"\|"friends"}` |
| `POST /v1/friends/accept` | signed | `{"from","note"}` | `{"state":"friends"}` |
| `POST /v1/friends/notes` | signed | `{"notes":[{"to","note"}]}` | `{"updated"}` |
| `POST /v1/friends/decline` | signed | `{"from"}` | `{}` |
| `POST /v1/friends/remove` | signed | `{"key_id"}` | `{}` |
| `POST /v1/friends/block` | signed | `{"key_id"}` | `{}` |
| `POST /v1/friends/unblock` | signed | `{"key_id"}` | `{}` |
| `POST /v1/mbox/put` | none | `{"mbox","to","blob","slot"?}` | `{"id"}` |
| `POST /v1/mbox/fetch` | none | `{"mbox","tag"}` | `{"hello","blobs"}` |
| `POST /v1/mbox/hello` | owner | `{"mbox","owner_pub","ts","nonce","sig","blob"}` | `{}` |
| `POST /v1/mbox/take` | owner | `{"mbox","owner_pub","ts","nonce","sig"}` | `{"blobs"}` |
| `GET /v1/lobby` | none | - | `{"rows","server_ms"}` (cached 10 s) |
| `POST /v1/relay/host` | owner | `{"mbox","owner_pub","ts","nonce","sig"}` | `{"relay": null}` or `{"relay":{"addrs","token","exp"}}` (11) |
| `POST /v1/relay/guest` | none | `{"mbox"}` | the same (11) |
| `POST /v1/stats/join` | none | `{"outcome"}` | `{}` |
| `GET /v1/stats` | `Authorization: Bearer <STATS_TOKEN>` | - | `{"server_ms","online_now","max_online","max_daily_players","max_weekly_players","days","weeks"}` (private, never cached) |
| `POST /v1/admin/broadcast` | `Authorization: Bearer <BROADCAST_TOKEN>` | a signed broadcast, or `{"clear":true}` / empty | `{"sent"}` (12; private: 404 like an unknown route without the token) |
| `GET /v1/ws/presence` | socket (3.2) | - | 101 |
| `GET /v1/ws/mbox` + `NW-Mbox` header | socket (3.3) | - | 101 |

**register.** `dh_sig` must verify (1.1) against `NW-Pub` (else 400 `bad_dh_sig`). The same `sign_pub` with the same
`dh_pub` again answers 200 `existing: true` (safe to repeat, and never needs work); with another `dh_pub` 409
`exists`; another key whose 80-bit code is already taken 409 `code_taken`; 429 `register_limit` for the 6th new
identity from one source (an IPv4 address or an IPv6 /56, 4) in a UTC day, and for every new identity once 2000 were
made that UTC day in all (about twice the whole expected player base of ~1000 a day: a launch-day wave fits; past it
new players wait until 00:00 UTC, known keys still answer 200). A new identity that passed those limits needs work
(1.13): `pow` = `{"day": <integer>, "n": <b64u 8 B>}`; without it, for another day than the server's, or with fewer
bits than asked now, 428 `pow_required` with `pow` = `{"bits","day"}` and nothing is written (the limits are told
first, so no launcher works for a place it cannot get). A launcher sends `pow` only after such a refusal (which also
tells it that this Worker knows the key, 6). A launcher from before the work (the first test package) keeps working
with an identity it registered already; it cannot register a new one. A launcher registers once, at the first start with online features on, before its first
socket. An identity that made no signed call and opened no presence socket for 12 full calendar months is deleted
with its friend edges, requests and blocks (its launcher's next call gets `not_registered` and registers again, as a
new identity without friends).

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
(you have 200 friends), 429 `request_limit` (10 an hour, 50 a day; or the 4th new request to `to` from one source in a
day), 429 `target_full` (`to` has 50 pending, or you are younger than 7 days and 10 of its pending requests already
come from identities younger than 7 days). A pending request expires 30 days after it was sent (removed within a
minute of that). These keep a handful of fresh identities from holding a target's list full.

**friends/accept.** 404 `no_request` without a pending request from `from`; 409 `friend_cap` when either side has
200. **decline** always answers `{}`. **remove** drops both edges and any request between the two. **block** does
the same and stores the block (400 `self`, 404 `unknown_identity`); **unblock** deletes it. Online parties get
`friends_changed` (both sides) and `offline` (removed / blocked pairs) on their presence sockets.

**friends/notes.** The caller's new notes for friends, sent by its launcher after a rename (and for a friendship whose
note still carries an older name): at most 32 entries a call, each `{"to": key id, "note"}` with a note as above. The
note replaces the one `to`'s `friends/list` returns for the caller, so `to` reads the caller's current name while the
caller is offline or appears offline (online, the status carries it). Entries whose `to` is not a friend are skipped;
`updated` counts the rest. No frame is sent to anyone. 429 `note_limit` past 30 calls an hour. A launcher shows the
newer of a friend's note and the name of the last status it saw (the note's `t` against the status's `t`).

**mbox/put.** `to` is `"host"` or a tag (1.4). `blob` is the outer layer (kind 1, 1.8). `slot` (optional, 16 random
bytes the sender keeps per purpose, e.g. one per join attempt) replaces that slot's live blob instead of adding one,
so a sender re-posting every ~20 s holds one place (a slot belongs to the source that made it). A host blob is
pushed to the owner's mailbox sockets and, once sent to one, removed; otherwise it waits for `take` or for its 120 s.
Errors: 429 `mbox_rate` and 429 `mbox_full`, by the mailbox budgets of 4 (per source 20 writes a minute and 8 live
blobs; 60 guest writes a minute in all, past which a source with fewer than 4 writes this minute still gets in, up
to 120; 64 guest blobs; the owner's socket has its own 60 writes and 32 blobs).

**mbox/fetch.** `hello` is `{"owner_pub","blob"}` of the live hello or null; `blobs` are `[{"id","blob"}]` addressed to
`tag` (not removed: they expire 120 s after their last put). A joining guest polls this every ~2 s until it is in.

**mbox/hello, mbox/take.** "owner" auth = 1.9's `owner_pub` + `sig` over `"nw-mbox-own-v1" || mbox || u64be(ts) ||
nonce` in the body; the Worker checks the window (401 `stale`) and the signature (401 `bad_sig`), the mailbox the
nonce (409 `replay`), then that the call is allowed (hello: the slot is the caller's or free; take: the caller owns it),
then its nonce memory (**429** `rate_limited` at 2000 live, no live nonce dropped), and only then records the nonce,
so calls from keys that do not own the slot leave nothing in its memory. hello: 409 `slot_taken` while another key owns the slot (the live hello's key, or the key of
an open owner socket) or while the slot is reserved for another key (below); a hello lives 120 s after its last
post, and as long as its owner holds a mailbox socket. The owner's hellos have their own budget (12 a minute) and
never count against the guests' writes, so a flood of puts cannot crowd out the host's refresh. take: answers and
removes the waiting host blobs; 403 `not_owner` for any other key or when nobody owns the slot.

Grace period: when a hello lapses, the slot stays reserved for its key for **10 minutes**; only that key may post a
hello (or come back on a socket as owner) in that time, so whoever holds the code cannot take the slot in the gap of a
launcher or game restart, a crash relaunch, a short sleep or a deploy (sockets close at a deploy; launchers return
within ~90 s by their backoff). The reservation is the one thing a Mailbox stores: `{h, until}` with
`h = SHA-256("nw-resv-v1" || mbox || owner_pub)[0..16]`, written when a key takes the slot and again at most every 5
minutes while it is live, so it survives a deploy or an eviction (after a restart the grace is at least 5 minutes);
an alarm deletes it when it ends. The hash cannot be tied to an identity without the mailbox id, which needs the
party code. A slot nobody ever held is still first come, first served (after a deploy too, if its owner never posted:
the host's launcher posts its hello again at once when its socket drops).

**lobby.** `rows` are the public rows of 3.4. The answer may be up to 10 s old. Fetch it about every 15 s, only
while the Join page is open.

**stats/join.** `outcome`: `direct`, `ipv6`, `member_relay`, `relay` (the relay of last resort, 11), `vpn` (launchers before the relay; none send it now), `failed` or `refused`. One call per finished
join attempt (how it ended), nothing else: no identity, no party. 429 `stats_limit` past 30 a day from one address
(an IPv4 address or IPv6 /64). The Worker also holds one budget for all clients (`RL_GLOBAL` key `join`, 60 a minute
per Cloudflare location; legitimate use is ~2 a player-day), answering 429 `rate_limited` past it without calling the
Hub. The Hub counts in memory: a (day, outcome) count is written at once when its last write is a minute old, else
at the next call after that minute, at a statistics read or on a new day: at most one row write a minute per outcome
whatever the call rate; a restart of the Hub loses at most the last minute's counts.

**stats** (private; replaces the public `GET /v1/stats/joins` of 10 Dec, which now answers 404). Readable only with
`Authorization: Bearer <token>`, where the token is the Worker secret `STATS_TOKEN` (or `STATS_TOKEN_IOSEFKA`, the clinic bot's own, revoked alone by deleting it) (`wrangler secret put
STATS_TOKEN`, at least 32 characters, e.g. `openssl rand -base64 33`; never in the repo; `.dev.vars` for `npm run
dev`). Player counting needs a second secret, `STATS_SALT_KEY` (at least 32 characters, made the same way, never in
the repo; never changed within a week, or that week's count mixes two keys and runs high). The Worker compares SHA-256
of both tokens in constant time before anything else: a missing or wrong token, another scheme, or a missing (or
shorter) `STATS_TOKEN` or `STATS_SALT_KEY` answers exactly like an unknown route (**404** `not_found`, no rate-limit
answer, no object call). Without `STATS_SALT_KEY` the Hub counts no players at all. Reader: `NW_STATS_TOKEN=<token> npm run stats` (`scripts/stats.mjs`; server from
`NW_ONLINE_SERVER`, default the base URL). Answer:

```
{"server_ms", "online_now": n,
 "max_online": {"day", "online"}, "max_daily_players": {"day", "players"}, "max_weekly_players": {"week", "players"},
 "days":  [{"day": "YYYY-MM-DD", "players", "peak_online",
            "joins": {"direct", "ipv6", "member_relay", "relay", "vpn", "failed", "refused"}}],   # last 30 UTC days, oldest first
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

How players are counted without a list of who (Hub, `src/stats.js`; review S6 of 10 Dec replaced the stored salt and
the per-player hash rows of the first version, whose tables are dropped at start-up):
- Each open period (the current UTC day, the current ISO week) is one HyperLogLog sketch: 16,384 one-byte registers
  in one row of `period_sketch (period, regs)`.
- The period key is `HMAC-SHA256(STATS_SALT_KEY, "nw-stats-v1|" || period)` (period = `d:YYYY-MM-DD` or
  `w:YYYY-Www`), derived in memory and never stored. On each authentication, unless this identity was already counted
  today (memory), the Hub computes `m = HMAC-SHA256(period key, key id)` for the day and the week: register
  `idx` = the first 14 bits of `m`, `rank` = 1 + the leading zero bits of `m[4..12]`; the register becomes
  `max(register, rank)`, and only a register that rose is written (one statement for the changed rows). A repeat
  after a restart sets nothing higher and writes nothing.
- The estimate: standard HyperLogLog with the linear-counting correction below 2.5 x 16,384; standard error about
  0.8 %, and with few players (no two in one register) the exact count.
- On the first event of a new UTC day (a socket open or frame, a statistics call; no timers), every period that is
  no longer current is closed: its estimate goes into `daystats` / `weekstats` (counts only) and its sketch row is
  deleted, in one transaction. The identities still online are then counted for the new day and week.
- What a reader of the storage gets: counts, and the open periods' registers. Without `STATS_SALT_KEY` the registers
  cannot be tied to any key id. With the secret too, one could test a known key id against a sketch it can read (the
  open periods, and closed ones for 30 days through point-in-time recovery, 8) and learn "certainly not counted" or
  "maybe counted" (at 1000 players about 6 % of the registers are set, so a match is no proof). No row per player
  exists at any time. Trade-off: counts are estimates, and the secret must stay the same across a week.

**Sockets.** `GET` with `Upgrade: websocket`; 426 `upgrade_required` without it; **403** `origin_refused` when the
request carries an `Origin` header (browsers always send one on a WebSocket upgrade and sockets have no CORS, so
without this any web page could open sockets from its visitors' browsers; the launcher's `ClientWebSocket` sends
none). Presence: 429 `too_many_sockets` (8 live from one address: an IPv4 address or an IPv6 /64). Mailbox: header
`NW-Mbox: <mailbox id b64u>` (the id never goes into the URL), 400 `bad_field` without a valid one, 429
`mbox_sockets` (18 open, or 4 from one source) or `banned`.

`GET /v1/dev/counters` exists only under `wrangler dev` with `NW_DEV=1` (load tests); production answers 404.
`NW_DEV=1` also lets a request choose its client address with `NW-Dev-IP`; production ignores that header.

## 3. Sockets and frames

### 3.1 Common

- Frames are text, one JSON object each, with a `"type"`; at most **16384 bytes**. A binary frame closes with 1003.
- Every socket has a token bucket of **10 frames, one back per second** (the auth frame counts). An empty bucket or
  an oversized frame closes with **1008**; after `auth` it also bans for **10 minutes** (presence: the key id;
  mailbox: the socket's source, for that mailbox). Before `auth` only that socket closes: the sender is unknown (a
  page in a visitor's browser, a CGNAT neighbour), so no address is ever banned.
- The first server frame is `{"type":"challenge","nonce"}` (32 B). The first client frame must be `auth` (3.2, 3.3)
  within **10 s**. Wrong answer or any other frame: close 4001; too late: 4002.
- A frame whose handling waits (a signature or hash check: `auth`, `lobby_set`, a mailbox `hello`) changes nothing
  if its socket closed in the meantime: no presence, no lobby row, no hello for a socket that is gone.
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
| 4004 | `mbox_sockets` | mailbox: the 16 non-owner places are taken (closed right after `auth`; reconnect with backoff) |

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
| `invite` | `to`, `blob` (kind 8, 28-2048 B) | forwarded only between mutual friends to a recipient who is online and not hidden; otherwise dropped. Answered with `invite_ack` either way (12 Dec 2026), which says only whether it was handed on |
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
| `invite_ack` | `delivered` | your `invite` was handed to the friend's socket (`true`) or dropped (`false`: offline, hidden, not mutual friends; which is not said). The launcher sends a dropped one once more, then tells the player |
| `friends_changed` | - | your friend list or requests changed: call `friends/list` |
| `online` | `n` | players online: the stats' `online_now` (identities with an authenticated presence socket, one per identity, "appear offline" included), as the Worker last published it. Sent right after `ready`, then to every socket when the number changed, at most once a minute, and only while the object handles some event anyway; a socket that authenticates while no other identity is open (the shown number was 0, or only its own identity is here) gets the live number at once, so a lone player never reads 0 or an old higher number (no timer: it never wakes a sleeping object; a launcher may see a number up to a minute old, or older after a quiet spell) |
| `resync` | - | 3.1 |
| `broadcast` | `msg` | the owner's broadcast (12), or `null` when it was cleared: after `ready` while one is current, and to every socket when it is set or cleared |
| `lobby_ok`, `ask`, `ask_msg`, `ask_reply`, `ask_end` | 3.4 | lobby |
| `error` | `code`, `field`?, `ref` | 3.1; codes in 5 |

`online` costs no request: it is a frame out of an event the Hub already runs (billed at the 20:1 frame ratio like any
other, section 9). A launcher shows `n` while its presence socket is up and drops it when the socket closes.

The receiver of a `status` applies 1.4's `(seq, t)` rule: the cached copy it gets after `ready` may be old.
Invites: 30 per 10 minutes per identity (error `invite_limit`).
An invite's plaintext (launcher only; the Worker sees the blob's length) is the party's hosting status with `code` and
`password` (`Invites.cs`). A guest of someone's party may invite its own friends to that host's party: its invite adds
`hk` (b64u of the host's 16-byte key id, which the guest's own join pinned) and `name` is the host's; the invited join
then expects that key, not the sender's, to answer the party's mailbox (`GuestInvites.cs`). A launcher that does not
know `hk` pins the sender and its join fails closed (the host's hello is not the sender's).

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
{"owner_pub","blob"}` (to non-owners when a hello is posted), `resync`. Places: 16 for non-owners; the door takes 18
open sockets (2 kept for the owner, who is known only after `auth`) and at most 4 from one source; a non-owner that
authenticates when 16 non-owners are in is closed with 4004. `owner` in `ready` is also true for the key the slot is
reserved for (2.3, grace period). The owner's `hello` frames count against its 12 hellos a minute, its `put` frames
against its own 60 writes and 32 blobs.

### 3.4 Lobby rows, asks and the gate

`lobby_set.row`, all keys required unless marked:

| Key | Type | Notes |
|---|---|---|
| `row_id` | 16 B | random per hosting session; used in the gate (1.12) and AAD kind 9 |
| `route` | `"internet"` \| `"vpn"` | launchers send `internet`; `vpn` was a party on the Nightwatch VPN route (launchers before the relay; none send or show it now) |
| `pw` | bool | a password is set; then `salt` is required, else it must be absent |
| `salt` | 16 B, optional | `row_salt` of 1.12 |
| `players`, `max` | int 1-8, int 2-8 | `players <= max` |
| `build` | text 1-64 of `!`-`~` | the party build id |
| `mods` | text <= 256 | cleaned by the Worker: NFC, no control / format / private-use / unassigned code points, at most 2 combining marks in a row, whitespace collapsed, cut to 32 text elements |
| `name` | optional, `[A-Za-z0-9_-]{1,16}` | the party name (public, as on the LAN list) |
| `rand` | bool | randomized world (the world code travels only with the released code) |
| `rules` | list of <= 32 ints 0-255 | start-up rule ids (launcher `LobbyRows.RuleIds`: 1-7); 8 = the host allows invasions (a row with it gets an Invade button: without a password the code is released as for Join, with one the invader's launcher sends an invade request, below) |
| `area`, `phase`, `ng` | int 0-2^32-1, 0-255, 0-99 | ids the launcher maps to text |
| `sess_pub` | 65 B | the host's session ECDH key for this row |
| `sess_sig` | 64 B | `ECDSA-Sign(sign_priv, "nw-lobby-v1" \|\| row_id \|\| sess_pub)`, checked by the Worker |

A dungeon host's `area` is `0x1d000000` (Chalice Dungeons, area 29) with the chalice's goods id in the low 24 bits (e.g. `0x1d001841` = 6209) when the host's game knows it; launchers that do not know the ids show "Chalice Dungeons". No field and no Worker rule is involved.

A row lives while the socket that posted it is open. One row per identity (a new `row_id` replaces the old row), 2
per address, 500 in all; errors `row_taken`, `lobby_ip_limit`, `lobby_full`, `not_registered`, or `bad_field` with
`field`. Public row (in `GET /v1/lobby`): the fields above (`mods` cleaned) plus `host` (key id), `sign_pub`, `tail`
(the last 4 symbols of the host's friend code; the first launchers require exactly these 4) and `since` (ms). A
launcher shows a host's tag as the last **8** symbols of the friend code (`#XXXX-XXXX`, 40 bits: a look-alike row with
the same name and tag takes about 10^12 key pairs), which it derives from `sign_pub` itself; it accepts a `tail` of 4
to 16 symbols that ends that code and shows none of it. A guest checks `sess_sig` against `sign_pub`, and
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
Caps: asks 10 an hour per guest, 20 per address, 60 per host, and 4 per source and host (so 15 sources are needed to
use up a host's 60, not 6 identities); `ask_msg` 10 an hour per guest and host and 4 per source and host (gate
attempts: 8 sources to reach the 30 wrong answers after which the host's launcher closes its gate, not 3 identities).

Suggested use (launcher side; the Worker does not check it): the `ask` blob is `Seal(sess_pub, 9, row_id, guest
key_id, {"t","id","want","reply_pub"})` with a fresh `reply_pub`; host answers are `Seal(reply_pub, 9, row_id, guest
key_id, ...)`. No password: one `ask_reply` with `end: true` carries the code (and a world code). Password: the host
replies with a 32-byte nonce, the guest's `ask_msg` carries the 1.12 answer, the host waits 1 s and replies with the
code or a refusal (`end: true`), counting wrong answers itself (security 4 G).

**Invade request** (a party with a password and rule 8; launcher to launcher, nothing new for the Worker, which sees an
ask like any other and counts it under the same caps): the ask's body has `"want":"invade"` in place of `"code"` and no
gate follows. The host's launcher answers with one `ask_reply` (`end: true`): `{"invade":"a.b.c.d:port"}`, the party's
public IPv4 address and port (from its code), or a refusal (`no_invasions`: invasions are off; `full`: as many
invaders are in as the host takes, or the party is full; `busy`: a cap). Never the party code, its secret or the
password: the invader's game dials the plain address with the invader role (engine `docs/party/invasions.md`: the
public invader key, no password; a plain address gives no mailbox and no cooperator's join). The host's launcher
answers at most 3 invade requests per 10 minutes per asking identity and 40 an hour in all, on top of the ask caps (10 an
hour per identity, 60 per host; the Worker's per address and per source); an invade request is an ask, so one
identity learns hosts' addresses no faster than it gets codes. A launcher that does not know the request ends the ask
(`ask_end`); a guest's launcher accepts an address only when it is public (the code rules' address check).

With the relay (11) the answer has three more fields, all or none: `"relay_addr"` (`a.b.c.d:port`, the relay as the
host's game uses it), `"relay_token"` (a guest token of the host's relay party, which the host's launcher gets with
its own mailbox id: the invader never learns that id) and `"relay_key"` (64 hex digits: 32 random bytes made for this
answer). The host's launcher gives the same key to its game (`relay_invader` command), which takes it for one relay
session within 10 minutes; the invader's game proves it in place of the party's key (the engine's
`gpu/shim/net/party_srelay.h`, the `I` handshake: keys derived from it under labels of their own, so it never stands
for the party's key, and the party link takes only an invader from that session). The invader's launcher uses the
pass only when `relay_addr` is one of the relays this Worker names (it asks `relay/guest` with a random id and
resolves the names itself), so a host cannot point an invader's game at another address. The relay server sees an
8-byte ticket id (a hash of the key) and sealed bytes, as for any guest.

## 4. Limits

**Addresses** (`src/ip.js`; review S5): one IPv6 customer holds at least a /64 (often a /56 or a /48), so a full IPv6
address is not a limit. An **address** below is an IPv4 address or an IPv6 /64 (request rate limits and per-address
caps); a **source** is an IPv4 address or an IPv6 /56 (new identities, and each source's share of one target: a
mailbox, a host's asks, a party's gate, a friend's pending list). IPv4-mapped IPv6 counts as IPv4. Both are memory map
keys and rate-limit keys only: never stored, never logged. A Hub presence socket keeps a keyed hash of its two (an
HMAC under a random per-Hub key, cut to 12 bytes) in its attachment, so the per-address and per-source caps count the
sockets opened before a hibernation; the hash goes with the socket, and the key alone (table `addrkey`) holds no
address. A loopback client (`wrangler dev` runs, where every launcher of a test sits on one PC; production never sees
one) gets a fresh source per request, so local tests meet the per-target totals but not the per-source shares.

| What | Limit | Where |
|---|---|---|
| Requests per address | 120 / 60 s; unauthenticated routes and socket opens 60 / 60 s | Worker, rate-limit binding (approximate, per location) |
| Requests per key id | 60 / 60 s | Worker, binding |
| Join statistics, all clients | 60 / 60 s (`RL_GLOBAL` key `join`) | Worker, binding (per location) |
| Socket upgrades with `Origin` | refused (403) | Worker |
| Body | 4096 B; 8192 B on `/v1/friends/*`; depth 4 | Worker |
| Signed call window, nonce memory | +-120 s, 240 s; the Hub keeps nonces of registered keys only, 50000 live at most; a mailbox those of the slot owner's calls only, 2000 live at most (then 429 `rate_limited`, no live nonce dropped) | Worker, Hub / Mailbox |
| New identities | 5 per source per UTC day; 2000 per UTC day in all | Hub (memory; the total re-read from SQLite after a restart) |
| Registration work (1.13) | 18 bits; from the 250th new identity of the UTC day 20, the 500th 22, the 1000th 24, the 1500th 26, the 1750th 28; yesterday's work counts for 10 min; launchers do at most 32 | Worker (the floor, before the signature), Hub (the day's count) |
| Identities | deleted after 12 full calendar months unseen (month of the last signed call or socket login) | Hub (SQLite, checked once a UTC day) |
| Friends, pending requests | 200 per identity; 50 pending to one target, at most 10 of them from identities younger than 7 days; a request expires after 30 days | Hub (SQLite) |
| Friend requests | 10 an hour, 50 a day per sender; 3 a day per source to one target | Hub (memory, never below the pending rows in SQLite) |
| Invites | 30 per 10 min per identity | Hub (memory) |
| Frames | 16384 B; 10 per socket, one back per second; 1008 (+ 10 min ban after `auth` only) | Hub, Mailbox |
| Auth | 10 s | Hub, Mailbox |
| Presence sockets | 3 per identity (4th closes the oldest); 8 per address | Hub |
| Status | body 2048 B; 100 entries per frame; 200 in all | Hub |
| Mailbox, guests | blobs 2048 B, 120 s; 20 writes / min and 8 live blobs per source; 60 writes / min in all, then sources under 4 this minute up to 120; 64 live blobs | Mailbox |
| Mailbox, owner | 12 hellos / min, 60 socket puts / min, 32 live blobs, its own; the slot reserved 10 min after the hello lapses | Mailbox (reservation hash in storage) |
| Mailbox sockets | 16 non-owner places; 18 at the door; 4 per source | Mailbox |
| Lobby | 1 row per identity, 2 per address, 500 in all; list cached 10 s | Hub, Worker |
| Lobby asks | 10 / h per guest, 20 / h per address, 60 / h per host, 4 / h per source and host; gate messages 10 / h per guest and host, 4 / h per source and host; 60 s per ask | Hub |
| Join statistics | 30 per address per day; written at most once a minute per outcome | Hub (memory) |
| Statistics read | `STATS_TOKEN` and `STATS_SALT_KEY` (32+ characters each); 120 / 60 s per address after the token matched | Worker |
| Owner broadcast | `BROADCAST_TOKEN` (32+ characters) and a pinned key; text 280 code points, 3 lines; life 14 days; one at a time; RL_IP and RL_KEY (`admin:broadcast`) after the token matched (12) | Worker, Hub (SQLite) |
| CPU per request | 50 ms (`limits.cpu_ms`) | platform |

**Soft and hard limits.** Every limit marked "memory" above, and every per-address, per-source and per-identity
counter, lives in the memory of its object and starts again from zero whenever the object restarts: when it
hibernates after a quiet spell (open sockets do not keep it in memory, 8), on an eviction, on a deploy. For the Hub
that covers
asks per guest / address / host, gate messages, invites, friend-request rates, sockets per address, bans, new
identities per source, statistics per address and the replay memory. These limits are **soft**: they slow a client
down while the object lives and are not a guarantee over an hour or a day. Sockets per address and lobby rows per address also hold across a hibernation or an eviction (each presence socket carries its
address hash; a deploy closes the sockets), and the per-address hourly counters of a socket opened before keep its
address instead of starting a count of their own. What holds across restarts: the SQLite
caps (friends, pending requests, the day's 2000 new identities, re-counted from the table), the mailbox reservation,
the rate-limit bindings (the platform's, approximate) and the registration work (1.13: computed, not counted). The
host launcher's own gate and ask counters also hold while that launcher runs.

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
| `origin_refused` | 403 | socket upgrade with an `Origin` header (a browser) | bug: the launcher sends none |
| `stale` | 401 | timestamp outside +-120 s (`server_ms` given) | retry once with the offset |
| `bad_sig` | 401 | bad header, key id or signature | bug or a damaged key: show an error |
| `replay` | 409 | nonce seen in the last 240 s | retry once with a new nonce |
| `not_registered` | 403 | the key is not registered | register, retry |
| `bad_dh_sig`, `exists`, `code_taken` | 400, 409, 409 | register refused | `exists`: a damaged second copy of the key; `code_taken`: make a new identity |
| `register_limit` | 429 | 5 new identities from this source today, or 2000 in all today | try tomorrow (after 00:00 UTC) |
| `pow_required` | 428 | a new identity without work, with work for another day, or with too few bits (`pow`: `bits`, `day`) | search the work and register again (1.13); more than 32 bits: try later |
| `bad_code`, `unknown_code` | 400, 404 | lookup | tell the player |
| `self`, `unknown_identity`, `you_blocked`, `no_request` | 400, 404, 409, 404 | friend calls | tell the player |
| `friend_cap`, `request_limit`, `target_full` | 409, 429, 429 | friend caps | tell the player |
| `note_limit` | 429 | 30 `friends/notes` calls in an hour | try again in a few minutes (the launcher does) |
| `slot_taken` | 409 | another key owns the hello slot | "someone else is using your party code" + New party code |
| `not_owner` | 403 | take by a non-owner | post the hello first |
| `mbox_rate`, `mbox_full`, `mbox_sockets` | 429 | mailbox caps (close 4004 for `mbox_sockets` after `auth`) | back off 10-30 s; host: use `take` |
| `rate_limited` | 429 | Worker binding, or the Hub's or a mailbox's nonce memory is full | back off 60 s |
| `too_many_sockets`, `banned` | 429 | socket caps | back off; banned: 10 min |
| `stats_limit` | 429 | statistics cap | drop the event |
| `expired` | 400 | admin/broadcast: `expires_ms` has passed (12) | the owner's tool says so |
| `internal` | 500 | unexpected | back off, retry later |
| frame errors | - | `unknown_type`, `bad_field`, `missing_key`, `unknown_key`, `bad_json`, `no_status`, `too_many_wraps`, `invite_limit`, `row_taken`, `lobby_ip_limit`, `lobby_full`, `not_registered` | bug or cap |

## 6. Version policy

- The protocol version is **1**. It is carried by the URL path of every call and socket (`/v1/...`), by the
  `NW-Sig` prefix (`1.`), by the AAD version byte and by every `-v1` label of section 1. A frame belongs to the
  version of its socket's path.
- Within v1 only additive changes: new routes, new answer fields, new server frame types, new optional request keys.
  The Worker is deployed first; launchers ignore what they do not know. Because key sets are fixed, a launcher sends
  a new optional key only to a Worker that lists the feature in `GET /v1/info` (a `features` list will be added the
  first time this happens), or that asked for it: `pow` on `register` is sent only after a `pow_required` answer.
  Section 1 never changes within v1 (1.13 was added with the work; nothing before it changed).
- A breaking change is v2: new paths next to `/v1/`, and the Worker keeps answering v1 while launchers of v1 are in
  use (at least one year after the release that moves to v2, as with a domain change; the SQLite data is shared).
- `GET /v1/info` `versions` lists what the Worker answers. A launcher whose version is not listed turns online
  features off and says that an update is needed.
- 11 Dec 2026: server frame `online {n}` on the presence socket (3.2); old launchers ignore it (3.1).
- 11 Dec 2026: owner broadcasts (12): route `POST /v1/admin/broadcast`, server frame `broadcast {msg}`; old launchers
  ignore the frame (an unknown type with a nested object parses; `ServerFrames.Parse` returns it as not known).
- Storage only grows (`CREATE TABLE IF NOT EXISTS`, new columns with defaults); no migration drops data that an
  older launcher still needs. (The first version's `period_salts` / `period_seen` statistics tables are dropped at
  start-up: no launcher reads them, and keeping them is what review S6 objected to.)

## 7. Design notes (the Worker's choices)

- **One `Hub` object** (presence, friends directory, lobby, asks, join counters) instead of separate Presence and
  Directory objects: at ~1000 players one object is far below its limits (32,768 sockets, ~1000 requests / s),
  friend fan-out needs the friend edges next to the sockets, and a single SQLite keeps every friend check in one
  place. Sharding by key-id prefix is the way out if it is ever needed (friend fan-out would then cross objects).
- **`Mailbox`** objects, one per mailbox id (`idFromName(b64u(mbox))`), memory only except the slot reservation
  (2.3: one `{h, until}` record while a host is live and 10 minutes after, deleted by an alarm).
- **Stored** (readable for 30 days after deletion through point-in-time recovery). Hub SQLite: `ids` (key id,
  `sign_pub`, `dh_pub`, `dh_sig`, friend code, day of registration, month last seen; deleted after 12 months unseen),
  `edges` (owner, friend, day, the friend's sealed note), `reqs` (pending requests: from, to, time, sealed note;
  expire after 30 days), `blocks` (owner, blocked), `joinstats` (day, outcome, count), `daystats` (day, players, peak
  online), `weekstats` (week, players), `stats_meta` (the last day checked), and for the current day and week only
  `period_sketch` (period, 16 KiB of HyperLogLog registers; no key id, no salt, deleted when the period ends, 2.3
  stats), `addrkey` (one random 32-byte key for the presence sockets' address hashes). Mailbox storage: the slot
  reservation `{h, until}` (2.3). Nothing else; no other secret is stored (`STATS_SALT_KEY` and `STATS_TOKEN` are
  Worker secrets). **Memory only**: sockets and their attachments (socket id,
  key id, challenge, token bucket, a random per-object source label on mailbox sockets, the keyed hashes of a Hub
  presence socket's address and source, the mailbox id, and the host's public lobby row, so a Hub that went idle
  lists it again on the request that wakes it), statuses, lobby
  rows, asks, mailbox blobs and hellos, nonces, join counts not yet written, and every per-address counter
  (addresses are map keys only, never stored, never logged; in an attachment only as the keyed hash above).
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
  every request (load test, 9); only the zone's WAF rate rule stops it before billing; the owner's budget and the
  per-source shares keep the host and new guests working meanwhile. (2) A code holder with 5+ sources can keep a
  mailbox's 16 non-owner places full; the owner still gets in through the 2 door places unless those are cycled too,
  and then polls `take`. (3) Per-address limits trust `cf-connecting-ip`; CGNAT users share them (limits are sized
  for that; per-source shares are per target, so CGNAT neighbours only meet when they use the same mailbox, host or
  friend). (4) One IPv6 /48 (free from some tunnel brokers) holds 256 sources and 65,536 addresses: the global caps
  (2000 new identities a day, join statistics) and the per-target shares bound what it can do, not per-address
  limits; a /48-rotating flood of other routes reaches the Hub (rate limits are per /64) and only the WAF stops it.
  (5) The host's launcher closes its password gate for 15 minutes after 30 wrong answers in an hour (launcher rule,
  `LobbyGate`): with the 4 per source and host here that needs 8 sources, still within reach of a determined
  attacker; counting wrong answers per source in the launcher would need the source on the `ask` frame (a later,
  additive change). The same holds for the launcher's own 60 asks an hour per host (15 sources).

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

`npm run dev` (with a `.dev.vars` holding test-only `STATS_TOKEN` and `STATS_SALT_KEY`), then
`NW_BASE=http://127.0.0.1:<port> npm run load -- 1000` (one PC; Worker = requests the Worker answered; DO = Durable
Object calls the Worker made; frames = presence frames into / out of the Hub). Rerun on 10 Dec 2026 after the review
fixes; "before" is the same script on the code before them, where it differs:

| Scenario | Result | Worker | DO | Frames in / out |
|---|---|---|---|---|
| register 1000 identities (5 per address) | 1000 x 201 | 1000 | 1000 | - |
| friend graph: 3000 requests + 3000 accepts | 6000 x 200 | 6000 | 6000 | - |
| 1000 presence sockets open and authenticate | 1000 ready; 1000 sketch statements, 1965 rows | 1000 | 1000 | 1000 / 0 |
| 1000 initial statuses (6 friends each) | 6000 delivered | 0 | 0 | 1000 / 6000 |
| 1000 status changes over 60 s (~17 / s) | 6000 delivered | 0 | 0 | 1000 / 6000 |
| 1000 `{"type":"ping"}` keep-alives | 1000 pongs | 0 | 0 | 0 / 0 (auto-response) |
| the 1000 players reconnect the same day | 1000 ready; 0 statistics writes | 1000 | 1000 | - |
| 5000 junk requests from one address | 60 x 400, 4940 x 429 | 5000 | **0** | - |
| 1000 valid mailbox puts from one address | 8 x 200 (8 live blobs per source; before: 32), 992 x 429 | 1000 | 60 | - |
| 3000 writes to one mailbox from 3000 addresses | 64 x 200 (before: 32), 2936 x 429 | 3000 | **3000** | - |
| 1000 join statistics from 1000 addresses | 1000 x 200; **6** row writes (before: 1000) | 1000 | 1000 | - |
| the same mailbox flood while its owner refreshes its hello every 5 s | owner: 5 of 5 hellos admitted | 3001 | 3001 | - |
| 200 sockets from one IPv6 /64 (200 interface ids) | 8 accepted (before: 200 addresses, no limit) | 200 | 60 | - |
| 100 new identities from one IPv6 /56 (100 /64s) | 5 x 201, 95 x 429 (before: 100 x 201) | 100 | 100 | - |
| 200 sockets from one address | 8 accepted | 200 | 60 | - |
| lobby flood: 100 identities on one address | 8 sockets, 2 rows | 100 | 60 | 16 / 0 |
| lobby cap: 600 hosts on own addresses | 500 rows, 100 `lobby_full`; list 277 KB | 601 | 601 | 1200 / 0 |
| lobby list read 100 times | all from the cache | 100 | **0** | - |
| one join through a mailbox (guest polls 2 s for 30 s) | host got the guest's blob | 19 | 19 | - |

Player statistics: 1000 first authentications of the day = 1000 statements writing 1965 sketch rows (a day and a
week row each, except where neither register rose); the same identities again that day = 0 statements; after a Hub
restart a repeat sets no register higher and writes nothing (`test/stats.test.js`). Before the fixes: 1000 statements
and 2000 rows, the same order.

The 5000 requests / s of the plan were not reachable from one PC (~350-550 / s); what matters held: rejected junk never
reached an object, one address could not get past 60 object calls a minute, an IPv6 /64 or /56 counts as one, and a
flood of many addresses could not crowd out the mailbox owner.

**Monthly model, 1000 daily players** (2 launcher sessions, 2 joins, 20 status changes, 5 minutes on the Join page
and 2 join-statistics events per player-day; ~670 host-hours a day: each player ~2 h, ~3 players per party). The review
of 10 Dec found the first model left out the rows marked *new*:

| Per player-day | Worker | DO (billed) |
|---|---|---|
| 2 presence sockets + 2 `friends/list` | 4 | 4 |
| ~25 frames in (auth, statuses, invites, resync answers) at 20:1 | 0 | 1.3 |
| 2 joins (19 each, measured) + the host's mailbox socket and frames | 42 | 42 |
| Join page: 20 lobby reads (cache misses at most) | 20 | <= 20 |
| 2 join statistics, ~1 friend call | 3 | 3 |
| *new*: followers waiting on a host's answer (the Nightwatch VPN move of launchers before the relay; none now: `mbox/fetch` every 3-10 s, re-posts every 20-30 s per game run): one 10-minute wait per 5 player-days, ~140 requests each | 28 | 28 |
| *new*: the host's HTTP fallback while its mailbox socket is down (hello every 60 s + `take` every 5 s = ~780 / h): 5 % of host-hours | 26 | 26 |
| *new*: reconnect storms (a deploy or a network blip: every launcher reopens 2-3 sockets once; ~10 a month) | ~1 | ~1 |
| Player statistics (inside the auth frame above) | 0 | 0 |
| **Total** | **~124** | **<= ~125** |

x 1000 players x 30 days = ~3.7 M Worker requests (10 M included: $0) and <= ~3.8 M DO requests (1 M included, then
$0.15 / M: <= $0.42). A host whose socket never works costs ~2,300 requests per 3-hour session; if every host fell
back for good, the fallback row would be ~520 and the total ~620 per player-day: ~19 M Worker requests a month
(~$2.60 over the included 10 M) and ~19 M DO requests (~$2.60): about $10 a month in all. Duration: the objects use
hibernatable sockets; their only timers are the Mailbox reservation alarms (one per hosting session end), so they are
billed only while handling events; even a Hub awake all month is 128 MB x 2.6 M s = 324,000 GB-s, inside the 400,000
included. SQLite rows written a month: registrations and friend changes (tens of thousands); join statistics at most
one row a minute per outcome (~60,000 at the modelled rate, at most ~260,000 under any flood); player statistics one
statement per player-day writing up to 2 sketch rows (~60,000) plus the closes; `ids.seen` at most one write per
identity a month; pending-request expiry and identity expiry deletes (rare); mailbox reservations ~2 writes (record
+ alarm) per 5 host-minutes (~16,000 a day, ~0.5 M a month): **~0.7 M a month**, far inside the 50 M included. CPU:
two HMACs per player-day, one SHA-256 per hello post and owner socket login, a 16,384-register estimate per
statistics read. **Total: about $5.4 / month** (the $5 minimum plus cents); 5000 daily players would be about $7.5.

What could cost more: a sustained flood. The Worker rejects it cheaply but every request is still a billed Worker
request: 100 requests / s for a month is ~259 M requests, ~$75. A flood against one mailbox from many addresses
also reaches the Mailbox object (~$39 more at 100 / s). New identities are capped at 2000 a day (storage: ~400 B
each, ~0.3 GB a year at the cap, bounded further by the one-year expiry) and join statistics at 60 Hub calls a minute
per location, so neither can fill or saturate the Hub any more; other routes from a /48 rotating its /64s still reach
the Hub (7, known limits). Guards: the zone's WAF rate rule (blocked before the Worker), the billing notifications,
and these counters.

## 10. Launcher payloads (inside the sealed blobs; the Worker never sees them)

The launchers' side of the mailbox (`Core/Online/MailboxLogic.cs`, `MailboxSessions.cs`). Every plaintext has exactly
the keys named (plus `t` and `id`, 1.4); a receiver refuses any other key, a missing key or a wrong type.

| Blob | From -> to | Seal | Plaintext |
|---|---|---|---|
| host hello | host -> mailbox (`hello` frame on its socket, or `mbox/hello`) | outer only | 1.9; posted again every 60 s and after `ready` / `resync` |
| guest code | guest / member -> `"host"` (`mbox/put` with one `slot` per join) | kind 2 to the hello's `sess_pub` | `guest_code` (the game's BBG1 code, or its BBG6 one when it has none), `j` (65 B: the per-join key J), optional `guest_code6` (a BBG6 code beside a BBG1 one), optional `member: true` (sent once on entering the party, then on a change or every 5 min), optional `nat` (`open` / `cone` / `hard` / `blocked`: the guest's NAT as its game measured it; the host's launcher hands the code to its game as `<code>@<nat>`, so the game can say why a punch towards that guest failed) |
| relay candidates | host -> the guest's tag (`mbox/put` with a slot per guest) | kind 3 to J, recipient = tag | `relay`: 1-4 BBG1 codes of members (newest first; at most 3 answers per guest per 10 min, only when the set changed) |
| party message (come along) | host -> one tag (`mbox/put` with a slot per tag and type) | kind 4 to J, recipient = tag | `msg` (b64u of the JSON message below, at most 1100 B), `sig` (64 B: ECDSA by the host's `sign_priv` over `"nw-pmsg-v1"`, mbox, tag, `u64be(t)`, `id`, `msg`, concatenated) |

Only the host learns J (it travels inside the kind-2 seal), so a kind-3 blob that opens under J came from the host. The
host hands each distinct guest code to its game once per hosting session (`add_guest_code`, comma-joined batch, one command
in the game's acknowledged command queue, `GameCommandQueue`), at most max players + 4 distinct codes per 60 s. Who is a member is
the host's game's word, never the sender's (review S1): the host's party_status.json lists each connected member's link
address (`members[].addr`), and a sender is a member when one of its codes is at such an address (IPv4 exactly, IPv6 by
its /64), each game member once, the sender heard first winning an address. Only members are relay candidates and get
host-signed party messages; `member: true` is a repost marker only (a member's repost updates its relay candidate). The guest polls `mbox/fetch` every 2 s while its link is not up and
holds a mailbox socket with its tag once in the party. A member that relays does not need the guest's code from its own
launcher: the host's game forwards every code it was given to the members over the party link (`kRelayPunchEvent`,
`party_netroute.cpp` HostPunched), and they punch towards it.

Party messages (`Core/Online/Move/`). The signed message `msg` has exactly its type's keys:
`{"type":"come_along","ref","host","target","party"[,"target_key"]}` (the host joins another party and brings its
guests; `party`: the new host's status object, schema of 1.7, hosting with a code; `target_key`: that host's key id,
16 B, which the member's join then expects to answer the new party's mailbox, as a join from the friends list does) and
`{"type":"no_room","ref","host","target"}`. A receiver opens it with its J, then checks `sig` against the host key it
pinned at the join (the hello it trusted) and drops anything that does not verify, unseen; the 1.4 age and id rules
apply to the outer `t` / `id`. A member is asked in game first (the game's own YES / NO dialog, NO first, only not
during a load, a cutscene, a boss fight or a fight): YES closes its game and restarts it into the join, NO keeps it
playing.

Launchers before the relay (11) also had a whole-party move to the Nightwatch VPN on this channel: a kind-10 blob to
`"host"` (`type` `join` / `lost` / `follow` / `stay`) and the party messages `move`, `code` and `stay`. No launcher
sends them now and a receiver drops them as unknown types; kind 10 and the lobby route `vpn` stay reserved for them.
A join that cannot connect directly goes through the relay (11) by itself, with no message between launchers.

## 11. Relay tokens (the relay of last resort)

When a guest reaches its host neither directly (IPv4, IPv6, hole punching) nor through a member, both games carry the
party traffic through a small UDP relay that the project runs (`tools/relay-server`, `DEPLOY.md` there). The relay
admits a session only with a token this Worker signed; it verifies it offline with the Worker's public key. Everything
the games send through it is sealed end to end (the engine's `gpu/shim/net/party_srelay.h`): the relay sees who talks
to whom and how much, never game traffic or names.

**On / off.** Worker variable `RELAY_ADDRS` (`name:port`, comma-separated, 1-4 entries, e.g.
`relay.nightwatchlauncher.com:9410`) and secret `RELAY_KEY` (b64u of a 32-byte Ed25519 seed; `npm run keygen` in
`tools/relay-server` prints it and the relay's public key). Until both are set and well-formed, both routes answer
**200 `{"relay": null}`** at once (after the schema, before any signature check or object call) and launchers behave
as without a relay. Moving the relay or turning it off needs no launcher or game update.

**Routes.** `POST /v1/relay/guest` `{"mbox"}`: anyone who has the party code (the mailbox id, 1.8) gets a guest token.
`POST /v1/relay/host`: 1.9's owner auth in the body (as `mbox/take`); the Mailbox checks the nonce (409 `replay`) and
that the key owns the slot now (the live hello's key or an open owner socket's; else **403** `not_owner`), records the
nonce, and only then is the token signed. Answer:

```
{"relay": {"addrs": ["relay.nightwatchlauncher.com:9410"], "token": <b64u, 90 B>, "exp": <Unix ms>}}
```

**Token** (`tools/relay-server/token.js`, shared by the Worker and the relay; vectors in
`tools/relay-server/test/vectors.json`, checked by both test suites):

```
party = SHA-256("nw-relay-party-v1" || mbox)[0..16]       # the relay never learns the mailbox id
body  = u8(1) || u8(role) || party(16) || u64be(exp)       # role 1 host, 2 guest; exp = now + 20 min
token = body || Ed25519-Sign(RELAY_KEY, "nw-relay-token-v1" || body)
```

The relay refuses a token that is expired, valid more than an hour ahead, of another key, or malformed. A token only
opens a session: keepalives (every ~20 s) keep it, so a game needs a fresh token only to open again (a relay restart,
a new address). An open is answered with a cookie first and counts only when it comes again with it
(`tools/relay-server/relay.js`): a session exists only for a source address that really receives there. The token
travels in the clear to the relay; it carries no secret of the party and opens nothing but a relay session, and what
the two games then send each other is sealed under a key from the party code that neither the relay nor the Worker
has (the party's relay key and the code's secret together; a plain `host:port` join has no code secret and never uses
the relay). Launcher rule: fetch a token when the game hosts an Internet party (after its first hello) or joins
with an Internet party code, and again every 8 minutes while that run lasts; hand each to the game through the command
queue (`relay_token`, 10); fetch nothing when online features are off or the player turned the relay off
(`party_relay` = `0`). Errors follow 5; a launcher retries a failed fetch at the next 8-minute turn.

**Limits.** The routes count against the per-address request limits of 4 (`RL_IP`, `RL_ANON`; the host route also
`RL_KEY`). The relay's own caps are in `tools/relay-server/DEPLOY.md`.

**Party id and privacy.** The party id is a hash of the mailbox id, so the relay's operator can link sessions of one
party but not to a mailbox without the Worker's data, nor to a party code (1.8: PBKDF2 of the code's secret and the
password). The relay sees the players' addresses (it forwards to them) and keeps them in memory only.

## 12. Owner broadcasts

A short message from the project's owner to every launcher with online features on ("The relay server is down for an
hour", "Beta 4 is out"). The owner signs it on their own PC; the Worker stores and forwards it and cannot write one: the
launcher shows only what verifies against the public key pinned in its source, and the Worker checks the same signature
before it stores anything, so a stolen admin token alone cannot broadcast either.

**Key.** Ed25519 (RFC 8032): a 32-byte seed (private, only in a file on the owner's PC) and its 32-byte public key,
pinned in `src/broadcast.js` (`BROADCAST_PUB`) and in the launcher's `Core/Online/Broadcasts.cs` (`PinnedPublicKey`).
Until a real key is pinned both hold a placeholder: the route answers 404 and launchers show nothing.

**Broadcast** (JSON, the body of the route and `msg` of the frame; all keys required, no others):

| Key | Type | Rule |
|---|---|---|
| `id` | 16 B | random per broadcast; the launcher remembers a closed one by it |
| `text` | string | the text rules below |
| `issued_ms`, `expires_ms` | int (Unix ms) | `issued_ms < expires_ms <= issued_ms + 14 days` |
| `level` | `"info"` \| `"warning"` | `warning` draws in the theme's warning colour |
| `sig` | 64 B | Ed25519 over the signed bytes |

Signed bytes (`level`: info 1, warning 2; `n` = the length of the text's UTF-8 bytes):

```
"nw-broadcast-v1" || id(16) || u64be(issued_ms) || u64be(expires_ms) || u8(level) || u16be(n) || UTF-8(text)
```

Vectors: ops `broadcast_sig` and `broadcast_text` in `test/vectors/` (the seed is `SHA-256("nw-vector-key/BC_sign")`;
Ed25519 is deterministic, so `js.json` and `cs.json` carry the same signatures).

**Text rules** (the Worker and the launcher apply the same ones; the send tool cleans the text first): 1-280 Unicode code
points; at most 3 lines (line feed U+000A only); no other control character (U+0000-U+001F, U+007F-U+009F), no format
character (Cf: bidi overrides, zero-width characters, U+FEFF), no private-use character, no lone surrogate (a strict JSON
reader refuses one, and a launcher drops a socket whose frame it cannot read), no U+2028 / U+2029; at least one character
that is neither a space nor a line feed. Shown as plain text: no markup, nothing clickable (a URL is text to read). Never
translated.

**Route.** `POST /v1/admin/broadcast`, `Authorization: Bearer <BROADCAST_TOKEN>` (Worker secret, at least 32 characters).
A missing or wrong token, another scheme, a missing or short secret, or no pinned key answers exactly like an unknown
route (**404** `not_found`, no rate-limit answer, no object call), as `GET /v1/stats` does (both sides hashed, compared in
constant time). Then the rate limits (`RL_IP` per address, `RL_KEY` key `admin:broadcast`), the body (at most 4096
bytes; `application/json` unless empty), its shape (2.1's rules), the lifetime (**400** `bad_field` `expires_ms`),
`issued_ms` at most 10 minutes ahead of the Worker's clock (`bad_field` `issued_ms`), not expired (**400** `expired`),
the text (`bad_field` `text`), the signature (`bad_field` `sig`): all before the Hub is called. An empty body or
`{"clear": true}` clears. Answer `{"sent": n}`: the authenticated presence sockets told now.

**Hub.** One broadcast at a time, in SQLite (`broadcast` table, one row with its expiry): it survives hibernation, an
eviction and a deploy. A new one replaces it. It is sent as `{"type":"broadcast","msg":{...}}` right after `ready` (and
`online`) to each socket that authenticates while it is current, and once to every authenticated socket when it is set;
a clear sends `{"type":"broadcast","msg":null}` to every socket (only when one was current). An expired row is dropped
when next read; no timer or alarm, no request per launcher, no polling.

**Launcher** (`Core/Online/Broadcasts.cs`, `Views/BroadcastBanner.cs`). Shows a broadcast in one strip under the tab
strip only if: the signature verifies against the pinned key, the text and lifetime rules hold, it has not expired (this
PC's clock), it was not signed more than a day ahead of this PC's clock, `issued_ms` is not older than the newest one it
showed before (settings `broadcast_seen_ms`: an old message the Worker hands again is not shown again), and its id is not
the one the player closed (settings `broadcast_dismissed`; a newer one shows again). A bad frame is dropped without a
word. Hidden when cleared, when it expires and when the online features are switched off; after a disconnect it stays
until it expires (it was verified).

**How to (owner).** Once: `npm run broadcast-keygen` writes the private key to `~/.nightwatch-broadcast-key` (refuses to
overwrite; never in the repo; keep an offline copy) and prints the public key: pin it in the two places above, deploy
the Worker, ship a launcher. Make a token (`openssl rand -base64 33`), `wrangler secret put BROADCAST_TOKEN`, and keep it
in `~/.nightwatch-broadcast-token` (or `NW_BROADCAST_TOKEN`). Send: `npm run broadcast -- "Beta 4 is out" [--hours 24]
[--level warning]` (`\n` in the text starts a new line); the tool shows the server, the level, the end time and the text
exactly as players will see it, and sends after a typed `yes` (or `--yes`). Clear: `npm run broadcast -- --clear`.
`NW_ONLINE_SERVER` points it at another server (`npm run dev`: put `BROADCAST_TOKEN` in `.dev.vars`).
