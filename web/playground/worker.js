/* global importScripts, createGdpmModule, createOpfsVfs */
const WORKSPACE_ROOT = "/workspace";
const STORE_ROOT = "/store";
const REGISTRY_ROOT = "/registry";
const REGISTRY_SRC_ROOT = "/registry_src";

let wasmModule = null;
let fsApi = null;
let vfsController = null;
let registryPackages = [];

function ensureDir(dirPath, mode) {
  const parts = dirPath.split("/").filter(Boolean);
  let current = "";
  for (const part of parts) {
    current += "/" + part;
    try {
      fsApi.stat(current);
    } catch {
      fsApi.mkdir(current, mode === undefined ? 0o755 : mode);
    }
  }
  if (mode !== undefined) {
    fsApi.chmod(dirPath, mode);
  }
}

function parentDir(filePath) {
  const idx = filePath.lastIndexOf("/");
  if (idx <= 0) return "/";
  return filePath.slice(0, idx);
}

function writeTextFile(filePath, content) {
  ensureDir(parentDir(filePath));
  fsApi.writeFile(filePath, content);
}

function removeTree(targetPath) {
  let stat;
  try {
    stat = fsApi.stat(targetPath);
  } catch {
    return;
  }
  if (fsApi.isDir(stat.mode)) {
    for (const name of fsApi.readdir(targetPath)) {
      if (name === "." || name === "..") continue;
      removeTree((targetPath === "/" ? "" : targetPath) + "/" + name);
    }
    fsApi.rmdir(targetPath);
  } else {
    fsApi.unlink(targetPath);
  }
}

function listFilesRecursive(dirPath, includeBinary) {
  const output = [];
  let entries;
  try {
    entries = fsApi.readdir(dirPath);
  } catch {
    return output;
  }
  for (const name of entries) {
    if (name === "." || name === "..") continue;
    const fullPath = (dirPath === "/" ? "" : dirPath) + "/" + name;
    let stat;
    try {
      stat = fsApi.stat(fullPath);
    } catch {
      continue;
    }
    if (fsApi.isDir(stat.mode)) {
      output.push(...listFilesRecursive(fullPath, includeBinary));
    } else if (includeBinary || !fullPath.endsWith(".zip")) {
      output.push({ path: fullPath, size: stat.size });
    }
  }
  output.sort((left, right) => left.path.localeCompare(right.path));
  return output;
}

function readTextSafe(filePath) {
  try {
    const bytes = fsApi.readFile(filePath);
    if (filePath.endsWith(".zip")) {
      return { binary: true, size: bytes.length, content: `[Binary archive: ${bytes.length} bytes]` };
    }
    const text = new TextDecoder("utf-8", { fatal: false }).decode(bytes);
    return { binary: false, size: bytes.length, content: text };
  } catch (error) {
    return { binary: false, size: 0, content: "", error: String(error) };
  }
}

function execCore(req, config) {
  const safeConfig = config || { host_engine_flavor: "standard", host_godot_version: "4.7.2" };
  const start = performance.now();
  const raw = wasmModule.ccall(
    "gdpm_wasm_exec_with_config",
    "string",
    ["string", "string"],
    [JSON.stringify(safeConfig), JSON.stringify(req)]
  );
  const elapsedMs = Math.max(0, Math.round((performance.now() - start) * 100) / 100);
  return { envelope: JSON.parse(raw), elapsedMs };
}

