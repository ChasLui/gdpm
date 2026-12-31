/* global importScripts, createGdpmModule, createOpfsVfs */
const WORKSPACE_ROOT = "/workspace";
const STORE_ROOT = "/store";
const REGISTRY_ROOT = "/registry";
const REGISTRY_SRC_ROOT = "/registry_src";
const READABLE_ROOTS = [WORKSPACE_ROOT, STORE_ROOT, REGISTRY_ROOT];
const COMMUNITY_REGISTRY_URL = "https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json";

let wasmModule = null;
let fsApi = null;
let vfsController = null;
let messageChain = Promise.resolve();

function isSymlinkMode(mode) {
  return typeof fsApi.isLink === "function" ? fsApi.isLink(mode) : (mode & 0o170000) === 0o120000;
}

function statNoFollow(targetPath) {
  if (typeof fsApi.lstat === "function") {
    return fsApi.lstat(targetPath);
  }
  return fsApi.stat(targetPath);
}

function normalizePosixAbsolute(rawPath) {
  if (typeof rawPath !== "string" || !rawPath || rawPath.indexOf("\0") !== -1) {
    return "";
  }
  if (!rawPath.startsWith("/") || rawPath.indexOf("\\") !== -1) {
    return "";
  }
  const resolved = [];
  for (const seg of rawPath.split("/")) {
    if (!seg || seg === ".") continue;
    if (seg === "..") {
      return "";
    }
    resolved.push(seg);
  }
  if (!resolved.length) return "";
  return "/" + resolved.join("/");
}

function normalizeWorkspacePath(rawPath) {
  const normalized = normalizePosixAbsolute(rawPath);
  if (!normalized || !normalized.startsWith(WORKSPACE_ROOT + "/")) {
    return "";
  }
  return normalized;
}

function normalizeReadablePath(rawPath) {
  const normalized = normalizePosixAbsolute(rawPath);
  if (!normalized) return "";
  for (const root of READABLE_ROOTS) {
    if (normalized.startsWith(root + "/")) {
      return normalized;
    }
  }
  return "";
}

