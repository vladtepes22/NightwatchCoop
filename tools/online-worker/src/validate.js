// Strict schemas: fixed key sets, exact b64u lengths, integer ranges, enums, depth limit.
// A failed check yields an error code and at most the name of a field from our own schema, never input text.

import { b64uDecode, b64uExact, b64uLen } from "./bytes.js";
import { MAX_DEPTH } from "./limits.js";

export class Invalid extends Error {
  constructor(code, field) {
    super(code);
    this.code = code;
    this.field = field;
  }
}

// Field types. Each returns the converted value or throws Invalid.
export const T = {
  bytes: (n) => (v, f) => {
    const b = b64uExact(v, n);
    if (!b) throw new Invalid("bad_field", f);
    return b;
  },
  blob: (min, max) => (v, f) => {
    if (typeof v !== "string" || v.length < b64uLen(min) || v.length > b64uLen(max)) throw new Invalid("bad_field", f);
    const b = b64uDecode(v);
    if (!b || b.length < min || b.length > max) throw new Invalid("bad_field", f);
    return b;
  },
  int: (min, max) => (v, f) => {
    if (typeof v !== "number" || !Number.isSafeInteger(v) || v < min || v > max) throw new Invalid("bad_field", f);
    return v;
  },
  bool: () => (v, f) => {
    if (typeof v !== "boolean") throw new Invalid("bad_field", f);
    return v;
  },
  oneOf: (values) => (v, f) => {
    if (typeof v !== "string" || !values.includes(v)) throw new Invalid("bad_field", f);
    return v;
  },
  text: (re, maxLen) => (v, f) => {
    if (typeof v !== "string" || v.length > maxLen || !re.test(v)) throw new Invalid("bad_field", f);
    return v;
  },
  rawText: (maxLen) => (v, f) => {
    if (typeof v !== "string" || v.length > maxLen) throw new Invalid("bad_field", f);
    return v;
  },
  list: (item, max) => (v, f) => {
    if (!Array.isArray(v) || v.length > max) throw new Invalid("bad_field", f);
    return v.map((x) => item(x, f));
  },
  object: (schema) => (v, f) => checkObject(schema, v, f),
  // "host" or a 16-byte tag
  target: () => (v, f) => {
    if (v === "host") return "host";
    const b = b64uExact(v, 16);
    if (!b) throw new Invalid("bad_field", f);
    return v;
  },
};

export const opt = (type) => Object.assign((v, f) => type(v, f), { optional: true });

// schema: { key: type } (type marked optional with opt()).
export function checkObject(schema, value, field) {
  if (value === null || typeof value !== "object" || Array.isArray(value)) throw new Invalid("bad_field", field);
  for (const k of Object.keys(value)) if (!Object.hasOwn(schema, k)) throw new Invalid("unknown_key");
  const out = {};
  for (const [k, type] of Object.entries(schema)) {
    if (!Object.hasOwn(value, k)) {
      if (type.optional) continue;
      throw new Invalid("missing_key", k);
    }
    out[k] = type(value[k], k);
  }
  return out;
}

export function depthOk(v, depth = 1) {
  if (v === null || typeof v !== "object") return true;
  if (depth > MAX_DEPTH) return false;
  for (const x of Array.isArray(v) ? v : Object.values(v)) if (!depthOk(x, depth + 1)) return false;
  return true;
}

// JSON text -> checked object. Throws Invalid("bad_json" | "too_deep" | ...).
export function parseChecked(text, schema) {
  let v;
  try {
    v = JSON.parse(text);
  } catch {
    throw new Invalid("bad_json");
  }
  if (v === null || typeof v !== "object" || Array.isArray(v)) throw new Invalid("bad_json");
  if (!depthOk(v)) throw new Invalid("too_deep");
  return checkObject(schema, v);
}