function buildMinimalZip(entries) {
  const encoder = new TextEncoder();
  const crcTable = new Uint32Array(256);
  for (let idx = 0; idx < 256; idx += 1) {
    let value = idx;
    for (let bit = 0; bit < 8; bit += 1) {
      value = (value & 1) !== 0 ? (0xedb88320 ^ (value >>> 1)) : (value >>> 1);
    }
    crcTable[idx] = value >>> 0;
  }
  const crc32 = (bytes) => {
    let crc = 0xffffffff;
    for (let idx = 0; idx < bytes.length; idx += 1) {
      crc = crcTable[(crc ^ bytes[idx]) & 0xff] ^ (crc >>> 8);
    }
    return (crc ^ 0xffffffff) >>> 0;
  };
  const pushU16 = (target, val) => {
    target.push(val & 0xff, (val >>> 8) & 0xff);
  };
  const pushU32 = (target, val) => {
    target.push(val & 0xff, (val >>> 8) & 0xff, (val >>> 16) & 0xff, (val >>> 24) & 0xff);
  };

  const localParts = [];
  const centralParts = [];
  for (const item of entries) {
    const nameBytes = encoder.encode(item.name);
    const dataBytes = encoder.encode(item.content);
    const checksum = crc32(dataBytes);
    const localOffset = localParts.length;

    pushU32(localParts, 0x04034b50);
    pushU16(localParts, 20);
    pushU16(localParts, 0);
    pushU16(localParts, 0);
    pushU16(localParts, 0);
    pushU16(localParts, 0);
    pushU32(localParts, checksum);
    pushU32(localParts, dataBytes.length);
    pushU32(localParts, dataBytes.length);
    pushU16(localParts, nameBytes.length);
    pushU16(localParts, 0);
    for (const byte of nameBytes) localParts.push(byte);
    for (const byte of dataBytes) localParts.push(byte);

    pushU32(centralParts, 0x02014b50);
    pushU16(centralParts, 20);
    pushU16(centralParts, 20);
    pushU16(centralParts, 0);
    pushU16(centralParts, 0);
    pushU16(centralParts, 0);
    pushU16(centralParts, 0);
    pushU32(centralParts, checksum);
    pushU32(centralParts, dataBytes.length);
    pushU32(centralParts, dataBytes.length);
    pushU16(centralParts, nameBytes.length);
    pushU16(centralParts, 0);
    pushU16(centralParts, 0);
    pushU16(centralParts, 0);
    pushU16(centralParts, 0);
    pushU32(centralParts, 0o100644 << 16);
    pushU32(centralParts, localOffset);
    for (const byte of nameBytes) centralParts.push(byte);
  }

  const cdOffset = localParts.length;
  const cdSize = centralParts.length;
  const endRecord = [];
  pushU32(endRecord, 0x06054b50);
  pushU16(endRecord, 0);
  pushU16(endRecord, 0);
  pushU16(endRecord, entries.length);
  pushU16(endRecord, entries.length);
  pushU32(endRecord, cdSize);
  pushU32(endRecord, cdOffset);
  pushU16(endRecord, 0);

  return new Uint8Array([...localParts, ...centralParts, ...endRecord]);
}

function packVirtualPackage(slug, version, manifest, files) {
  const srcDir = `${REGISTRY_SRC_ROOT}/${slug}-${version}`;
  removeTree(srcDir);
  ensureDir(srcDir, 0o755);
  writeTextFile(`${srcDir}/godot.json`, JSON.stringify(manifest, null, 2) + "\n");
  for (const [relPath, body] of Object.entries(files)) {
    writeTextFile(`${srcDir}/${relPath}`, body);
  }
  const archiveDir = `${REGISTRY_ROOT}/archives`;
  const packed = execCore({ command: "pack", project: srcDir, out: archiveDir });
  if (!packed.envelope.ok) {
    throw new Error(`Failed packing ${slug}@${version}: ${JSON.stringify(packed.envelope.error)}`);
  }
  const archivePath = packed.envelope.data.archive || `${archiveDir}/${slug}-${version}.zip`;
  return {
    archiveUrl: `file://${archivePath}`,
    archiveSha256: packed.envelope.data.archive_sha256,
  };
}

