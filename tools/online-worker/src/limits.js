// Every limit of PROTOCOL.md section 4 in one place.

export const PROTOCOL_VERSION = 1;
export const VERSIONS = [1];

// HTTP
export const BODY_CAP = 4096;
export const BODY_CAP_LARGE = 8192; // friends routes
export const MAX_DEPTH = 4;
export const SIG_WINDOW_MS = 120_000;
export const NONCE_TTL_MS = 240_000;
// Hub replay memory, live entries (registered keys only). A busy minute of ~1000 daily players is a few thousand;
// one key can hold at most 240 (60 calls / 60 s x 240 s). At the cap new signed calls get 429 `rate_limited`.
export const NONCE_CAP = 50_000;

// blobs (decoded bytes)
export const BLOB_MIN = 28; // AEAD nonce + tag
export const BLOB_MAX = 2048;
export const SEALED_MIN = 65 + 28; // e_pub + AEAD
export const NOTE_MAX = 512;
export const STATUS_BODY_MAX = 2048;
export const WRAP_LEN = 60;
export const WRAP_ENTRY = 16 + WRAP_LEN; // key_id || wrap
export const WRAPS_PER_FRAME = 100;

// identities and friends (per-source = an IPv4 address or an IPv6 /56; per-address = an IPv4 address or an IPv6 /64)
export const REG_PER_IP_DAY = 5; // new identities per source and UTC day
export const REG_PER_DAY_ALL = 2000; // new identities per UTC day in all (about 2x the whole expected player base)
// Registration work (PROTOCOL.md 1.13): the zero bits a new identity's work must show. POW_BITS is the floor (the
// Worker checks it before the signature); POW_STEPS raise it with the identities already made that UTC day
// ([from this many, this many more bits]), so the day's last places cost a flood the most. A launcher follows whatever
// the refusal names up to POW_BITS_MAX, so all of these can change with a deploy alone.
export const POW_BITS = 18;
export const POW_STEPS = [[250, 2], [500, 4], [1000, 6], [1500, 8], [1750, 10]];
export const POW_BITS_MAX = 32; // launchers refuse to do more
export const POW_DAY_GRACE_MS = 600_000; // yesterday's work still counts this long after 00:00 UTC
export const IDS_UNSEEN_MONTHS = 12; // an identity unseen for 12 full calendar months is deleted
export const ONLINE_MIN_MS = 60_000; // the `online` frame changes at most once a minute
export const FRIENDS_MAX = 200;
export const PENDING_IN_MAX = 50;
export const PENDING_IN_YOUNG = 10; // of those, at most 10 from identities younger than YOUNG_DAYS
export const YOUNG_DAYS = 7;
export const REQ_TTL_MS = 30 * 86_400_000; // pending requests expire after 30 days
export const REQ_PER_HOUR = 10;
export const REQ_PER_DAY = 50;
export const REQ_PER_SRC_TARGET_DAY = 3; // requests to one target from one source per day
export const INVITES_PER_10MIN = 30;
export const NOTES_PER_CALL = 32; // friends/notes: new notes in one call
export const NOTE_CALLS_PER_HOUR = 30;

// sockets
export const FRAME_CAP = 16384;
export const BUCKET_SIZE = 10;
export const BUCKET_REFILL_MS = 1000; // 10 frames / 10 s
export const BAN_MS = 600_000;
export const AUTH_DEADLINE_MS = 10_000;
export const SOCKETS_PER_KEY = 3;
export const SOCKETS_PER_IP = 8;

// mailbox (guest side counted per source; the owner has its own budget)
export const MBOX_TTL_MS = 120_000;
export const MBOX_GRACE_MS = 600_000; // a lapsed slot stays reserved for its key this long
export const MBOX_RESV_REFRESH_MS = 300_000; // the stored reservation is renewed at most this often
export const MBOX_LIVE = 64; // guests' live blobs
export const MBOX_LIVE_PER_SRC = 8;
export const MBOX_OWNER_LIVE = 32; // blobs posted on the owner's socket
export const MBOX_WRITES_PER_MIN = 60; // guest writes in all
export const MBOX_WRITES_PER_SRC_MIN = 20; // a host on HTTP re-posting to 7 members every 30 s fits
export const MBOX_WRITES_FLOOR = 4; // past the 60, a source under 4 this minute is still admitted ...
export const MBOX_WRITES_HARD = 120; // ... up to this many in all
export const MBOX_OWNER_HELLOS_PER_MIN = 12;
export const MBOX_OWNER_WRITES_PER_MIN = 60;
export const MBOX_SOCKETS = 16; // non-owner places
export const MBOX_SOCKETS_DOOR = 2; // extra unauthenticated places, so the owner gets in when strangers hold the 16
export const MBOX_SOCKETS_PER_SRC = 4;
// Replay memory per mailbox: the owner's signed hellos and takes (and one claim of a free slot). The owner's own key is
// held to 60 signed calls a minute by the Worker, so at most ~300 live in 240 s; at the cap a call gets 429 `rate_limited`.
export const MBOX_NONCE_CAP = 2000;

// lobby
export const LOBBY_ROWS = 500;
export const LOBBY_PER_IP = 2;
export const LOBBY_CACHE_S = 10;
export const ASK_TTL_MS = 60_000;
export const ASKS_PER_GUEST_HOUR = 10;
export const ASKS_PER_IP_HOUR = 20;
export const ASKS_PER_HOST_HOUR = 60;
export const ASKS_PER_SRC_HOST_HOUR = 4; // one source's share of a host's 60: 15 sources to use them up
export const GATE_MSGS_PER_GUEST_PARTY_HOUR = 10;
export const GATE_MSGS_PER_SRC_PARTY_HOUR = 4; // one source's share of a party's gate: 8 sources to reach the host's 30

// statistics
export const STATS_OUTCOMES = ["direct", "ipv6", "member_relay", "relay", "vpn", "failed", "refused"];
export const STATS_PER_IP_DAY = 30;
export const STATS_JOIN_GLOBAL_KEY = "join"; // RL_GLOBAL key: join statistics, all clients together, per location
export const JOIN_FLUSH_MS = 60_000; // join counts are written at most once a minute per day and outcome
export const STATS_DAYS = 30;
export const STATS_WEEKS = 12;
export const STATS_TOKEN_MIN = 32; // shorter STATS_TOKEN secrets count as not configured
export const STATS_SALT_KEY_MIN = 32; // shorter STATS_SALT_KEY secrets: no player counting, GET /v1/stats off

// Cache API keys (no client URL ever matches them).
export const LOBBY_CACHE_KEY = "https://cache.nightwatch.invalid/v1/lobby";
