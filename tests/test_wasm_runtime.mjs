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
const Module = await createGdpmModule({
  wasmBinary: fs.readFileSync(wasmPath),
  locateFile: (fileName) => path.join(wasmDir, fileName),
});

const FS = Module.FS;
const abiVersion = Module.ccall("gdpm_wasm_abi_version", "number", [], []);
const coreVersion = Module.ccall("gdpm_wasm_core_version", "string", [], []);
assert.equal(abiVersion, 1);
assert.equal(coreVersion, "0.2.0");

const ptr = Module.ccall("gdpm_wasm_alloc", "number", ["number"], [64]);
assert.ok(ptr > 0);
Module.ccall("gdpm_wasm_free", null, ["number"], [ptr]);

function ensureDir(dirPath, mode) {
  const parts = dirPath.split("/").filter(Boolean);
  let current = "";
  for (const part of parts) {
    current += "/" + part;
    try {
      FS.stat(current);
    } catch {
      FS.mkdir(current, mode ?? 0o755);
    }
  }
  if (mode !== undefined) {
    FS.chmod(dirPath, mode);
  }
}

function writeText(filePath, content) {
  ensureDir(path.posix.dirname(filePath));
  FS.writeFile(filePath, content);
}

function execJson(req, config = { host_engine_flavor: "standard", host_godot_version: "4.7.2" }) {
  const raw = Module.ccall(
    "gdpm_wasm_exec_with_config",
    "string",
    ["string", "string"],
    [JSON.stringify(config), JSON.stringify(req)]
  );
  return JSON.parse(raw);
}

function listFilesRecursive(dirPath) {
  const output = [];
  let entries = [];
  try {
    entries = FS.readdir(dirPath);
  } catch {
    return output;
  }
  for (const name of entries) {
    if (name === "." || name === "..") continue;
    const full = path.posix.join(dirPath, name);
    const stat = FS.stat(full);
    if (FS.isDir(stat.mode)) {
      output.push(...listFilesRecursive(full));
    } else {
      output.push(full);
    }
  }
  return output.sort();
}

ensureDir("/workspace", 0o755);
ensureDir("/store", 0o700);
ensureDir("/registry/archives", 0o755);
ensureDir("/registry_src/godot-ui", 0o755);
ensureDir("/registry_src/mono-physics", 0o755);
ensureDir("/registry_src/fmt-tool", 0o755);

const initRes = execJson({ command: "init", project: "/workspace", template: "game", name: "wasm-demo" });
assert.equal(initRes.ok, true, JSON.stringify(initRes));
assert.ok(FS.stat("/workspace/godot.json"));
assert.ok(FS.stat("/workspace/.godot_pm/.gdignore"));
const initManifest = JSON.parse(FS.readFile("/workspace/godot.json", { encoding: "utf8" }));
assert.equal(initManifest.registries.default, "https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json");

ensureDir("/workspace_empty", 0o755);
const initEmpty = execJson({ command: "init", project: "/workspace_empty", template: "game", name: "wasm-empty", no_default_registry: true });
assert.equal(initEmpty.ok, true, JSON.stringify(initEmpty));
const emptyManifest = JSON.parse(FS.readFile("/workspace_empty/godot.json", { encoding: "utf8" }));
assert.deepEqual(emptyManifest.registries, {});

writeText(
  "/registry_src/godot-ui/godot.json",
  JSON.stringify({
    name: "godot-ui",
    version: "2.1.0",
    godot_version: ">=4.7.0 <4.8.0",
    engine_flavor: "standard",
    x_metadata: { description: "UI widget kit for Godot 4.7.2" },
  }, null, 2) + "\n"
);
writeText("/registry_src/godot-ui/plugin.gd", "extends EditorPlugin\n");

writeText(
  "/registry_src/mono-physics/godot.json",
  JSON.stringify({
    name: "mono-physics",
    version: "1.0.0",
    godot_version: ">=4.7.0 <4.8.0",
    engine_flavor: "mono",
    x_metadata: { description: "C# physics addon for Godot_mono" },
  }, null, 2) + "\n"
);
writeText("/registry_src/mono-physics/Physics.cs", "public class Physics {}\n");

