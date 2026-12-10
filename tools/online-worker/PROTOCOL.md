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
bit first, 5 bits per symbol. Parsing: case-insensitive, spaces and dashes ignored, the `NWF` prefix required, exactly
16 symbols of the alphabet, nothing else. The code is self-certifying: a launcher that receives a `sign_pub` for a code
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
`owner_pub` (= `sign_pub`, plain) and a signature over `"nw-mbox-own-v1" || mbox || u64be(ts) || nonce`; `take` and
the mailbox socket authenticate with the same key.

### 1.10 Signed HTTP calls

Header `NW-Sig: 1.<key_id b64u>.<ts ms>.<nonce b64u (16 B)>.<sig b64u>` where
`sig = ECDSA-Sign(sign_priv, "nw-http-v1\n" || method || "\n" || path || "\n" || ts || "\n" || nonce_b64u || "\n" ||
hex(SHA-256(body)) || "\n" || key_id_b64u)` (`ts` as decimal ASCII, hex lowercase). Window +-120 s; a 401 answer
carries `server_ms` so a skewed launcher retries once with an offset. Nonces remembered 240 s; a repeat is 409.

### 1.11 WebSocket challenge

First frame from the server: `{"type":"challenge","nonce": b64u(32 B)}`. Answer:
`{"type":"auth","key_id","sig"}` with `sig = ECDSA-Sign(sign_priv, "nw-ws-v1" || nonce || key_id)`; 10 s deadline;
nothing else is accepted before it.

### 1.12 Password gate (lobby)

`K_pw = PBKDF2(UTF-8 NFC(password), salt = "nightwatch/gate/v1" || row_salt(16), 600000, 32)`;
`answer = HMAC-SHA256(K_pw, "nw-gate-v1" || nonce(32) || guest key_id || row_id(16))`. Compared in fixed time.

## 2-6. Routes, frames, limits, errors, version policy

(Written by the Worker; see below.)
