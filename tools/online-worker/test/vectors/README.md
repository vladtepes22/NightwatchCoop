# Shared crypto vectors (PROTOCOL.md section 1)

`cs.json` is written by the launcher (`dotnet run --project launcher/windows/SeamlessTests -- --online-vectors
tools/online-worker/test/vectors/cs.json`), `js.json` by the Worker. Each side checks both files in its tests: deterministic
values by recomputing them byte for byte, signatures by verifying them (ECDSA nonces differ between implementations; the
launcher's generator uses RFC 6979 nonces so `cs.json` is the same on every run). The keys in the files are test keys only.

## File

```json
{ "schema": "nw-vectors-1", "generator": "cs" | "js", "entries": [ { "kind": "...", "name": "...", "in": {...}, "out": {...} } ] }
```

Binary values are b64u strings (base64url, no padding). Integers (`port`, `kind`, `length`, `t`, `ts`, `owner_ts`) are JSON
numbers. Text (`method`, `path`, `password`, `code`, `header`) is a JSON string. A checker fails on an unknown `kind`.

## Kinds

| kind | in | out | check |
|---|---|---|---|
| `key_id` | `sign_pub` | `key_id` | `SHA-256(sign_pub)[0..16]` equal |
| `friend_code` | `sign_pub` | `code` | 1.2 equal (canonical `NWF-XXXX-XXXX-XXXX-XXXX`) |
| `dh_sig` | `sign_priv`?, `sign_pub`, `dh_pub` | `sig` | verifies over `"nw-dh-v1" \|\| dh_pub` |
| `hkdf` | `ikm`, `salt`, `info`, `length`; or `prk`, `info`, `length`, `expand_only: true` | `okm` | equal |
| `aesgcm` | `key`, `nonce`, `kind`, `context`, `recipient`, `plaintext` | `aad`, `sealed` | 1.4 AAD equal; `nonce \|\| ct \|\| tag` equal; opens |
| `seal` | `r_priv`, `r_pub`, `kind`, `context`, `recipient`, `plaintext`, `e_priv`?, `nonce`? | `sealed` | with `e_priv` + `nonce`: 1.5 equal; always opens with `r_priv` |
| `friend_key` | `a_sign_pub`, `a_dh_priv`, `a_dh_pub`, `b_sign_pub`, `b_dh_priv`, `b_dh_pub` | `key` | 1.6 from both sides equal |
| `status` | `sender_key_id`, `ck`, `body_nonce`, `status`, `friends: [{key_id, channel_key, nonce}]` | `body`, `wraps: {key_id b64u: wrap}` | 1.7 body and each wrap equal (60 B); each friend opens it |
| `mailbox` | `secret`, `port`, `password` (string, NFC applied by the checker) | `master`, `id`, `key` | 1.8 equal |
| `hello` | `sign_priv`?, `sign_pub`, `dh_pub`?, `dh_sig`?, `mbox`, `sess_pub`, `t`, `owner_ts`?, `owner_nonce`? | `sig`, `owner_sig`? | 1.9 signatures verify (`dh_sig` too when given) |
| `http_sig` | `sign_priv`?, `sign_pub`, `method`, `path`, `ts`, `nonce` (16 B), `body` | `key_id`, `signed`, `header` | 1.10 signing string bytes equal; header is `1.<key_id>.<ts>.<nonce>.<sig>` and verifies |
| `ws_sig` | `sign_priv`?, `sign_pub`, `nonce` (32 B), `key_id` | `sig` | 1.11 verifies |
| `gate` | `password`, `row_salt`, `nonce`, `guest_key_id`, `row_id` | `k_pw`, `answer` | 1.12 equal |

`?` = optional. Private keys are included so the other side can recompute what is deterministic.