writeText(
  "/registry_src/fmt-tool/godot.json",
  JSON.stringify({
    name: "fmt-tool",
    version: "1.0.0",
    godot_version: ">=4.7.0 <4.8.0",
    engine_flavor: "standard",
    bin: { "gdpm-fmt": "bin/fmt.gd" },
  }, null, 2) + "\n"
);
writeText("/registry_src/fmt-tool/bin/fmt.gd", "extends SceneTree\n");

const packUi = execJson({
  command: "pack",
  project: "/registry_src/godot-ui",
  out: "/registry/archives",
});
assert.equal(packUi.ok, true, JSON.stringify(packUi));

const packMono = execJson({
  command: "pack",
  project: "/registry_src/mono-physics",
  out: "/registry/archives",
});
assert.equal(packMono.ok, true, JSON.stringify(packMono));

const packFmt = execJson({
  command: "pack",
  project: "/registry_src/fmt-tool",
  out: "/registry/archives",
});
assert.equal(packFmt.ok, true, JSON.stringify(packFmt));

const registryIndex = {
  index_version: 1,
  name: "gdpm-virtual-registry",
  layout: "inline",
  packages: {
    "godot-ui": { latest: "2.1.0", description: "UI widget kit for Godot 4.7.2" },
    "mono-physics": { latest: "1.0.0", description: "C# physics addon for Godot_mono" },
    "fmt-tool": { latest: "1.0.0", description: "GDScript formatter CLI tool" },
  },
  package_details: {
    "godot-ui": {
      schema_version: 1,
      name: "godot-ui",
      description: "UI widget kit for Godot 4.7.2",
      latest: "2.1.0",
      versions: {
        "2.1.0": {
          godot_version: ">=4.7.0 <4.8.0",
          engine_flavor: "standard",
          download_url: "file:///registry/archives/godot-ui-2.1.0.zip",
          archive_sha256: packUi.data.archive_sha256,
        },
      },
    },
    "mono-physics": {
      schema_version: 1,
      name: "mono-physics",
      description: "C# physics addon for Godot_mono",
      latest: "1.0.0",
      versions: {
        "1.0.0": {
          godot_version: ">=4.7.0 <4.8.0",
          engine_flavor: "mono",
          download_url: "file:///registry/archives/mono-physics-1.0.0.zip",
          archive_sha256: packMono.data.archive_sha256,
        },
      },
    },
    "fmt-tool": {
      schema_version: 1,
      name: "fmt-tool",
      description: "GDScript formatter CLI tool",
      latest: "1.0.0",
      versions: {
        "1.0.0": {
          godot_version: ">=4.7.0 <4.8.0",
          engine_flavor: "standard",
          download_url: "file:///registry/archives/fmt-tool-1.0.0.zip",
          archive_sha256: packFmt.data.archive_sha256,
          bin: { "gdpm-fmt": "bin/fmt.gd" },
        },
      },
    },
  },
};
writeText("/registry/index.json", JSON.stringify(registryIndex, null, 2) + "\n");

const manifest = {
  name: "wasm-demo",
  version: "0.1.0",
  godot_version: ">=4.7.0 <5.0.0",
  engine_flavor: "standard",
  install_root: "res://addons",
  registries: { default: "file:///registry/index.json" },
  dependencies: {
    "godot-ui": { source: "registry", version: "^2.1.0" },
  },
};
writeText("/workspace/godot.json", JSON.stringify(manifest, null, 2) + "\n");

const searchRes = execJson({ command: "search", project: "/workspace", store_dir: "/store", query: "godot-ui" });
assert.equal(searchRes.ok, true, JSON.stringify(searchRes));
assert.ok(searchRes.data.results.some((entry) => entry.name === "godot-ui"));

const planRes = execJson({ command: "plan", project: "/workspace", store_dir: "/store", dry_run: true });
assert.equal(planRes.ok, true, JSON.stringify(planRes));
assert.ok(planRes.data.plan_hash && planRes.data.plan_hash.length > 0);
assert.ok(Array.isArray(planRes.data.operations) && planRes.data.operations.length > 0);

const installRes = execJson({ command: "install", project: "/workspace", store_dir: "/store" });
assert.equal(installRes.ok, true, JSON.stringify(installRes));
assert.ok(FS.stat("/workspace/godot-lock.json"));
assert.ok(FS.stat("/workspace/addons/godot-ui/plugin.gd"));