function seedVirtualRegistry() {
  removeTree(REGISTRY_ROOT);
  removeTree(REGISTRY_SRC_ROOT);
  ensureDir(`${REGISTRY_ROOT}/archives`, 0o755);
  ensureDir(REGISTRY_SRC_ROOT, 0o755);

  const ui210 = packVirtualPackage(
    "godot-ui",
    "2.1.0",
    {
      name: "godot-ui",
      version: "2.1.0",
      godot_version: ">=4.7.0 <4.8.0",
      engine_flavor: "standard",
      x_metadata: { description: "Responsive UI widgets for Godot 4.7.2" },
    },
    {
      "plugin.gd": "extends EditorPlugin\n\nfunc _enter_tree() -> void:\n\tpass\n",
      "theme_tokens.gd": "extends RefCounted\n\nconst ACCENT := Color(\"#185a94\")\n",
    }
  );
  const ui220 = packVirtualPackage(
    "godot-ui",
    "2.2.0",
    {
      name: "godot-ui",
      version: "2.2.0",
      godot_version: ">=4.7.0 <4.8.0",
      engine_flavor: "standard",
      x_metadata: { description: "Responsive UI widgets with keyboard focus ring" },
    },
    {
      "plugin.gd": "extends EditorPlugin\n\nfunc _enter_tree() -> void:\n\tpass\n",
      "theme_tokens.gd": "extends RefCounted\n\nconst ACCENT := Color(\"#185a94\")\nconst FOCUS := Color(\"#68b0f0\")\n",
    }
  );
  const router130 = packVirtualPackage(
    "scene-router",
    "1.3.0",
    {
      name: "scene-router",
      version: "1.3.0",
      godot_version: ">=4.7.0 <4.8.0",
      engine_flavor: "standard",
      x_metadata: { description: "Typed scene transition router" },
      dependencies: {
        "godot-ui": { source: "registry", version: "^2.1.0" },
      },
    },
    {
      "router.gd": "extends Node\n\nfunc navigate(scene_path: String) -> void:\n\tget_tree().change_scene_to_file(scene_path)\n",
    }
  );
  const mono100 = packVirtualPackage(
    "mono-physics",
    "1.0.0",
    {
      name: "mono-physics",
      version: "1.0.0",
      godot_version: ">=4.7.0 <4.8.0",
      engine_flavor: "mono",
      x_metadata: { description: "Deterministic C# rigid body helpers for Godot_mono" },
    },
    {
      "PhysicsSolver.cs": "namespace MonoPhysics;\npublic sealed class PhysicsSolver {}\n",
    }
  );
  const fmt100 = packVirtualPackage(
    "fmt-tool",
    "1.0.0",
    {
      name: "fmt-tool",
      version: "1.0.0",
      godot_version: ">=4.7.0 <4.8.0",
      engine_flavor: "standard",
      x_metadata: { description: "Ephemeral GDScript formatter invoked via gdx" },
      bin: { "gdpm-fmt": "bin/fmt.gd" },
    },
    {
      "bin/fmt.gd": "extends SceneTree\n\nfunc _init() -> void:\n\tquit(0)\n",
    }
  );

  const evilBytes = buildMinimalZip([
    { name: "../escape.gd", content: "extends Node\n" },
  ]);
  const evilPath = `${REGISTRY_ROOT}/archives/evil-traversal-1.0.0.zip`;
  fsApi.writeFile(evilPath, evilBytes);

  const indexDoc = {
    index_version: 1,
    name: "gdpm-virtual-registry",
    layout: "inline",
    packages: {
      "godot-ui": { latest: "2.2.0", description: "Responsive UI widgets for Godot 4.7.2" },
      "scene-router": { latest: "1.3.0", description: "Typed scene transition router" },
      "mono-physics": { latest: "1.0.0", description: "Deterministic C# rigid body helpers for Godot_mono" },
      "fmt-tool": { latest: "1.0.0", description: "Ephemeral GDScript formatter invoked via gdx" },
    },
    package_details: {
      "godot-ui": {
        schema_version: 1,
        name: "godot-ui",
        description: "Responsive UI widgets for Godot 4.7.2",
        latest: "2.2.0",
        versions: {
          "2.1.0": {
            godot_version: ">=4.7.0 <4.8.0",
            engine_flavor: "standard",
            download_url: ui210.archiveUrl,
            archive_sha256: ui210.archiveSha256,
          },
          "2.2.0": {
            godot_version: ">=4.7.0 <4.8.0",
            engine_flavor: "standard",
            download_url: ui220.archiveUrl,
            archive_sha256: ui220.archiveSha256,
          },
        },
      },
      "scene-router": {
        schema_version: 1,
        name: "scene-router",
        description: "Typed scene transition router",
        latest: "1.3.0",
        versions: {
          "1.3.0": {
            godot_version: ">=4.7.0 <4.8.0",
            engine_flavor: "standard",
            download_url: router130.archiveUrl,
            archive_sha256: router130.archiveSha256,
            dependencies: {
              "godot-ui": { source: "registry", version: "^2.1.0" },
            },
          },
        },
      },
      "mono-physics": {
        schema_version: 1,
        name: "mono-physics",
        description: "Deterministic C# rigid body helpers for Godot_mono",
        latest: "1.0.0",
        versions: {
          "1.0.0": {
            godot_version: ">=4.7.0 <4.8.0",
            engine_flavor: "mono",
            download_url: mono100.archiveUrl,
            archive_sha256: mono100.archiveSha256,
          },
        },
      },
      "fmt-tool": {
        schema_version: 1,
        name: "fmt-tool",
        description: "Ephemeral GDScript formatter invoked via gdx",
        latest: "1.0.0",
        versions: {
          "1.0.0": {
            godot_version: ">=4.7.0 <4.8.0",
            engine_flavor: "standard",
            download_url: fmt100.archiveUrl,
            archive_sha256: fmt100.archiveSha256,
            bin: { "gdpm-fmt": "bin/fmt.gd" },
          },
        },
      },
    },
  };
  writeTextFile(`${REGISTRY_ROOT}/index.json`, JSON.stringify(indexDoc, null, 2) + "\n");
  registryPackages = [
    { name: "godot-ui", versions: ["2.1.0", "2.2.0"], flavor: "standard" },
    { name: "scene-router", versions: ["1.3.0"], flavor: "standard" },
    { name: "mono-physics", versions: ["1.0.0"], flavor: "mono" },
    { name: "fmt-tool", versions: ["1.0.0"], flavor: "standard" },
  ];
}

