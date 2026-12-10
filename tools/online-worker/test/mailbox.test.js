import { describe, it, expect } from "vitest";
import { evictDurableObject } from "cloudflare:test";
import { registered, newIdentity, post, ownerBody, mboxSocket, mboxStub, Sock, blob, b64uEncode, randomBytes, freshIp } from "./helpers.js";

const newMbox = () => randomBytes(16);
const put = (mbox, extra = {}, ip) => post("/v1/mbox/put", { mbox: b64uEncode(mbox), to: "host", blob: blob(), ...extra }, ip);

describe("hello slot and take (PROTOCOL 1.9)", () => {
  it("the first owner key holds the slot; another key's hello is refused", async () => {
    const host = await newIdentity();
    const other = await newIdentity();
    const mbox = newMbox();
    expect((await post("/v1/mbox/hello", await ownerBody(host, mbox, { blob: blob() }))).status).toBe(200);
    const r = await post("/v1/mbox/hello", await ownerBody(other, mbox, { blob: blob() }));
    expect(r.status).toBe(409);
    expect(r.json.error).toBe("slot_taken");
    // the owner refreshes freely
    expect((await post("/v1/mbox/hello", await ownerBody(host, mbox, { blob: blob() }))).status).toBe(200);
  });

  it("the slot frees for another key 120 s + 10 min after the last refresh (grace period)", async () => {
    const host = await newIdentity();
    const other = await newIdentity();
    const mbox = newMbox();
    await post("/v1/mbox/hello", await ownerBody(host, mbox, { blob: blob() }));
    await mboxStub(mbox).testHook("clock", 121_000);
    expect((await post("/v1/mbox/hello", await ownerBody(other, mbox, { blob: blob() }))).json.error).toBe("slot_taken");
    await mboxStub(mbox).testHook("clock", 121_000 + 600_000);
    expect((await post("/v1/mbox/hello", await ownerBody(other, mbox, { blob: blob() }))).status).toBe(200);
  });

  it("only the owner takes; a take empties the host blobs", async () => {
    const host = await newIdentity();
    const thief = await newIdentity();
    const mbox = newMbox();
    await post("/v1/mbox/hello", await ownerBody(host, mbox, { blob: blob() }));
    const b1 = blob(120);
    await put(mbox, { blob: b1 });
    const t1 = await post("/v1/mbox/take", await ownerBody(thief, mbox));
    expect(t1.status).toBe(403);
    expect(t1.json.error).toBe("not_owner");
    const t2 = await post("/v1/mbox/take", await ownerBody(host, mbox));
    expect(t2.json.blobs.map((b) => b.blob)).toEqual([b1]);
    expect((await post("/v1/mbox/take", await ownerBody(host, mbox))).json.blobs).toEqual([]);
  });

  it("refuses bad, stale and replayed owner signatures before the object", async () => {
    const host = await newIdentity();
    const mbox = newMbox();
    const bad = await post("/v1/mbox/take", await ownerBody(host, mbox, {}, { mutate: (s) => ((s[0] ^= 1), s) }));
    expect(bad.json.error).toBe("bad_sig");
    const stale = await post("/v1/mbox/take", await ownerBody(host, mbox, {}, { ts: Date.now() - 121_000 }));
    expect(stale.json.error).toBe("stale");
    await post("/v1/mbox/hello", await ownerBody(host, mbox, { blob: blob() }));
    const nonce = randomBytes(16);
    const body = await ownerBody(host, mbox, {}, { nonce });
    expect((await post("/v1/mbox/take", body)).status).toBe(200);
    expect((await post("/v1/mbox/take", body)).json.error).toBe("replay");
  });
});

describe("blobs", () => {
  it("guests fetch the hello and the blobs addressed to their tag", async () => {
    const host = await newIdentity();
    const mbox = newMbox();
    const tag = randomBytes(16);
    const hello = blob(200);
    await post("/v1/mbox/hello", await ownerBody(host, mbox, { blob: hello }));
    const forGuest = blob(90);
    await put(mbox, { to: b64uEncode(tag), blob: forGuest });
    await put(mbox, { to: b64uEncode(randomBytes(16)) });
    const r = await post("/v1/mbox/fetch", { mbox: b64uEncode(mbox), tag: b64uEncode(tag) });
    expect(r.json.hello).toEqual({ owner_pub: b64uEncode(host.sign.pub), blob: hello });
    expect(r.json.blobs.map((b) => b.blob)).toEqual([forGuest]);
  });

  it("the 65th live blob is refused; a slot replaces its blob without counting", async () => {
    const mbox = newMbox();
    const slot = b64uEncode(randomBytes(16));
    const ip = freshIp();
    for (let i = 0; i < 3; i++) expect((await put(mbox, { slot }, ip)).status).toBe(200);
    for (let i = 0; i < 63; i++) {
      if (i === 50) await mboxStub(mbox).testHook("clock", 61_000); // a new minute of writes (blobs live 120 s)
      expect((await put(mbox, {}, freshIp())).status).toBe(200);
    }
    const r = await put(mbox, {}, freshIp());
    expect(r.status).toBe(429);
    expect(r.json.error).toBe("mbox_full");
  });

  it("guest writes: 60 a minute, then only sources under 4, up to 120", async () => {
    const mbox = newMbox();
    const slot = b64uEncode(randomBytes(16));
    // the owner's socket takes every host blob at once, so only the write budget counts here
    const host = await newIdentity();
    await post("/v1/mbox/hello", await ownerBody(host, mbox, { blob: blob() }));
    const sh = await mboxSocket(host, mbox);
    const busy = [];
    for (let k = 0; k < 15; k++) {
      const ip = freshIp();
      busy.push(ip);
      for (let i = 0; i < 4; i++) expect((await put(mbox, { slot }, ip)).status).toBe(200);
    }
    expect((await put(mbox, { slot }, busy[0])).json.error).toBe("mbox_rate");
    let ok = 0;
    for (let i = 0; i < 61; i++) if ((await put(mbox, { slot }, freshIp())).status === 200) ok++;
    expect(ok).toBe(59); // the host's first hello (a claim) + 60 + 59 = the hard 120
    const r = await put(mbox, { slot }, freshIp());
    expect(r.json.error).toBe("mbox_rate");
    sh.close();
  });

  it("blobs expire after 120 s", async () => {
    const mbox = newMbox();
    const tag = randomBytes(16);
    await put(mbox, { to: b64uEncode(tag) });
    await mboxStub(mbox).testHook("clock", 121_000);
    const r = await post("/v1/mbox/fetch", { mbox: b64uEncode(mbox), tag: b64uEncode(tag) });
    expect(r.json.blobs).toEqual([]);
  });
});

