#!/usr/bin/env node
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { createRequire } from "node:module";

const wasmDir = path.resolve(process.argv[2] || "build/wasm");
const jsPath = path.join(wasmDir, "gdpm.js");
const wasmPath = path.join(wasmDir, "gdpm.wasm");
assert.ok(fs.existsSync(jsPath), `Missing ${jsPath}`);
assert.ok(fs.existsSync(wasmPath), `Missing ${wasmPath}`);

const require = createRequire(import.meta.url);
const createGdpmModule = require(jsPath);
const { createOpfsVfs } = require(path.resolve("web/playground/opfs-vfs.js"));
const wasmBinary = fs.readFileSync(wasmPath);

function createMockOpfsStorage() {
  const rootNode = { kind: "directory", name: "", children: new Map() };
  let openHandles = 0;

  function makeNotFound(name) {
    const err = new Error(`Not found: ${name}`);
    err.name = "NotFoundError";
    return err;
  }

  function makeFileHandle(node) {
    return {
      kind: "file",
      name: node.name,
      async getFile() {
        const copy = new Uint8Array(node.data);
        return {
          size: copy.length,
          async arrayBuffer() {
            return copy.buffer;
          },
        };
      },
      async createSyncAccessHandle() {
        if (node.locked) {
          const err = new Error(`File locked: ${node.name}`);
          err.name = "NoModificationAllowedError";
          throw err;
        }
        node.locked = true;
        openHandles += 1;
        let closed = false;
        return {
          truncate(newSize) {
            if (closed) throw new Error("Handle closed");
            if (newSize === 0) {
              node.data = new Uint8Array(0);
            } else if (newSize < node.data.length) {
              node.data = node.data.slice(0, newSize);
            } else {
              const expanded = new Uint8Array(newSize);
              expanded.set(node.data);
              node.data = expanded;
            }
          },
          write(buffer, options) {
            if (closed) throw new Error("Handle closed");
            const offset = options && typeof options.at === "number" ? options.at : 0;
            const src = buffer instanceof Uint8Array ? buffer : new Uint8Array(buffer);
            const needed = offset + src.length;
            if (needed > node.data.length) {
              const next = new Uint8Array(needed);
              next.set(node.data);
              node.data = next;
            }
            node.data.set(src, offset);
            return src.length;
          },
          flush() {
            if (closed) throw new Error("Handle closed");
          },
          close() {
            if (!closed) {
              closed = true;
              node.locked = false;
              openHandles -= 1;
            }
          },
        };
      },
    };
  }

  function makeDirHandle(dirNode) {
    return {
      kind: "directory",
      name: dirNode.name,
      async getDirectoryHandle(name, options) {
        let child = dirNode.children.get(name);
        if (!child) {
          if (options && options.create) {
            child = { kind: "directory", name, children: new Map() };
            dirNode.children.set(name, child);
          } else {
            throw makeNotFound(name);
          }
        }
        if (child.kind !== "directory") {
          const err = new Error(`${name} is not a directory`);
          err.name = "TypeMismatchError";
          throw err;
        }
        return makeDirHandle(child);
      },
      async getFileHandle(name, options) {
        let child = dirNode.children.get(name);
        if (!child) {
          if (options && options.create) {
            child = { kind: "file", name, data: new Uint8Array(0), locked: false };
            dirNode.children.set(name, child);
          } else {
            throw makeNotFound(name);
          }
        }
        if (child.kind !== "file") {
          const err = new Error(`${name} is not a file`);
          err.name = "TypeMismatchError";
          throw err;
        }
        return makeFileHandle(child);
      },
      async removeEntry(name) {
        if (!dirNode.children.has(name)) {
          throw makeNotFound(name);
        }
        dirNode.children.delete(name);
      },
      async *entries() {
        for (const [name, child] of dirNode.children.entries()) {
          yield [name, child.kind === "directory" ? makeDirHandle(child) : makeFileHandle(child)];
        }
      },
    };
  }

  function sumBytes(node) {
    if (node.kind === "file") return node.data.length;
    let total = 0;
    for (const child of node.children.values()) total += sumBytes(child);
    return total;
  }

  return {
    rootNode,
    getOpenHandles: () => openHandles,
    storageApi: {
      async getDirectory() {
        return makeDirHandle(rootNode);
      },
      async estimate() {
        return { usage: sumBytes(rootNode), quota: 1024 * 1024 * 1024 };
      },
    },
  };
}