const listRes = execJson({ command: "list", project: "/workspace", store_dir: "/store" });
assert.equal(listRes.ok, true, JSON.stringify(listRes));

const statusRes = execJson({ command: "store_status", project: "/workspace", store_dir: "/store" });
assert.equal(statusRes.ok, true, JSON.stringify(statusRes));
assert.ok(statusRes.data.objects > 0);

const verifyOk = execJson({ command: "store_verify", project: "/workspace", store_dir: "/store" });
assert.equal(verifyOk.ok, true, JSON.stringify(verifyOk));

const ciOk = execJson({ command: "ci-install", project: "/workspace", store_dir: "/store", frozen_lockfile: true });
assert.equal(ciOk.ok, true, JSON.stringify(ciOk));

const validRes = execJson({ command: "validate", project: "/workspace", file: "/workspace/godot.json" });
assert.equal(validRes.ok, true, JSON.stringify(validRes));

const rawBroken = Module.ccall("gdpm_wasm_exec", "string", ["string"], ["{broken"]);
const brokenEnv = JSON.parse(rawBroken);
assert.equal(brokenEnv.ok, false);
assert.equal(brokenEnv.error.code, "ERR_INVALID_ARGS");

writeText("/workspace/bad.json", JSON.stringify({ name: "INVALID NAME" }));
const schemaInvalid = execJson({ command: "validate", project: "/workspace", file: "/workspace/bad.json" });
assert.equal(schemaInvalid.ok, false);
assert.ok(["ERR_MANIFEST_INVALID", "ERR_SCHEMA_INVALID"].includes(schemaInvalid.error.code), JSON.stringify(schemaInvalid));

const tsSchema = execJson({ command: "schema", project: "/workspace", format: "ts" });
assert.equal(tsSchema.ok, true, JSON.stringify(tsSchema));
assert.ok(JSON.stringify(tsSchema.data).length > 100);

const pyiSchema = execJson({ command: "schema", project: "/workspace", format: "pyi" });
assert.equal(pyiSchema.ok, true, JSON.stringify(pyiSchema));
assert.ok(JSON.stringify(pyiSchema.data).length > 100);

const godotSchema = execJson({ command: "schema", project: "/workspace", target: "godot" });
assert.equal(godotSchema.ok, true, JSON.stringify(godotSchema));

const dlxBlocked = execJson({ command: "dlx", project: "/workspace", store_dir: "/store", tool: "gdpm-fmt" });
assert.equal(dlxBlocked.ok, false);
assert.equal(dlxBlocked.error.code, "ERR_USER_REJECTED", JSON.stringify(dlxBlocked));

const dlxOk = execJson({ command: "dlx", project: "/workspace", store_dir: "/store", tool: "gdpm-fmt", yes: true });
assert.equal(dlxOk.ok, true, JSON.stringify(dlxOk));
assert.equal(dlxOk.data.tier, "tier3_remote", JSON.stringify(dlxOk));

writeText(
  "/workspace/godot.json",
  JSON.stringify({ ...manifest, dependencies: { "godot-ui": { source: "registry", version: "^2.1.0" }, "mono-physics": { source: "registry", version: "^1.0.0" } } }, null, 2) + "\n"
);
const driftRes = execJson({ command: "ci-install", project: "/workspace", store_dir: "/store", frozen_lockfile: true });
assert.equal(driftRes.ok, false);
assert.equal(driftRes.error.code, "ERR_LOCKFILE_DRIFT", JSON.stringify(driftRes));

const flavorMismatch = execJson(
  { command: "install", project: "/workspace", store_dir: "/store" },
  { host_engine_flavor: "standard", host_godot_version: "4.7.2" }
);
assert.equal(flavorMismatch.ok, false);
assert.equal(flavorMismatch.error.code, "ERR_ENGINE_FLAVOR_MISMATCH", JSON.stringify(flavorMismatch));

writeText(
  "/workspace/godot.json",
  JSON.stringify({ ...manifest, engine_flavor: "any", dependencies: { "mono-physics": { source: "registry", version: "^1.0.0" } } }, null, 2) + "\n"
);
const monoInstall = execJson(
  { command: "install", project: "/workspace", store_dir: "/store" },
  { host_engine_flavor: "mono", host_godot_version: "4.7.2" }
);
assert.equal(monoInstall.ok, true, JSON.stringify(monoInstall));

