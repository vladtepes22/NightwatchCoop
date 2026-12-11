# Shared crypto vectors

`js.json` is written by `npm run vectors` (`scripts/vectors.mjs`) from fixed keys and inputs. The launcher's tests
read it and check every entry, and write `cs.json` in the same schema from the same fixed keys and inputs (their
own signatures). `npm test` checks both files: in the Workers runtime (`test/vectors.test.js`, skipped while
`cs.json` is absent) and in Node with node:crypto as a second opinion on HKDF and ECDSA (`npm test`'s second step).

## Schema

```json
{
  "schema": 1,
  "producer": "js",
  "keys": { "A_sign": { "d": "<hex 32>", "pub": "<hex 65>" }, "...": {} },
  "vectors": [ { "name": "text", "op": "<op>", "in": { }, "out": { } } ]
}
```

- Every binary value is **lowercase hex** (not b64u: easier to diff). Text values are JSON strings (UTF-8);
  numbers are JSON numbers (all below 2^53).
- `keys` lists the fixed P-256 keys the vectors use: `d` is the private scalar (32 bytes, big-endian), `pub` the SEC1
  uncompressed point. Labels: `A_sign`, `A_dh`, `B_sign`, `B_dh` (two friends), `H_sign` (a host), `R_dh` (a seal
  recipient), `E_dh` (the fixed ephemeral key of the seal vector), `S_dh` (a host session key). In `js.json`
  `d = SHA-256("nw-vector-key/" + label)`; other fixed inputs are `SHA-256("nw-vector-bytes/" + label)` cut to length.
  `cs.json` should use the same keys and the same inputs, so every deterministic output must match `js.json` byte for
  byte; only signatures differ (ECDSA is randomized) and are checked by verification.
- A checker recomputes every `out` field from `in` and compares, and fails on an unknown `op` or a missing op
  (the list below). Signature entries: recompute `message` from `in`, compare with `out.message`, verify `in.sig`
  over it with the public key in `in`, compare the result with `out.valid`. Write one valid entry per signature op
  and one with a flipped bit (`valid: false`).

## Ops

| op | in | out | PROTOCOL |
|---|---|---|---|
| `key_id` | `sign_pub` | `key_id` (16 B) | 1.1 |
| `tag` | `join_pub` (65 B, a per-join ECDH key) | `tag` (16 B) | 1.4, 1.9 (optional op: not yet required of `cs.json`) |
| `friend_code` | `sign_pub` | `code` (`NWF-XXXX-XXXX-XXXX-XXXX`) | 1.2 |
| `friend_code_parse` | `text` (string) | `symbols` (the 16 symbols, or `null` = refused) | 1.2 |
| `dh_sig` | `sign_pub`, `dh_pub`, `sig` | `message`, `valid` | 1.1 |
| `http_sig` | `method`, `path`, `ts` (decimal string), `nonce` (**b64u string**, as in the header), `body` (UTF-8 string), `key_id`, `sign_pub`, `sig` | `message`, `header` (the full `NW-Sig` value), `valid` | 1.10 |
| `ws_sig` | `sign_pub`, `nonce` (32 B), `key_id`, `sig` | `message`, `valid` | 1.11 |
| `high_s` | `sign_pub`, `message`, `sig` (low or any form) | `valid` (the `n - s` form must verify: `true`) | 1.1 |
| `hello_sig` | `sign_pub`, `mbox`, `sess_pub`, `t` (number), `sig` | `message`, `valid` | 1.9 |
| `mbox_own_sig` | `owner_pub`, `mbox`, `ts` (number), `nonce` (16 B), `sig` | `message`, `valid` | 1.9 |
| `lobby_sess_sig` | `sign_pub`, `row_id`, `sess_pub`, `sig` | `message`, `valid` | 3.4 |
| `hkdf` | `ikm`, `salt` (may be empty), `info`, `len` | `okm` | 1.3 |
| `hkdf_expand` | `prk`, `info`, `len` | `okm` | 1.3 |
| `pbkdf2` | `password` (bytes), `salt`, `iterations`, `len` | `dk` | 1.3 |
| `aad` | `kind`, `context`, `recipient` | `aad` | 1.4 |
| `aead` | `key`, `nonce` (12 B, fixed), `kind`, `context`, `recipient`, `plaintext` (string) | `sealed` (`nonce || ct || tag`) | 1.4 |
| `ecdh` | `a_priv`, `a_pub`, `b_pub` | `shared` (X, 32 B) | 1.5 |
| `seal` | `r_priv`, `r_pub`, `e_priv`, `e_pub` (fixed ephemeral), `nonce`, `kind`, `context`, `recipient`, `plaintext` | `sealed` (`e_pub || nonce || ct || tag`); a checker also opens it with `r_priv` | 1.5 |
| `friend_key` | `a_dh_priv`, `a_dh_pub`, `b_dh_priv`, `b_dh_pub`, `a_sign_pub`, `b_sign_pub` | `key` (both directions give it) | 1.6 |
| `status` | `ck`, `sender_key_id`, `json` (string), `body_nonce`, `friend_key`, `friend_key_id`, `wrap_nonce` | `body`, `wrap` (60 B) | 1.7 |
| `mailbox` | `secret`, `port`, `password` (string, **not** normalized: the checker applies NFC) | `P`, `master`, `mbox`, `mkey` | 1.8 |
| `gate` | `password` (string), `row_salt`, `nonce` (32 B), `guest_key_id`, `row_id` | `k_pw`, `answer` | 1.12 |
| `work` | `key_id`, `day` (number), `n` (8 B, the counter) | `message`, `hash` (SHA-256 of it), `bits` (its leading zero bits) | 1.13 |
| `broadcast_sig` | `pub` (32 B Ed25519), `id` (16 B), `text`, `issued_ms`, `expires_ms` (numbers), `level` (`info` / `warning`), `sig` | `message`, `valid` | 12 |
| `broadcast_text` | `text` | `ok` (the text rules) | 12 |

The mailbox cases: a 6-byte secret without a password on port 9307; a 4-byte secret with the password `hunter` on
port 9400; and the same 4-byte secret with a non-ASCII password given once decomposed (`e` + U+0301) and once
composed (`é`): both must give the same `P` and `mbox` (proof that NFC is applied before encoding).

The work cases, all for key `A_sign` on day 20797: the counter 0; the first counters from 0 upwards (`u64be`) whose hash
shows 12 and 18 zero bits (a generator searches them in that order, so both files name the same counters); and the
18-bit counter under `B_sign`'s key id and on day 20798, where it proves next to nothing.