function execJson(Module, req, config = { host_engine_flavor: "standard", host_godot_version: "4.7.2" }) {
  return JSON.parse(
    Module.ccall("gdpm_wasm_exec_with_config", "string", ["string", "string"], [JSON.stringify(config), JSON.stringify(req)])
  );
}

function seedRegistry(Module) {
  const FS = Module.FS;
  FS.mkdirTree("/registry/archives");
  FS.mkdirTree("/registry_src/godot-ui");
  FS.writeFile(
    "/registry_src/godot-ui/godot.json",
    JSON.stringify({
      name: "godot-ui",
      version: "2.1.0",
      godot_version: ">=4.7.0 <4.8.0",
      engine_flavor: "standard",
    }, null, 2) + "\n"
  );
  FS.writeFile("/registry_src/godot-ui/plugin.gd", "extends EditorPlugin\n");
  const packed = execJson(Module, { command: "pack", project: "/registry_src/godot-ui", out: "/registry/archives" });
  assert.equal(packed.ok, true, JSON.stringify(packed));
  FS.writeFile(
    "/registry/index.json",
    JSON.stringify({
      index_version: 1,
      name: "test-registry",
      layout: "inline",
      packages: { "godot-ui": { latest: "2.1.0" } },
      package_details: {
        "godot-ui": {
          schema_version: 1,
          name: "godot-ui",
          versions: {
            "2.1.0": {
              godot_version: ">=4.7.0 <4.8.0",
              engine_flavor: "standard",
              download_url: "file:///registry/archives/godot-ui-2.1.0.zip",
              archive_sha256: packed.data.archive_sha256,
            },
          },
        },
      },
    }, null, 2) + "\n"
  );
}

const mock = createMockOpfsStorage();

const mod1 = await createGdpmModule({ wasmBinary });
const vfs1 = createOpfsVfs(mod1.FS, { storageApi: mock.storageApi, namespace: "gdpm-test-v1" });
const backend1 = await vfs1.init("opfs");
assert.equal(backend1, "opfs-sync-handle");
vfs1.mountPoint("/workspace", "workspace", 0o755);
vfs1.mountPoint("/store", "store", 0o700);
seedRegistry(mod1);

mod1.FS.writeFile(
  "/workspace/godot.json",
  JSON.stringify({
    name: "opfs-demo",
    version: "0.1.0",
    godot_version: ">=4.7.0 <5.0.0",
    engine_flavor: "standard",
    install_root: "res://addons",
    registries: { default: "file:///registry/index.json" },
    dependencies: { "godot-ui": { source: "registry", version: "^2.1.0" } },
  }, null, 2) + "\n"
);

const install1 = execJson(mod1, { command: "install", project: "/workspace", store_dir: "/store" });
assert.equal(install1.ok, true, JSON.stringify(install1));
await vfs1.syncAll(false);
assert.equal(mock.getOpenHandles(), 0, "OPFS sync handles leaked after install sync");

const nsNode = mock.rootNode.children.get("gdpm-test-v1");
assert.ok(nsNode, "Missing OPFS namespace dir");
const wsNode = nsNode.children.get("workspace");
const storeNode = nsNode.children.get("store");
const metaNode = nsNode.children.get("_meta");
assert.ok(wsNode.children.has("godot-lock.json"), "godot-lock.json not persisted in OPFS");
assert.equal(wsNode.children.has(".gdpm_opfs_meta.json"), false, "Legacy workspace OPFS meta sidecar must not exist in mirrored tree");
assert.equal(storeNode.children.has(".gdpm_opfs_meta.json"), false, "Legacy store OPFS meta sidecar must not exist in mirrored tree");
assert.ok(metaNode && metaNode.children.has("workspace.json"), "Missing workspace OPFS meta sidecar under _meta/");
assert.ok(metaNode && metaNode.children.has("store.json"), "Missing store OPFS meta sidecar under _meta/");
const storeMeta = JSON.parse(new TextDecoder().decode(metaNode.children.get("store.json").data));
const blobRelKeys = Object.keys(storeMeta.modes).filter((key) => key.startsWith("files/"));
assert.ok(blobRelKeys.length > 0, "Expected persisted CAS blobs in store meta");
assert.equal(storeMeta.modes[blobRelKeys[0]], 0o444, "Expected CAS blob mode 0o444 preserved");