const blobs = listFilesRecursive("/store/files");
assert.ok(blobs.length > 0);
FS.chmod(blobs[0], 0o644);
FS.writeFile(blobs[0], new TextEncoder().encode("CORRUPTED_BLOB"));
const verifyBad = execJson({ command: "store_verify", project: "/workspace", store_dir: "/store" });
assert.equal(verifyBad.ok, false);
assert.equal(verifyBad.error.code, "ERR_HASH_MISMATCH", JSON.stringify(verifyBad));

writeText(
  "/registry/tagged-index.json",
  JSON.stringify({
    index_version: 1,
    name: "gdpm-tagged-mock",
    layout: "inline",
    packages: {
      beehave: {
        latest: "2.9.3",
        description: "Behavior tree addon for Godot NPCs.",
        godot_versions: ">=4.2.0 <5.0.0",
        tags: ["ai", "gameplay"],
        bridge_source: "asset_store",
      },
      world_brush: {
        latest: "0.4.0",
        description: "Terrain painting tool.",
        godot_versions: ">=4.7.1 <=4.8.0",
        tags: ["3d", "level-design"],
        bridge_source: "assetlib",
      },
    },
    package_details: {},
  }, null, 2) + "\n"
);
ensureDir("/workspace_tagged", 0o755);
writeText(
  "/workspace_tagged/godot.json",
  JSON.stringify({
    name: "wasm-tagged",
    version: "0.1.0",
    registries: { default: "file:///registry/tagged-index.json" },
  }, null, 2) + "\n"
);
const tagSearch = execJson({ command: "search", project: "/workspace_tagged", query: "", tag: "3d" });
assert.equal(tagSearch.ok, true, JSON.stringify(tagSearch));
assert.deepEqual(tagSearch.data.results.map((r) => r.name), ["world_brush"]);
const srcSearch = execJson({ command: "search", project: "/workspace_tagged", query: "", bridge_source: "asset_store" });
assert.equal(srcSearch.ok, true, JSON.stringify(srcSearch));
assert.deepEqual(srcSearch.data.results.map((r) => r.name), ["beehave"]);
const compatSearch = execJson(
  { command: "search", project: "/workspace_tagged", query: "", compatible_only: true },
  { host_engine_flavor: "standard", host_godot_version: "4.6.0" }
);
assert.equal(compatSearch.ok, true, JSON.stringify(compatSearch));
assert.deepEqual(compatSearch.data.results.map((r) => r.name), ["beehave"]);

const stressRequests = [
  { command: "validate", project: "/workspace_tagged", file: "/workspace_tagged/godot.json" },
  { command: "search", project: "/workspace_tagged", query: "", tag: "3d" },
  { command: "plan", project: "/workspace_tagged", dry_run: true },
];
const stressConfig = JSON.stringify({ host_engine_flavor: "standard", host_godot_version: "4.7.2" });
for (let iter = 0; iter < 10; iter += 1) {
  const reqText = JSON.stringify(stressRequests[iter % stressRequests.length]);
  const cfgBytes = Module.lengthBytesUTF8(stressConfig) + 1;
  const reqBytes = Module.lengthBytesUTF8(reqText) + 1;
  let cfgPtr = 0;
  let reqPtr = 0;
  let raw = "";
  try {
    cfgPtr = Module._gdpm_wasm_alloc(cfgBytes);
    reqPtr = Module._gdpm_wasm_alloc(reqBytes);
    assert.ok(cfgPtr > 0 && reqPtr > 0);
    Module.stringToUTF8(stressConfig, cfgPtr, cfgBytes);
    Module.stringToUTF8(reqText, reqPtr, reqBytes);
    const outPtr = Module._gdpm_wasm_exec_with_config(cfgPtr, reqPtr);
    raw = outPtr ? Module.UTF8ToString(outPtr) : "";
  } finally {
    if (cfgPtr) Module._gdpm_wasm_free(cfgPtr);
    if (reqPtr) Module._gdpm_wasm_free(reqPtr);
  }
  const parsed = JSON.parse(raw);
  assert.equal(parsed.ok, true, `stress iter ${iter} failed: ${raw}`);
}

console.log(`[PASS] WASM runtime end-to-end tests passed (${blobs.length} CAS blobs verified)`);