function ensureDir(dirPath, mode) {
  const parts = dirPath.split("/").filter(Boolean);
  let current = "";
  for (const part of parts) {
    current += "/" + part;
    let exists = false;
    try {
      const st = statNoFollow(current);
      if (!fsApi.isDir(st.mode)) {
        throw new Error(`Path exists and is not a directory: ${current}`);
      }
      exists = true;
    } catch (err) {
      if (err && String(err.message || err).includes("not a directory")) {
        throw err;
      }
    }
    if (!exists) {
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
    stat = statNoFollow(targetPath);
  } catch {
    return;
  }
  if (isSymlinkMode(stat.mode)) {
    fsApi.unlink(targetPath);
  } else if (fsApi.isDir(stat.mode)) {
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
      stat = statNoFollow(fullPath);
    } catch {
      continue;
    }
    if (isSymlinkMode(stat.mode)) {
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

function readTextSafe(rawPath) {
  const filePath = normalizeReadablePath(rawPath);
  if (!filePath) {
    return { ok: false, exists: false, binary: false, size: 0, content: "", error: "Invalid file path" };
  }
  try {
    const stat = statNoFollow(filePath);
    if (isSymlinkMode(stat.mode) || fsApi.isDir(stat.mode)) {
      return { ok: false, exists: false, binary: false, size: 0, content: "", error: "Target is not a regular file" };
    }
    const bytes = fsApi.readFile(filePath);
    if (filePath.endsWith(".zip") || bytes.includes(0)) {
      return { ok: true, exists: true, binary: true, size: bytes.length, content: `[Binary file: ${bytes.length} bytes]` };
    }
    let text;
    try {
      text = new TextDecoder("utf-8", { fatal: true }).decode(bytes);
    } catch {
      return { ok: true, exists: true, binary: true, size: bytes.length, content: `[Binary file: ${bytes.length} bytes]` };
    }
    return { ok: true, exists: true, binary: false, size: bytes.length, content: text };
  } catch (error) {
    return { ok: false, exists: false, binary: false, size: 0, content: "", error: String(error) };
  }
}

function allocUtf8String(text) {
  const byteLen = wasmModule.lengthBytesUTF8(text) + 1;
  const ptr = wasmModule._gdpm_wasm_alloc(byteLen);
  if (!ptr) {
    throw new Error("WASM heap allocation failed");
  }
  wasmModule.stringToUTF8(text, ptr, byteLen);
  return ptr;
}

function execCore(req, config) {
  const safeConfig = config || { host_engine_flavor: "standard", host_godot_version: "4.7.2" };
  const start = performance.now();
  let raw;
  if (
    typeof wasmModule._gdpm_wasm_alloc === "function" &&
    typeof wasmModule._gdpm_wasm_free === "function" &&
    typeof wasmModule._gdpm_wasm_exec_with_config === "function" &&
    typeof wasmModule.lengthBytesUTF8 === "function" &&
    typeof wasmModule.stringToUTF8 === "function" &&
    typeof wasmModule.UTF8ToString === "function"
  ) {
    let cfgPtr = 0;
    let reqPtr = 0;
    try {
      cfgPtr = allocUtf8String(JSON.stringify(safeConfig));
      reqPtr = allocUtf8String(JSON.stringify(req));
      const outPtr = wasmModule._gdpm_wasm_exec_with_config(cfgPtr, reqPtr);
      raw = outPtr ? wasmModule.UTF8ToString(outPtr) : "";
    } finally {
      if (cfgPtr) wasmModule._gdpm_wasm_free(cfgPtr);
      if (reqPtr) wasmModule._gdpm_wasm_free(reqPtr);
    }
  } else {
    raw = wasmModule.ccall(
      "gdpm_wasm_exec_with_config",
      "string",
      ["string", "string"],
      [JSON.stringify(safeConfig), JSON.stringify(req)]
    );
  }
  const elapsedMs = Math.max(0, Math.round((performance.now() - start) * 100) / 100);
  const parsed = JSON.parse(raw);
  if (!parsed || typeof parsed !== "object" || typeof parsed.ok !== "boolean") {
    throw new Error("Invalid JSON envelope returned from WASM core");
  }
  return { envelope: parsed, elapsedMs };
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
              "godot-ui": "^2.1.0",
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
  if (files && typeof files === "object" && !Array.isArray(files)) {
    for (const [filePath, content] of Object.entries(files)) {
      const safePath = normalizeWorkspacePath(filePath);
      if (safePath) {
        const parts = safePath.split("/").filter(Boolean);
        let cur = "";
        for (let idx = 0; idx < parts.length - 1; idx += 1) {
          cur += "/" + parts[idx];
          try {
            const st = statNoFollow(cur);
            if (!fsApi.isDir(st.mode)) fsApi.unlink(cur);
          } catch {
          }
        }
        try {
          const existing = statNoFollow(safePath);
          if (fsApi.isDir(existing.mode)) removeTree(safePath);
        } catch {
        }
        writeTextFile(safePath, String(content));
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

async function handleMessage(event) {
  const message = event.data || {};
  const id = message.id;
  try {
    if (message.type === "init") {
      if (!wasmModule) {
        importScripts("./opfs-vfs.js");
        importScripts("./wasm/gdpm.js");
        const nextMod = await createGdpmModule({
          locateFile: (fileName) => `./wasm/${fileName}`,
        });
        const nextFs = nextMod.FS;
        const nextVfs = createOpfsVfs(nextFs, { namespace: "gdpm-playground-v1" });
        await nextVfs.init(message.vfsMode || "opfs");
        wasmModule = nextMod;
        fsApi = nextFs;
        vfsController = nextVfs;
        try {
          vfsController.mountPoint(WORKSPACE_ROOT, "workspace", 0o755);
          vfsController.mountPoint(STORE_ROOT, "store", 0o700);
          seedVirtualRegistry();
          await vfsController.syncAll(true);
        } catch (initErr) {
          wasmModule = null;
          fsApi = null;
          vfsController = null;
          throw initErr;
        }
      } else {
        await vfsController.syncAll(true);
      }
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
        hydratedFromOpfs: shouldHydrate,
        files: snapshotFiles(),
        vfs: await vfsController.getStats(),
      });
      return;
    }

    if (!wasmModule) {
      throw new Error("WASM runtime is not initialized yet");
    }

    if (message.type === "fetchCommunityRegistry") {
      const controller = new AbortController();
      const timeoutId = setTimeout(() => controller.abort(), 10000);
      try {
        const response = await fetch(COMMUNITY_REGISTRY_URL, {
          headers: { Accept: "application/json" },
          signal: controller.signal,
        });
        if (!response.ok) {
          throw new Error(`HTTP ${response.status}`);
        }
        const rawText = await response.text();
        const parsed = JSON.parse(rawText);
        if (!parsed || parsed.index_version !== 1 || !parsed.packages || typeof parsed.packages !== "object") {
          throw new Error("Invalid community registry index payload");
        }
        const serialized = JSON.stringify(parsed, null, 2) + "\n";
        writeTextFile(`${REGISTRY_ROOT}/community-index.json`, serialized);
        self.postMessage({
          id,
          ok: true,
          packageCount: Object.keys(parsed.packages).length,
          generatedAt: String(parsed.generated_at || ""),
          files: snapshotFiles(),
          vfs: await vfsController.getStats(),
        });
      } catch (fetchErr) {
        self.postMessage({
          id,
          ok: false,
          offline: true,
          error: fetchErr && fetchErr.message ? fetchErr.message : String(fetchErr),
        });
      } finally {
        clearTimeout(timeoutId);
      }
      return;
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
      const safePath = normalizeWorkspacePath(String(message.path || ""));
      if (!safePath) {
        throw new Error("Only safe paths under /workspace/ are editable");
      }
      writeTextFile(safePath, String(message.content ?? ""));
      await vfsController.syncAll(false);
      self.postMessage({ id, ok: true, files: snapshotFiles(), vfs: await vfsController.getStats() });
      return;
    }

    if (message.type === "deleteFile") {
      const safePath = normalizeWorkspacePath(String(message.path || ""));
      if (!safePath) {
        throw new Error("Only safe paths under /workspace/ can be deleted");
      }
      removeTree(safePath);
      await vfsController.syncAll(false);
      self.postMessage({ id, ok: true, files: snapshotFiles(), vfs: await vfsController.getStats() });
      return;
    }

    if (message.type === "readFile") {
      const result = readTextSafe(String(message.path || ""));
      self.postMessage({ id, path: message.path, ...result });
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
      try {
        fsApi.stat(`${REGISTRY_ROOT}/index.json`);
      } catch {
        seedVirtualRegistry();
      }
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
}

self.onmessage = (event) => {
  messageChain = messageChain.then(
    () => handleMessage(event),
    () => handleMessage(event)
  );
};