const mod2 = await createGdpmModule({ wasmBinary });
const vfs2 = createOpfsVfs(mod2.FS, { storageApi: mock.storageApi, namespace: "gdpm-test-v1" });
await vfs2.init("opfs");
vfs2.mountPoint("/workspace", "workspace", 0o755);
vfs2.mountPoint("/store", "store", 0o700);
await vfs2.syncAll(true);
const stats2 = await vfs2.getStats();
assert.equal(stats2.hydratedFromOpfs, true, "Expected Instance 2 to hydrate from OPFS");
assert.equal(mock.getOpenHandles(), 0, "OPFS sync handles leaked after populate");
assert.throws(() => mod2.FS.stat("/store/.gdpm_opfs_meta.json"), "Meta sidecar must not leak into /store VFS");

const ci2 = execJson(mod2, { command: "ci-install", project: "/workspace", store_dir: "/store", offline: true, frozen_lockfile: true });
assert.equal(ci2.ok, true, JSON.stringify(ci2));
const verify2 = execJson(mod2, { command: "store_verify", project: "/workspace", store_dir: "/store" });
assert.equal(verify2.ok, true, JSON.stringify(verify2));

const blobFullPath = "/store/" + blobRelKeys[0];
const origBytes = mod2.FS.readFile(blobFullPath);
const sameLenTamper = new Uint8Array(origBytes.length).fill(0x58);
mod2.FS.chmod(blobFullPath, 0o644);
mod2.FS.writeFile(blobFullPath, sameLenTamper);
await vfs2.syncAll(false);
const statsTamper = await vfs2.getStats();
assert.ok(statsTamper.lastSyncDelta.updated >= 1, "Same-size overwrite must be detected by fnv1a32");

const mod3 = await createGdpmModule({ wasmBinary });
const vfs3 = createOpfsVfs(mod3.FS, { storageApi: mock.storageApi, namespace: "gdpm-test-v1" });
await vfs3.init("opfs");
vfs3.mountPoint("/workspace", "workspace", 0o755);
vfs3.mountPoint("/store", "store", 0o700);
await vfs3.syncAll(true);
const verify3 = execJson(mod3, { command: "store_verify", project: "/workspace", store_dir: "/store" });
assert.equal(verify3.ok, false, "Expected corrupted CAS blob to fail across reload");
assert.equal(verify3.error.code, "ERR_HASH_MISMATCH", JSON.stringify(verify3));

await vfs3.wipeOpfs();
const wipedStats = await vfs3.getStats();
assert.equal(wipedStats.opfsFiles, 0, "Expected OPFS files to be 0 after wipeOpfs");

const modDel1 = await createGdpmModule({ wasmBinary });
const vfsDel1 = createOpfsVfs(modDel1.FS, { storageApi: mock.storageApi, namespace: "gdpm-del-v1" });
assert.equal(await vfsDel1.init("opfs"), "opfs-sync-handle");
vfsDel1.mountPoint("/workspace", "workspace", 0o755);
vfsDel1.mountPoint("/store", "store", 0o700);
modDel1.FS.writeFile("/workspace/keep.txt", "keep");
modDel1.FS.writeFile("/workspace/drop.txt", "drop");
modDel1.FS.symlink("/workspace/keep.txt", "/workspace/link_to_keep.txt");
await vfsDel1.syncAll(false);
assert.ok(mock.rootNode.children.get("gdpm-del-v1").children.get("workspace").children.has("keep.txt"));
assert.ok(mock.rootNode.children.get("gdpm-del-v1").children.get("workspace").children.has("drop.txt"));
assert.equal(mock.rootNode.children.get("gdpm-del-v1").children.get("workspace").children.has("link_to_keep.txt"), false, "Symlink must be skipped via lstat");