function clearMountContents(rootPath, rootMode) {
  if (vfsController) {
    vfsController.clearVfsChildren(rootPath);
  } else {
    removeTree(rootPath);
    ensureDir(rootPath, rootMode);
  }
  if (rootMode !== undefined) {
    fsApi.chmod(rootPath, rootMode);
  }
}

function resetWorkspace(files) {
  clearMountContents(WORKSPACE_ROOT, 0o755);
  clearMountContents(STORE_ROOT, 0o700);
  if (files && typeof files === "object") {
    for (const [filePath, content] of Object.entries(files)) {
      if (filePath.startsWith(WORKSPACE_ROOT + "/")) {
        writeTextFile(filePath, String(content));
      }
    }
  }
}

function hasPersistedWorkspace() {
  try {
    fsApi.stat(`${WORKSPACE_ROOT}/godot.json`);
    return true;
  } catch {
    return false;
  }
}

function snapshotFiles() {
  return {
    workspace: listFilesRecursive(WORKSPACE_ROOT, true),
    store: listFilesRecursive(STORE_ROOT, true),
    registry: listFilesRecursive(REGISTRY_ROOT, true),
  };
}

function tamperFirstCasBlob() {
  const blobs = listFilesRecursive(`${STORE_ROOT}/files`, true);
  if (!blobs.length) {
    return { ok: false, message: "No CAS blobs found in /store/files yet. Run install first." };
  }
  const target = blobs[0].path;
  fsApi.chmod(target, 0o644);
  fsApi.writeFile(target, new TextEncoder().encode("TAMPERED_BY_PLAYGROUND"));
  return { ok: true, tamperedPath: target };
}

