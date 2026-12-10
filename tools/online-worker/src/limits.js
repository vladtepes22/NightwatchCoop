// Every limit of PROTOCOL.md section 4 in one place.

export const PROTOCOL_VERSION = 1;
export const VERSIONS = [1];

// HTTP
export const BODY_CAP = 4096;
export const BODY_CAP_LARGE = 8192; // friends routes
export const MAX_DEPTH = 4;
export const SIG_WINDOW_MS = 120_000;
export const NONCE_TTL_MS = 240_000;

// blobs (decoded bytes)
export const BLOB_MIN = 28; // AEAD nonce + tag
export const BLOB_MAX = 2048;
export const SEALED_MIN = 65 + 28; // e_pub + AEAD
export const NOTE_MAX = 512;
export const STATUS_BODY_MAX = 2048;
export const WRAP_LEN = 60;
export const WRAP_ENTRY = 16 + WRAP_LEN; // key_id || wrap
export const WRAPS_PER_FRAME = 100;

// identities and friends
export const REG_PER_IP_DAY = 5;
export const FRIENDS_MAX = 200;
export const PENDING_IN_MAX = 50;
export const REQ_PER_HOUR = 10;
export const REQ_PER_DAY = 50;
export const INVITES_PER_10MIN = 30;

// sockets
export const FRAME_CAP = 16384;
export const BUCKET_SIZE = 10;
export const BUCKET_REFILL_MS = 1000; // 10 frames / 10 s
export const BAN_MS = 600_000;
export const AUTH_DEADLINE_MS = 10_000;
export const SOCKETS_PER_KEY = 3;
export const SOCKETS_PER_IP = 8;

// mailbox
export const MBOX_TTL_MS = 120_000;
export const MBOX_LIVE = 32;
export const MBOX_WRITES_PER_MIN = 60;
export const MBOX_SOCKETS = 16;

// lobby
export const LOBBY_ROWS = 500;
export const LOBBY_PER_IP = 2;
export const LOBBY_CACHE_S = 10;
export const ASK_TTL_MS = 60_000;
export const ASKS_PER_GUEST_HOUR = 10;
export const ASKS_PER_IP_HOUR = 20;
export const ASKS_PER_HOST_HOUR = 60;
export const GATE_MSGS_PER_GUEST_PARTY_HOUR = 10;

// statistics
export const STATS_OUTCOMES = ["direct", "ipv6", "member_relay", "vpn", "failed", "refused"];
export const STATS_PER_IP_DAY = 30;
export const STATS_DAYS = 30;
export const STATS_WEEKS = 12;
export const STATS_TOKEN_MIN = 32; // shorter STATS_TOKEN secrets count as not configured

// Cache API keys (no client URL ever matches them).
export const LOBBY_CACHE_KEY = "https://cache.nightwatch.invalid/v1/lobby";