modDel1.FS.unlink("/workspace/drop.txt");
await vfsDel1.syncAll(false);
assert.equal(mock.rootNode.children.get("gdpm-del-v1").children.get("workspace").children.has("drop.txt"), false, "Deleted file must be removed from OPFS");

const modDel2 = await createGdpmModule({ wasmBinary });
const vfsDel2 = createOpfsVfs(modDel2.FS, { storageApi: mock.storageApi, namespace: "gdpm-del-v1" });
await vfsDel2.init("opfs");
vfsDel2.mountPoint("/workspace", "workspace", 0o755);
vfsDel2.mountPoint("/store", "store", 0o700);
await vfsDel2.syncAll(true);
assert.ok(modDel2.FS.stat("/workspace/keep.txt"));
assert.throws(() => modDel2.FS.stat("/workspace/drop.txt"), "Deleted file must not reappear after reload");

await vfsDel2.setBackend("memfs");
modDel2.FS.unlink("/workspace/keep.txt");
modDel2.FS.writeFile("/workspace/fresh.txt", "fresh");
await vfsDel2.setBackend("opfs");
const delWsNode = mock.rootNode.children.get("gdpm-del-v1").children.get("workspace");
assert.equal(delWsNode.children.has("keep.txt"), false, "OPFS->MEMFS->OPFS must not resurrect deleted ghost file");
assert.ok(delWsNode.children.has("fresh.txt"), "OPFS->MEMFS->OPFS must persist newly created file");
await vfsDel2.wipeOpfs();

let abortedCount = 0;
let closedCount = 0;
function createWritableOnlyMock() {
  const root = { kind: "directory", name: "", children: new Map() };
  let failWrites = false;
  function makeFile(node) {
    return {
      kind: "file",
      name: node.name,
      async getFile() {
        const copy = new Uint8Array(node.data);
        return { size: copy.length, async arrayBuffer() { return copy.buffer; } };
      },
      async createWritable() {
        return {
          async write(bytes) {
            if (failWrites && node.name !== ".gdpm_opfs_probe") {
              throw new Error("Simulated quota error");
            }
            node.data = bytes instanceof Uint8Array ? new Uint8Array(bytes) : new Uint8Array(bytes);
          },
          async abort() {
            abortedCount += 1;
          },
          async close() {
            closedCount += 1;
          },
        };
      },
    };
  }
  function makeDir(dirNode) {
    return {
      kind: "directory",
      name: dirNode.name,
      async getDirectoryHandle(name, opts) {
        let child = dirNode.children.get(name);
        if (!child) {
          if (opts && opts.create) {
            child = { kind: "directory", name, children: new Map() };
            dirNode.children.set(name, child);
          } else {
            const err = new Error(name);
            err.name = "NotFoundError";
            throw err;
          }
        }
        return makeDir(child);
      },
      async getFileHandle(name, opts) {
        let child = dirNode.children.get(name);
        if (!child) {
          if (opts && opts.create) {
            child = { kind: "file", name, data: new Uint8Array(0) };
            dirNode.children.set(name, child);
          } else {
            const err = new Error(name);
            err.name = "NotFoundError";
            throw err;
          }
        }
        return makeFile(child);
      },
      async removeEntry(name) {
        dirNode.children.delete(name);
      },
      async *entries() {
        for (const [name, child] of dirNode.children.entries()) {
          yield [name, child.kind === "directory" ? makeDir(child) : makeFile(child)];
        }
      },
    };
  }
  return {
    setFailWrites: (v) => { failWrites = v; },
    storageApi: {
      async getDirectory() { return makeDir(root); },
      async estimate() { return { usage: 0, quota: 1024 * 1024 }; },
    },
  };
}

const wMock = createWritableOnlyMock();
const modW = await createGdpmModule({ wasmBinary });
const vfsW = createOpfsVfs(modW.FS, { storageApi: wMock.storageApi, namespace: "gdpm-writable-v1" });
assert.equal(await vfsW.init("opfs"), "opfs-writable");
vfsW.mountPoint("/workspace", "workspace", 0o755);
vfsW.mountPoint("/store", "store", 0o700);
const probeClosed = closedCount;
wMock.setFailWrites(true);
modW.FS.writeFile("/workspace/boom.txt", "boom");
await assert.rejects(() => vfsW.syncAll(false), /Simulated quota error/);
assert.equal(abortedCount, 1, "Expected createWritable abort() to be called on write failure");
assert.equal(closedCount, probeClosed, "Expected createWritable close() NOT to be called on write failure");

