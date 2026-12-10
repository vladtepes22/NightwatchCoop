// Display text cleaning (friends-security 4 D, used for the lobby's mods label): NFC; drop control, format,
// private-use, surrogate and unassigned code points; at most 2 combining marks in a row; whitespace collapsed;
// at most `max` text elements.

const DROP = /[\p{Cc}\p{Cf}\p{Co}\p{Cs}\p{Cn}]/gu;
const MARK = /\p{M}/u;

export function cleanLabel(text, max) {
  let s = text.normalize("NFC").replace(DROP, "");
  let out = "";
  let run = 0;
  for (const ch of s) {
    if (MARK.test(ch)) {
      if (++run > 2) continue;
    } else run = 0;
    out += ch;
  }
  out = out.replace(/\s+/gu, " ").trim();
  const parts = graphemes(out);
  if (parts.length > max) out = parts.slice(0, max).join("").trim();
  return out;
}

function graphemes(s) {
  if (typeof Intl !== "undefined" && Intl.Segmenter) {
    return Array.from(new Intl.Segmenter("en", { granularity: "grapheme" }).segment(s), (x) => x.segment);
  }
  return Array.from(s);
}