describe("mailbox sockets", () => {
  it("pushes host blobs to the owner's socket and tagged blobs to members", async () => {
    const host = await registered();
    const member = await registered();
    const mbox = newMbox();
    const tag = randomBytes(16);
    await post("/v1/mbox/hello", await ownerBody(host, mbox, { blob: blob() }));
    const sh = await mboxSocket(host, mbox);
    expect(sh.ready.owner).toBe(true);
    const sm = await mboxSocket(member, mbox, tag);
    expect(sm.ready.owner).toBe(false);
    await sm.next("hello");
    const g = blob(70);
    await put(mbox, { blob: g });
    expect((await sh.next("blob")).blob).toBe(g);
    expect(await sm.none("blob")).toBe(true);
    // pushed host blobs count as taken
    expect((await post("/v1/mbox/take", await ownerBody(host, mbox))).json.blobs).toEqual([]);
    // the host puts relay candidates for the member over its socket
    const relay = blob(150);
    sh.send({ type: "put", to: b64uEncode(tag), blob: relay });
    expect((await sm.next("blob")).blob).toBe(relay);
    await sh.next("put_ok");
    // a member's hello for a slot it does not own is refused
    sm.send({ type: "hello", blob: blob() });
    expect((await sm.next("error")).code).toBe("slot_taken");
    sh.close();
    sm.close();
  });

  it("blobs posted before the owner connects are delivered at auth", async () => {
    const host = await registered();
    const mbox = newMbox();
    await post("/v1/mbox/hello", await ownerBody(host, mbox, { blob: blob() }));
    const g = blob(64);
    await put(mbox, { blob: g });
    const sh = await mboxSocket(host, mbox);
    expect((await sh.next("blob")).blob).toBe(g);
    sh.close();
  });

  it("the hello outlives its 120 s while the owner's socket is open", async () => {
    const host = await registered();
    const other = await newIdentity();
    const mbox = newMbox();
    const hello = blob(100);
    await post("/v1/mbox/hello", await ownerBody(host, mbox, { blob: hello }));
    const sh = await mboxSocket(host, mbox);
    await mboxStub(mbox).testHook("clock", 300_000);
    const r = await post("/v1/mbox/fetch", { mbox: b64uEncode(mbox), tag: b64uEncode(randomBytes(16)) });
    expect(r.json.hello.blob).toBe(hello);
    expect((await post("/v1/mbox/hello", await ownerBody(other, mbox, { blob: blob() }))).json.error).toBe("slot_taken");
    sh.close();
  });

  it("refuses a 19th socket at the door (16 places + 2 for the owner)", async () => {
    const mbox = newMbox();
    const socks = [];
    for (let i = 0; i < 18; i++) {
      const s = await Sock.open("/v1/ws/mbox", freshIp(), { "NW-Mbox": b64uEncode(mbox) });
      expect(s.status).toBe(101);
      socks.push(s);
    }
    const s19 = await Sock.open("/v1/ws/mbox", freshIp(), { "NW-Mbox": b64uEncode(mbox) });
    expect(s19.status).toBe(429);
    for (const s of socks) s.close();
  });

  it("refuses a socket without a valid NW-Mbox header", async () => {
    const s = await Sock.open("/v1/ws/mbox", freshIp(), { "NW-Mbox": "short" });
    expect(s.status).toBe(400);
  });

  it("after a restart the owner re-sends its hello and senders re-post", async () => {
    const host = await registered();
    const mbox = newMbox();
    await post("/v1/mbox/hello", await ownerBody(host, mbox, { blob: blob() }));
    const sh = await mboxSocket(host, mbox);
    await evictDurableObject(mboxStub(mbox));
    // a stranger cannot grab the slot while the owner's socket is open, even with the hello gone
    const other = await newIdentity();
    expect((await post("/v1/mbox/hello", await ownerBody(other, mbox, { blob: blob() }))).json.error).toBe("slot_taken");
    await sh.next("resync");
    sh.send({ type: "hello", blob: blob() });
    await sh.next("hello_ok");
    const g = blob(64);
    await put(mbox, { blob: g });
    expect((await sh.next("blob")).blob).toBe(g);
    sh.close();
  });
});