const modFallback = await createGdpmModule({ wasmBinary });
const vfsFallback = createOpfsVfs(modFallback.FS, { storageApi: null });
const fallbackBackend = await vfsFallback.init("opfs");
assert.equal(fallbackBackend, "memfs");
vfsFallback.mountPoint("/workspace", "workspace", 0o755);
vfsFallback.mountPoint("/store", "store", 0o700);
await vfsFallback.syncAll(false);

const modCollision1 = await createGdpmModule({ wasmBinary });
const vfsCollision1 = createOpfsVfs(modCollision1.FS, { storageApi: mock.storageApi, namespace: "gdpm-edge-v1" });
assert.equal(await vfsCollision1.init("opfs"), "opfs-sync-handle");
vfsCollision1.mountPoint("/workspace", "workspace", 0o755);
vfsCollision1.mountPoint("/store", "store", 0o700);
modCollision1.FS.mkdirTree("/workspace/.gdpm_opfs_meta.json");
modCollision1.FS.writeFile("/workspace/.gdpm_opfs_meta.json/inside.txt", "user-dir");
modCollision1.FS.writeFile("/workspace/morph", "as-file-1");
await vfsCollision1.syncAll(false);

const modCollision2 = await createGdpmModule({ wasmBinary });
const vfsCollision2 = createOpfsVfs(modCollision2.FS, { storageApi: mock.storageApi, namespace: "gdpm-edge-v1" });
await vfsCollision2.init("opfs");
vfsCollision2.mountPoint("/workspace", "workspace", 0o755);
vfsCollision2.mountPoint("/store", "store", 0o700);
await vfsCollision2.syncAll(true);
assert.equal(
  modCollision2.FS.readFile("/workspace/.gdpm_opfs_meta.json/inside.txt", { encoding: "utf8" }),
  "user-dir",
  "User directory named .gdpm_opfs_meta.json must survive reload"
);
assert.equal(modCollision2.FS.readFile("/workspace/morph", { encoding: "utf8" }), "as-file-1");
modCollision2.FS.unlink("/workspace/morph");
modCollision2.FS.mkdirTree("/workspace/morph");
modCollision2.FS.writeFile("/workspace/morph/child.txt", "as-dir");
await vfsCollision2.syncAll(false);

const modCollision3 = await createGdpmModule({ wasmBinary });
const vfsCollision3 = createOpfsVfs(modCollision3.FS, { storageApi: mock.storageApi, namespace: "gdpm-edge-v1" });
await vfsCollision3.init("opfs");
vfsCollision3.mountPoint("/workspace", "workspace", 0o755);
vfsCollision3.mountPoint("/store", "store", 0o700);
await vfsCollision3.syncAll(true);
assert.equal(modCollision3.FS.readFile("/workspace/morph/child.txt", { encoding: "utf8" }), "as-dir");
modCollision3.FS.unlink("/workspace/morph/child.txt");
modCollision3.FS.rmdir("/workspace/morph");
modCollision3.FS.writeFile("/workspace/morph", "as-file-2");
await vfsCollision3.syncAll(false);

const modCollision4 = await createGdpmModule({ wasmBinary });
const vfsCollision4 = createOpfsVfs(modCollision4.FS, { storageApi: mock.storageApi, namespace: "gdpm-edge-v1" });
await vfsCollision4.init("opfs");
vfsCollision4.mountPoint("/workspace", "workspace", 0o755);
vfsCollision4.mountPoint("/store", "store", 0o700);
await vfsCollision4.syncAll(true);
assert.equal(modCollision4.FS.readFile("/workspace/morph", { encoding: "utf8" }), "as-file-2");
await vfsCollision4.wipeOpfs();

assert.equal(mock.getOpenHandles(), 0, "All OPFS sync handles must be closed");
console.log(`[PASS] OPFS VFS end-to-end tests passed (${blobRelKeys.length} CAS blobs persisted across reload, same-size tamper caught, delete/ghost/abort/symlink/meta-collision/type-morph/fallback OK)`);