self.onmessage = async (event) => {
  const message = event.data || {};
  const id = message.id;
  try {
    if (message.type === "init") {
      if (!wasmModule) {
        importScripts("./opfs-vfs.js");
        importScripts("./wasm/gdpm.js");
        wasmModule = await createGdpmModule({
          locateFile: (fileName) => `./wasm/${fileName}`,
        });
        fsApi = wasmModule.FS;
        vfsController = createOpfsVfs(fsApi, { namespace: "gdpm-playground-v1" });
        await vfsController.init(message.vfsMode || "opfs");
        vfsController.mountPoint(WORKSPACE_ROOT, "workspace", 0o755);
        vfsController.mountPoint(STORE_ROOT, "store", 0o700);
        seedVirtualRegistry();
      }
      await vfsController.syncAll(true);
      const shouldHydrate = !message.forceSeed && hasPersistedWorkspace();
      if (!shouldHydrate) {
        resetWorkspace(message.files);
        await vfsController.syncAll(false);
      }
      const abiVersion = wasmModule.ccall("gdpm_wasm_abi_version", "number", [], []);
      const coreVersion = wasmModule.ccall("gdpm_wasm_core_version", "string", [], []);
      self.postMessage({
        id,
        ok: true,
        type: "init",
        abiVersion,
        coreVersion,
        registryPackages,
        hydratedFromOpfs: shouldHydrate,
        files: snapshotFiles(),
        vfs: await vfsController.getStats(),
      });
      return;
    }

    if (!wasmModule) {
      throw new Error("WASM runtime is not initialized yet");
    }

    if (message.type === "loadScenario") {
      resetWorkspace(message.files);
      await vfsController.syncAll(false);
      self.postMessage({ id, ok: true, files: snapshotFiles(), vfs: await vfsController.getStats() });
      return;
    }

    if (message.type === "exec") {
      const outcome = execCore(message.req, message.config);
      await vfsController.syncAll(false);
      self.postMessage({
        id,
        ok: true,
        envelope: outcome.envelope,
        elapsedMs: outcome.elapsedMs,
        files: snapshotFiles(),
        vfs: await vfsController.getStats(),
      });
      return;
    }

    if (message.type === "writeFile") {
      if (!String(message.path || "").startsWith(WORKSPACE_ROOT + "/")) {
        throw new Error("Only files under /workspace/ are editable");
      }
      writeTextFile(message.path, String(message.content ?? ""));
      await vfsController.syncAll(false);
      self.postMessage({ id, ok: true, files: snapshotFiles(), vfs: await vfsController.getStats() });
      return;
    }

    if (message.type === "deleteFile") {
      if (!String(message.path || "").startsWith(WORKSPACE_ROOT + "/")) {
        throw new Error("Only files under /workspace/ can be deleted");
      }
      removeTree(message.path);
      await vfsController.syncAll(false);
      self.postMessage({ id, ok: true, files: snapshotFiles(), vfs: await vfsController.getStats() });
      return;
    }

    if (message.type === "readFile") {
      self.postMessage({ id, ok: true, path: message.path, ...readTextSafe(message.path) });
      return;
    }

    if (message.type === "tamperCasBlob") {
      const result = tamperFirstCasBlob();
      if (result.ok) {
        await vfsController.syncAll(false);
      }
      self.postMessage({ id, ok: result.ok, ...result, files: snapshotFiles(), vfs: await vfsController.getStats() });
      return;
    }

    if (message.type === "vfsSync") {
      await vfsController.syncAll(false);
      self.postMessage({ id, ok: true, files: snapshotFiles(), vfs: await vfsController.getStats() });
      return;
    }

    if (message.type === "vfsWipeOpfs") {
      await vfsController.wipeOpfs();
      resetWorkspace(message.files);
      await vfsController.syncAll(false);
      self.postMessage({ id, ok: true, files: snapshotFiles(), vfs: await vfsController.getStats() });
      return;
    }

    if (message.type === "vfsSwitchBackend") {
      await vfsController.setBackend(message.mode === "memfs" ? "memfs" : "opfs");
      self.postMessage({ id, ok: true, files: snapshotFiles(), vfs: await vfsController.getStats() });
      return;
    }

    if (message.type === "listFiles") {
      self.postMessage({ id, ok: true, files: snapshotFiles(), vfs: await vfsController.getStats() });
      return;
    }

    throw new Error(`Unknown worker action: ${message.type}`);
  } catch (error) {
    self.postMessage({
      id,
      ok: false,
      error: error && error.message ? error.message : String(error),
    });
  }
};
