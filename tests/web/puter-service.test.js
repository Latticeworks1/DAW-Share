import test from "node:test";
import assert from "node:assert/strict";
import { createService, validateFiles, MAX_BYTES } from "../../assets/web/puter-service.js";

test("validates the whole upload batch before transferring anything", async () => {
  let calls = 0;
  const service = createService({ authToken: "test", fs: { upload: () => { calls++; } } });
  await assert.rejects(service.upload([{ name: "stem.wav", size: 12 }, { name: "large.wav", size: MAX_BYTES + 1 }]), /exceeds/);
  assert.equal(calls, 0);
  assert.throws(() => validateFiles([{ name: "../stem.wav", size: 0 }]), /Invalid/);
});

test("never implicitly authenticates or uploads while disconnected", async () => {
  let calls = 0;
  const service = createService({ authToken: null, fs: { upload: () => { calls++; } } });
  await assert.rejects(service.upload([{ name: "stem.wav", size: 12 }]), /Connect/);
  assert.equal(calls, 0);
});

test("shares with an explicit named recipient and read-only access", async () => {
  const calls = [];
  const service = createService({ authToken: "test", fs: { share: (...args) => { calls.push(args); return []; } } });
  await service.share("daw-share/stem.wav", " alice ");
  await service.share("daw-share/stem.wav", "alice@example.com");
  assert.deepEqual(calls, [
    ["daw-share/stem.wav", { username: "alice" }, "read"],
    ["daw-share/stem.wav", { email: "alice@example.com" }, "read"],
  ]);
  await assert.rejects(service.share("stem.wav", "  "), /Enter/);
});

test("paginates shares even when an intermediate page is empty", async () => {
  const cursors = [];
  const pages = [{ items: [{ name: "a.wav" }], cursor: "next" }, { items: [], cursor: "last" }, { items: [{ name: "b.mid" }] }];
  const service = createService({ authToken: "test", fs: { listShared: ({ cursor }) => { cursors.push(cursor); return pages.shift(); } } });
  assert.deepEqual(await service.listShared(), [{ name: "a.wav" }, { name: "b.mid" }]);
  assert.deepEqual(cursors, [undefined, "next", "last"]);
});

test("rejects oversized downloads before fetching bytes and after size changes", async () => {
  let reads = 0;
  const fs = { stat: () => ({ size: MAX_BYTES + 1 }), read: () => { reads++; return { size: MAX_BYTES + 1 }; } };
  const service = createService({ authToken: "test", fs });
  await assert.rejects(service.read("stem.wav"), /exceeds/);
  assert.equal(reads, 0);
  fs.stat = () => ({ size: 12 });
  await assert.rejects(service.read("stem.wav"), /exceeds/);
  assert.equal(reads, 1);
});

test("accepts a directory created concurrently but surfaces backend failure", async () => {
  let attempts = 0;
  const fs = { stat: () => { if (++attempts === 1) throw new Error("missing"); return {}; }, mkdir: () => { throw new Error("already exists"); } };
  await createService({ authToken: "test", fs }).ensureFolder();
  fs.stat = () => { throw new Error("unauthorized"); };
  fs.mkdir = () => { throw new Error("permission denied"); };
  await assert.rejects(createService({ authToken: "test", fs }).ensureFolder(), /permission denied/);
});

test("preserves existing filenames instead of overwriting", async () => {
  const calls = [];
  const service = createService({ authToken: "test", fs: { upload: (...args) => { calls.push(args); return {}; } } });
  await service.upload([{ name: "stem.wav", size: 0 }]);
  assert.deepEqual(calls[0][2], { overwrite: false, dedupeName: true });
});
