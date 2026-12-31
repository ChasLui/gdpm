(function () {
  const LANG = document.documentElement.lang === "zh-CN" ? "zh-CN" : "en";
  const ALLOWED_FLAVORS = new Set(["standard", "mono"]);
  const MAX_SHARE_BYTES = 48 * 1024;
  const I18N = {
    en: {
      wasmReady: "WASM Ready · v{v} (ABI v{abi})",
      wasmUnavailable: "WASM unavailable",
      wasmLoadError: "Failed to load playground/wasm/gdpm.wasm. If running a local static preview, build WASM with `python3 scripts/build_wasm.py --out build/wasm` and pass `--wasm-dir build/wasm`.",
      wasmInitError: "WASM runtime failed to initialize: {msg}. Run `python3 scripts/build_wasm.py --out build/wasm` to enable the live engine.",
      workerCrashed: "Playground worker crashed unexpectedly.",
      opfsSync: "OPFS SyncHandle",
      opfsWritable: "OPFS Writable",
      memfsEphemeral: "MEMFS · Ephemeral",
      memfsFallback: "MEMFS Fallback",
      filesUnit: "files",
      vfsTelemetryTitle: "OPFS / VFS Telemetry",
      mountTableTitle: "Mount Table",
      cmdSucceeded: "Command succeeded",
      cmdFailed: "Command returned structured error",
      errRemTitle: "Error & Remediation",
      loadPrefix: "Load: ",
      warningsTitle: "Warnings ({n})",
      historyEmpty: "Run a command to record execution history.",
      emptyDir: "Empty",
      cliMode: "CLI Mode",
      rawJson: "Raw JSON",
      copyJson: "Copy JSON",
      copied: "Copied",
      copyFailed: "Copy failed",
      readOnlyTag: " (read-only)",
      missingFile: "File does not exist: {path}",
      invalidJson: "Invalid JSON request payload: {msg}",
      enterCmd: "Enter a gdpm or gdx command first.",
      missingCmd: "Missing command after prefix.",
      storeUsage: "Usage: gdpm store <status|verify|prune>",
      unclosedQuote: "Unclosed quote in command string.",
      missingFlagVal: "Missing value for flag {flag}.",
      unknownFlag: "Unknown flag: {flag}",
      invalidIntFlag: "Invalid non-negative integer for {flag}: {val}",
      restoredOpfs: "Restored /workspace and /store CAS from browser OPFS.",
      savedVfs: "Saved {path} and synced to VFS.",
      newFilePrompt: "New file path inside /workspace:",
      invalidRelFile: "Invalid relative file name.",
      needInstallCas: "Install a package first to populate /store/files.",
      tamperedCas: "Tampered CAS blob: {path}. Run `gdpm store verify` to trigger ERR_HASH_MISMATCH.",
      switchedBackend: "Switched VFS mount backend to {backend}.",
      syncedOpfs: "Synced VFS to OPFS ({files} files, {ms} ms).",
      clearedOpfs: "Cleared browser OPFS namespace and reset /workspace.",
      shareCopied: "Shareable playground URL copied to clipboard (encoded in URL hash).",
      shareUpdatedOnly: "Shareable URL updated in address bar; clipboard write failed.",
      shareTooLarge: "Workspace state exceeds {limit} KB share link limit.",
      sc_quickstart: "Quickstart: Plan & Install",
      sc_schema_errors: "Schema Validation (Draft 2020-12)",
      sc_flavor_conflict: "Engine Flavor Conflict (standard vs mono)",
      sc_cas_integrity: "CAS Integrity & Tamper Detection",
      sc_gdx_ephemeral: "gdx Ephemeral Tool Gate",
      sc_stub_codegen: "Schema & Stub Codegen (TS / PYI)",
      sc_community_registry: "Community Registry (Live CORS Fetch)",
      communityLoaded: "Loaded {count} packages from ChasLui/gdpm-registry into /registry/community-index.json.",
      communityOffline: "Could not fetch live community registry ({msg}). Offline virtual scenarios remain available.",
    },
    "zh-CN": {
      wasmReady: "WASM 就绪 · v{v} (ABI v{abi})",
      wasmUnavailable: "WASM 不可用",
      wasmLoadError: "无法加载 playground/wasm/gdpm.wasm。若在本地静态预览，请先运行 `python3 scripts/build_wasm.py --out build/wasm` 并传入 `--wasm-dir build/wasm`。",
      wasmInitError: "WASM 运行时初始化失败：{msg}。请运行 `python3 scripts/build_wasm.py --out build/wasm` 启用真实内核。",
      workerCrashed: "演练场 Worker 异常崩溃。",
      opfsSync: "OPFS 同步句柄",
      opfsWritable: "OPFS 可写流",
      memfsEphemeral: "MEMFS · 临时内存",
      memfsFallback: "MEMFS 回退",
      filesUnit: "文件",
      vfsTelemetryTitle: "OPFS / VFS 遥测",
      mountTableTitle: "挂载表",
      cmdSucceeded: "命令执行成功",
      cmdFailed: "命令返回结构化错误",
      errRemTitle: "错误与修复建议",
      loadPrefix: "载入命令：",
      warningsTitle: "警告（{n}）",
      historyEmpty: "运行命令后将在此记录执行历史。",
      emptyDir: "空目录",
      cliMode: "CLI 模式",
      rawJson: "原始 JSON",
      copyJson: "复制 JSON",
      copied: "已复制",
      copyFailed: "复制失败",
      readOnlyTag: "（只读）",
      missingFile: "文件不存在：{path}",
      invalidJson: "无效的 JSON 请求载荷：{msg}",
      enterCmd: "请先输入 gdpm 或 gdx 命令。",
      missingCmd: "命令前缀后缺少子命令。",
      storeUsage: "用法：gdpm store <status|verify|prune>",
      unclosedQuote: "命令中存在未闭合引号。",
      missingFlagVal: "参数 {flag} 缺少取值。",
      unknownFlag: "未知参数：{flag}",
      invalidIntFlag: "参数 {flag} 需要非负整数，收到：{val}",
      restoredOpfs: "已从浏览器 OPFS 恢复 /workspace 与 /store CAS。",
      savedVfs: "已保存 {path} 并同步至 VFS。",
      newFilePrompt: "输入 /workspace 下的新建文件路径：",
      invalidRelFile: "相对文件名不合法。",
      needInstallCas: "请先安装一个包以填充 /store/files。",
      tamperedCas: "已篡改 CAS 数据块：{path}。请运行 `gdpm store verify` 触发 ERR_HASH_MISMATCH。",
      switchedBackend: "已将 VFS 挂载后端切换为 {backend}。",
      syncedOpfs: "已将 VFS 同步至 OPFS（{files} 个文件，{ms} ms）。",
      clearedOpfs: "已清空浏览器 OPFS 命名空间并重置 /workspace。",
      shareCopied: "已将可分享演练场链接复制到剪贴板（状态保存在 URL Hash 中）。",
      shareUpdatedOnly: "已更新地址栏分享链接，但剪贴板写入失败。",
      shareTooLarge: "工作区状态超过 {limit} KB 分享链接上限。",
      sc_quickstart: "快速上手：规划与安装",
      sc_schema_errors: "Schema 校验（Draft 2020-12）",
      sc_flavor_conflict: "引擎风味冲突（standard 与 mono）",
      sc_cas_integrity: "CAS 完整性与篡改检测",
      sc_gdx_ephemeral: "gdx 临时工具安全门禁",
      sc_stub_codegen: "Schema 与类型存根生成（TS / PYI）",
      sc_community_registry: "社区注册表（实时 CORS 拉取）",
      communityLoaded: "已从 ChasLui/gdpm-registry 载入 {count} 个包至 /registry/community-index.json。",
      communityOffline: "无法拉取在线社区注册表（{msg}），离线虚拟场景仍可正常使用。",
    },
  };
  function tr(key, vars) {
    const table = I18N[LANG] || I18N.en;
    let out = table[key] || I18N.en[key] || key;
    if (vars) {
      Object.keys(vars).forEach((name) => {
        out = out.replaceAll("{" + name + "}", String(vars[name]));
      });
    }
    return out;
  }
  const pgRoot = document.getElementById("pg-root");
  const WORKER_URL = (pgRoot && pgRoot.getAttribute("data-worker-url")) || "./worker.js";
  const BASE_MANIFEST = {
    name: "playground-game",
    version: "0.1.0",
    godot_version: ">=4.7.0 <5.0.0",
    engine_flavor: "standard",
    install_root: "res://addons",
    registries: { default: "file:///registry/index.json" },
    dependencies: {
      "godot-ui": { source: "registry", version: "^2.1.0" },
      "scene-router": { source: "registry", version: "^1.3.0" },
    },
  };

  const SCENARIOS = [
    {
      id: "quickstart",
      label: tr("sc_quickstart"),
      hostGodot: "4.7.2",
      hostFlavor: "standard",
      command: "gdpm install",
      quickCmds: ["gdpm search godot", "gdpm plan --dry-run", "gdpm install", "gdpm list", "gdpm store status"],
      files: {
        "/workspace/godot.json": JSON.stringify(BASE_MANIFEST, null, 2) + "\n",
      },
    },
    {
      id: "schema-errors",
      label: tr("sc_schema_errors"),
      hostGodot: "4.7.2",
      hostFlavor: "standard",
      command: "gdpm validate godot.json",
      quickCmds: ["gdpm validate godot.json", "gdpm schema --target godot", "gdpm schema --target cli-envelope"],
      files: {
        "/workspace/godot.json": JSON.stringify(
          {
            name: "INVALID UPPERCASE NAME",
            version: "not-semver",
            engine_flavor: "unknown-flavor",
            unexpected_field: true,
          },
          null,
          2
        ) + "\n",
      },
    },
    {
      id: "flavor-conflict",
      label: tr("sc_flavor_conflict"),
      hostGodot: "4.7.2",
      hostFlavor: "standard",
      command: "gdpm install",
      quickCmds: ["gdpm plan --dry-run", "gdpm install", "gdpm search mono"],
      files: {
        "/workspace/godot.json": JSON.stringify(
          {
            ...BASE_MANIFEST,
            engine_flavor: "any",
            dependencies: {
              "mono-physics": { source: "registry", version: "^1.0.0" },
            },
          },
          null,
          2
        ) + "\n",
      },
    },
    {
      id: "cas-integrity",
      label: tr("sc_cas_integrity"),
      hostGodot: "4.7.2",
      hostFlavor: "standard",
      command: "gdpm install",
      quickCmds: ["gdpm install", "gdpm store status", "gdpm store verify", "gdpm ci-install --offline"],
      files: {
        "/workspace/godot.json": JSON.stringify(
          {
            ...BASE_MANIFEST,
            dependencies: {
              "godot-ui": { source: "registry", version: "^2.1.0" },
            },
          },
          null,
          2
        ) + "\n",
      },
    },
    {
      id: "gdx-ephemeral",
      label: tr("sc_gdx_ephemeral"),
      hostGodot: "4.7.2",
      hostFlavor: "standard",
      command: "gdx dlx gdpm-fmt",
      quickCmds: ["gdx dlx gdpm-fmt", "gdx dlx gdpm-fmt --yes", "gdpm store status"],
      files: {
        "/workspace/godot.json": JSON.stringify(
          {
            ...BASE_MANIFEST,
            dependencies: {},
          },
          null,
          2
        ) + "\n",
      },
    },
    {
      id: "stub-codegen",
      label: tr("sc_stub_codegen"),
      hostGodot: "4.7.2",
      hostFlavor: "standard",
      command: "gdpm schema --format ts",
      quickCmds: ["gdpm schema --format ts", "gdpm schema --format pyi", "gdpm schema --target mcp-plan"],
      files: {
        "/workspace/godot.json": JSON.stringify(BASE_MANIFEST, null, 2) + "\n",
      },
    },
    {
      id: "community-registry",
      label: tr("sc_community_registry"),
      requiresCommunityIndex: true,
      hostGodot: "4.7.2",
      hostFlavor: "standard",
      command: "gdpm search --tag 3d --limit 10",
      quickCmds: [
        "gdpm validate /registry/community-index.json --schema registry-index",
        "gdpm search --tag 3d --limit 10",
        "gdpm search --source asset_store --limit 10",
        "gdpm search state",
        "gdpm plan --dry-run",
      ],
      files: {
        "/workspace/godot.json": JSON.stringify(
          {
            ...BASE_MANIFEST,
            registries: { default: "file:///registry/community-index.json" },
            dependencies: {
              beehave: { source: "registry", version: "^2.9.0" },
              debug_menu: { source: "registry", version: "^1.3.0" },
            },
          },
          null,
          2
        ) + "\n",
      },
    },
  ];

  const statusBadge = document.getElementById("pg-status");
  if (!statusBadge) return;
  const statusText = document.getElementById("pg-status-text");
  const vfsStatusBadge = document.getElementById("pg-vfs-status");
  const vfsStatusText = document.getElementById("pg-vfs-status-text");
  const vfsBackendSelect = document.getElementById("pg-vfs-backend");
  const vfsSyncBtn = document.getElementById("pg-vfs-sync");
  const vfsClearBtn = document.getElementById("pg-vfs-clear");
  const vfsOutput = document.getElementById("pg-vfs-output");
  const banner = document.getElementById("pg-banner");
  const scenarioSelect = document.getElementById("pg-scenario");
  const hostGodotInput = document.getElementById("pg-host-godot");
  const hostFlavorSelect = document.getElementById("pg-host-flavor");
  const fileTree = document.getElementById("pg-file-tree");
  const editorPath = document.getElementById("pg-editor-path");
  const editorSize = document.getElementById("pg-editor-size");
  const editorTextarea = document.getElementById("pg-editor");
  const saveFileBtn = document.getElementById("pg-save-file");
  const deleteFileBtn = document.getElementById("pg-delete-file");
  const newFileBtn = document.getElementById("pg-new-file");
  const tamperBtn = document.getElementById("pg-tamper-cas");
  const resetBtn = document.getElementById("pg-reset");
  const shareBtn = document.getElementById("pg-share");
  const cmdInput = document.getElementById("pg-cmd-input");
  const runBtn = document.getElementById("pg-run-btn");
  const modeToggleBtn = document.getElementById("pg-mode-toggle");
  const rawWrap = document.getElementById("pg-raw-wrap");
  const rawJsonInput = document.getElementById("pg-raw-json");
  const quickCmdsWrap = document.getElementById("pg-quick-cmds");
  const outputMeta = document.getElementById("pg-output-meta");
  const jsonOutput = document.getElementById("pg-json-output");
  const summaryOutput = document.getElementById("pg-summary-output");
  const historyOutput = document.getElementById("pg-history-output");
  const copyJsonBtn = document.getElementById("pg-copy-json");
  const tabButtons = Array.from(document.querySelectorAll(".pg-tab"));
  const outPanes = Array.from(document.querySelectorAll(".pg-out-pane"));

  let worker = null;
  let seq = 0;
  let openSeq = 0;
  const pending = new Map();
  let wasmReady = false;
  let busy = false;
  let rawMode = false;
  let activePath = "/workspace/godot.json";
  let activeReadOnly = false;
  let editorDirty = false;
  let lastSnapshot = null;
  let currentScenario = SCENARIOS[0];
  let lastEnvelope = null;
  let runHistory = [];
  let copyTimer = null;

  function setStatus(state, text) {
    statusBadge.setAttribute("data-state", state);
    statusText.textContent = text;
  }

  function updateVfsStatus(vfsStats) {
    if (!vfsStats || !vfsStatusBadge || !vfsStatusText) return;
    const isOpfs = vfsStats.backend && vfsStats.backend.startsWith("opfs");
    if (isOpfs) {
      vfsStatusBadge.setAttribute("data-state", "ready");
      const modeLabel = vfsStats.backend === "opfs-sync-handle" ? tr("opfsSync") : tr("opfsWritable");
      vfsStatusText.textContent = `${modeLabel} · ${vfsStats.opfsFiles} ${tr("filesUnit")}`;
    } else {
      vfsStatusBadge.setAttribute("data-state", vfsStats.opfsSupported ? "loading" : "error");
      vfsStatusText.textContent = vfsStats.opfsSupported ? tr("memfsEphemeral") : tr("memfsFallback");
    }
    if (vfsBackendSelect) {
      vfsBackendSelect.value = isOpfs ? "opfs" : "memfs";
      const opfsOpt = vfsBackendSelect.querySelector('option[value="opfs"]');
      if (opfsOpt) opfsOpt.disabled = !vfsStats.opfsSupported;
    }
    if (vfsSyncBtn) vfsSyncBtn.disabled = !isOpfs;
    if (vfsClearBtn) vfsClearBtn.disabled = !vfsStats.opfsSupported && Boolean(wasmReady);
    renderVfsPanel(vfsStats);
  }

  function formatQuota(value) {
    if (typeof value !== "number") return "n/a";
    if (value < 1024) return `${value} B`;
    if (value < 1024 * 1024) return `${(value / 1024).toFixed(1)} KB`;
    return `${(value / (1024 * 1024)).toFixed(2)} MB`;
  }

  function renderVfsPanel(vfsStats) {
    if (!vfsOutput || !vfsStats) return;
    vfsOutput.textContent = "";
    const card = document.createElement("div");
    card.className = "pg-summary-card";
    const title = document.createElement("h3");
    title.textContent = tr("vfsTelemetryTitle");
    card.appendChild(title);
    const dl = document.createElement("dl");
    dl.className = "pg-summary-kv";
    appendKvRow(dl, "active_backend", String(vfsStats.backend || "memfs"), true);
    appendKvRow(dl, "namespace", String(vfsStats.namespace || "-"), true);
    appendKvRow(dl, "opfs_supported", String(Boolean(vfsStats.opfsSupported)), true);
    appendKvRow(dl, "hydrated_reload", String(Boolean(vfsStats.hydratedFromOpfs)), true);
    appendKvRow(dl, "persisted", `${vfsStats.opfsFiles || 0} ${tr("filesUnit")} (${formatQuota(vfsStats.opfsBytes || 0)})`, true);
    if (vfsStats.quotaUsage !== null && vfsStats.quotaTotal !== null) {
      appendKvRow(dl, "origin_quota", `${formatQuota(vfsStats.quotaUsage)} / ${formatQuota(vfsStats.quotaTotal)}`, true);
    }
    const delta = vfsStats.lastSyncDelta || { written: 0, updated: 0, deleted: 0 };
    appendKvRow(dl, "last_sync", `${vfsStats.lastSyncMs || 0} ms (+${delta.written} ~${delta.updated} -${delta.deleted})`, true);
    if (vfsStats.fallbackReason) {
      appendKvRow(dl, "fallback_reason", String(vfsStats.fallbackReason), false);
    }
    card.appendChild(dl);
    vfsOutput.appendChild(card);

    const mountCard = document.createElement("div");
    mountCard.className = "pg-summary-card";
    const mountTitle = document.createElement("h3");
    mountTitle.textContent = tr("mountTableTitle");
    mountCard.appendChild(mountTitle);
    const mountDl = document.createElement("dl");
    mountDl.className = "pg-summary-kv";
    (vfsStats.mounts || []).forEach((item) => {
      appendKvRow(mountDl, item.mountpath, `${item.driver} (mode ${item.mode})`, true);
    });
    mountCard.appendChild(mountDl);
    vfsOutput.appendChild(mountCard);
  }

  function showBanner(text, kind) {
    banner.textContent = text;
    banner.setAttribute("data-kind", kind || "warn");
    banner.classList.add("visible");
  }

  function hideBanner() {
    banner.classList.remove("visible");
    banner.textContent = "";
  }

  function rpc(type, payload) {
    return new Promise((resolve, reject) => {
      if (!worker) {
        reject(new Error("Worker is not initialized"));
        return;
      }
      seq += 1;
      const id = seq;
      pending.set(id, { resolve, reject });
      worker.postMessage({ id, type, ...(payload || {}) });
    });
  }

  async function runExclusive(fn) {
    if (!wasmReady || busy) return;
    busy = true;
    try {
      await fn();
    } catch (error) {
      showBanner(error && error.message ? error.message : String(error), "danger");
    } finally {
      busy = false;
    }
  }

  function encodeStateHash(stateObj) {
    const jsonBytes = new TextEncoder().encode(JSON.stringify(stateObj));
    if (jsonBytes.length > MAX_SHARE_BYTES) {
      return { error: tr("shareTooLarge", { limit: Math.round(MAX_SHARE_BYTES / 1024) }) };
    }
    let binary = "";
    for (let idx = 0; idx < jsonBytes.length; idx += 1) {
      binary += String.fromCharCode(jsonBytes[idx]);
    }
    return { hash: "#v1=" + btoa(binary).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "") };
  }

  function decodeStateHash() {
    const hash = window.location.hash || "";
    if (!hash.startsWith("#v1=")) return null;
    try {
      const b64 = hash.slice(4).replace(/-/g, "+").replace(/_/g, "/");
      const pad = b64.length % 4 === 0 ? "" : "=".repeat(4 - (b64.length % 4));
      const binary = atob(b64 + pad);
      const bytes = new Uint8Array(binary.length);
      for (let idx = 0; idx < binary.length; idx += 1) {
        bytes[idx] = binary.charCodeAt(idx);
      }
      const parsed = JSON.parse(new TextDecoder("utf-8").decode(bytes));
      return parsed && typeof parsed === "object" && !Array.isArray(parsed) ? parsed : null;
    } catch {
      return null;
    }
  }

  function tokenizeCommand(rawText) {
    const tokens = [];
    let current = "";
    let quote = "";
    let hasToken = false;
    for (let idx = 0; idx < rawText.length; idx += 1) {
      const ch = rawText[idx];
      if (quote) {
        if (ch === quote) {
          quote = "";
        } else {
          current += ch;
        }
      } else if (ch === '"' || ch === "'") {
        quote = ch;
        hasToken = true;
      } else if (/\s/.test(ch)) {
        if (hasToken) {
          tokens.push(current);
          current = "";
          hasToken = false;
        }
      } else {
        current += ch;
        hasToken = true;
      }
    }
    if (quote) {
      return { error: tr("unclosedQuote") };
    }
    if (hasToken) tokens.push(current);
    return { tokens };
  }

  function parseCliToRequest(rawText) {
    const tokenized = tokenizeCommand(rawText.trim());
    if (tokenized.error) {
      return { error: tokenized.error };
    }
    const tokens = tokenized.tokens;
    if (!tokens.length) {
      return { error: tr("enterCmd") };
    }
    let idx = 0;
    let isGdx = false;
    if (tokens[0] === "gdpm") {
      idx = 1;
    } else if (tokens[0] === "gdx") {
      idx = 1;
      isGdx = true;
    }
    if (idx >= tokens.length) {
      return { error: tr("missingCmd") };
    }
    let cmd = tokens[idx];
    idx += 1;
    if (isGdx && cmd !== "dlx" && cmd !== "exec") {
      tokens.splice(idx - 1, 0, "dlx");
      cmd = "dlx";
    }
    if (cmd === "i") cmd = "install";
    else if (cmd === "ci") cmd = "ci-install";
    else if (cmd === "rm") cmd = "remove";
    else if (cmd === "ls") cmd = "list";
    else if (cmd === "up") cmd = "update";
    else if (cmd === "export-prepare") cmd = "export_prepare";
    else if (cmd === "store") {
      const sub = tokens[idx];
      if (!sub || sub.startsWith("-")) {
        return { error: tr("storeUsage") };
      }
      cmd = "store_" + sub;
      idx += 1;
    }

    const req = {
      command: cmd,
      project: "/workspace",
      store_dir: "/store",
      is_tty: false,
    };
    const positionals = [];
    const valueFlags = {
      "--format": "format",
      "--target": "target",
      "--schema": "schema",
      "--name": "name",
      "--template": "template",
      "--fields": "fields",
      "--package": "package",
      "--out": "out",
      "--import-method": "import_method",
      "--registry": "registry",
      "--subfolder": "subfolder",
      "--local": "local",
      "--tag": "tag",
      "--source": "source",
      "--host-godot-version": "host_godot_version",
      "--host-engine-flavor": "host_engine_flavor",
    };
    const intFlags = {
      "--limit": "limit",
      "--cursor": "cursor",
      "--max-age": "max_age_days",
    };
    const boolFlags = {
      "--dry-run": "dry_run",
      "--offline": "offline",
      "--production": "production",
      "--force": "force",
      "--fast": "fast",
      "--strict": "strict",
      "--yes": "yes",
      "-y": "yes",
      "--ci": "ci",
      "--frozen-lockfile": "frozen_lockfile",
      "--check-only": "check_only",
      "--quarantine": "quarantine",
      "--repair": "repair",
      "--no-cache": "no_cache",
      "--dereference": "dereference",
      "--restore": "restore",
      "--remove": "remove",
      "--dev": "dev",
      "--link": "link",
      "--exact": "exact",
      "--compatible": "compatible",
      "--no-default-registry": "no_default_registry",
    };

    for (; idx < tokens.length; idx += 1) {
      let tok = tokens[idx];
      let inlineVal = null;
      if (tok === "--") {
        req.args = tokens.slice(idx + 1);
        break;
      }
      if (tok.startsWith("--")) {
        const eqIdx = tok.indexOf("=");
        if (eqIdx !== -1) {
          inlineVal = tok.slice(eqIdx + 1);
          tok = tok.slice(0, eqIdx);
        }
      }
      if (tok === "--json" || tok === "--verbose" || tok === "--quiet" || tok === "--no-color") {
        continue;
      }
      if (tok === "--store-dir" || tok === "--project") {
        const val = inlineVal !== null ? inlineVal : (idx + 1 < tokens.length ? tokens[++idx] : null);
        if (val === null) return { error: tr("missingFlagVal", { flag: tok }) };
        req[tok === "--store-dir" ? "store_dir" : "project"] = val;
      } else if (Object.prototype.hasOwnProperty.call(valueFlags, tok)) {
        const val = inlineVal !== null ? inlineVal : (idx + 1 < tokens.length ? tokens[++idx] : null);
        if (val === null) return { error: tr("missingFlagVal", { flag: tok }) };
        req[valueFlags[tok]] = val;
      } else if (Object.prototype.hasOwnProperty.call(intFlags, tok)) {
        const val = inlineVal !== null ? inlineVal : (idx + 1 < tokens.length ? tokens[++idx] : null);
        if (val === null) return { error: tr("missingFlagVal", { flag: tok }) };
        if (!/^\d+$/.test(val)) {
          return { error: tr("invalidIntFlag", { flag: tok, val }) };
        }
        const parsedNum = Number(val);
        if (!Number.isSafeInteger(parsedNum)) {
          return { error: tr("invalidIntFlag", { flag: tok, val }) };
        }
        req[intFlags[tok]] = parsedNum;
      } else if (Object.prototype.hasOwnProperty.call(boolFlags, tok)) {
        if (inlineVal !== null) {
          if (inlineVal === "true" || inlineVal === "1") req[boolFlags[tok]] = true;
          else if (inlineVal === "false" || inlineVal === "0") req[boolFlags[tok]] = false;
          else return { error: tr("unknownFlag", { flag: `${tok}=${inlineVal}` }) };
        } else {
          req[boolFlags[tok]] = true;
        }
      } else if (tok.startsWith("-")) {
        return { error: tr("unknownFlag", { flag: tok }) };
      } else {
        positionals.push(tok);
      }
    }

    if (cmd === "validate" && positionals.length === 1) {
      req.file = positionals[0].startsWith("/") ? positionals[0] : `/workspace/${positionals[0]}`;
    } else if (cmd === "validate" && positionals.length > 1) {
      req.files = positionals.map((item) => (item.startsWith("/") ? item : `/workspace/${item}`));
    } else if (cmd === "add" && positionals.length) {
      req.spec = positionals[0];
    } else if (cmd === "search" && positionals.length) {
      req.query = positionals[0];
    } else if ((cmd === "remove" || cmd === "eject") && positionals.length) {
      req.pkg = positionals[0];
    } else if (cmd === "override") {
      if (positionals.length) req.pkg = positionals[0];
      if (positionals.length > 1) req.version = positionals[1];
    } else if (cmd === "update" && positionals.length) {
      req.packages = positionals;
    } else if ((cmd === "exec" || cmd === "dlx") && positionals.length) {
      req.tool = positionals[0];
      if (!req.args) req.args = positionals.slice(1);
    }

    return { req };
  }

  function renderHighlightedJson(container, value) {
    const text = JSON.stringify(value, null, 2);
    const tokenRe = /("(?:\\.|[^"\\])*"(?=\s*:))|("(?:\\.|[^"\\])*")|(-?\d+(?:\.\d+)?(?:[eE][+-]?\d+)?)|\b(true|false|null)\b/g;
    container.textContent = "";
    let cursor = 0;
    let match;
    while ((match = tokenRe.exec(text)) !== null) {
      if (match.index > cursor) {
        container.appendChild(document.createTextNode(text.slice(cursor, match.index)));
      }
      const span = document.createElement("span");
      if (match[1]) span.className = "tok-key";
      else if (match[2]) span.className = "tok-str";
      else if (match[3]) span.className = "tok-num";
      else span.className = "tok-kw";
      span.textContent = match[0];
      container.appendChild(span);
      cursor = tokenRe.lastIndex;
    }
    if (cursor < text.length) {
      container.appendChild(document.createTextNode(text.slice(cursor)));
    }
  }

  function appendKvRow(dl, key, val, useCode) {
    const dt = document.createElement("dt");
    dt.textContent = key;
    const dd = document.createElement("dd");
    if (useCode) {
      const code = document.createElement("code");
      code.textContent = val;
      dd.appendChild(code);
    } else {
      dd.textContent = val;
    }
    dl.appendChild(dt);
    dl.appendChild(dd);
  }

  function renderSummary(envelope, elapsedMs) {
    summaryOutput.textContent = "";
    const statusCard = document.createElement("div");
    statusCard.className = "pg-summary-card";
    const heading = document.createElement("h3");
    heading.textContent = envelope.ok ? tr("cmdSucceeded") : tr("cmdFailed");
    statusCard.appendChild(heading);

    const dl = document.createElement("dl");
    dl.className = "pg-summary-kv";
    appendKvRow(dl, "command", String(envelope.command || "-"), true);
    appendKvRow(dl, "exit_code", String(envelope.exit_code), true);
    appendKvRow(dl, "wasm_ms", `${elapsedMs} ms`, true);
    if (envelope.data && typeof envelope.data === "object") {
      if (envelope.data.plan_hash) appendKvRow(dl, "plan_hash", String(envelope.data.plan_hash), true);
      if (typeof envelope.data.objects === "number") appendKvRow(dl, "cas_objects", String(envelope.data.objects), true);
      if (typeof envelope.data.tier === "string") appendKvRow(dl, "gdx_tier", envelope.data.tier, true);
      if (Array.isArray(envelope.data.results)) appendKvRow(dl, "search_hits", String(envelope.data.results.length), true);
      if (Array.isArray(envelope.data.operations)) appendKvRow(dl, "operations", String(envelope.data.operations.length), true);
      if (envelope.data.archive_sha256) appendKvRow(dl, "archive_sha256", String(envelope.data.archive_sha256), true);
    }
    statusCard.appendChild(dl);
    summaryOutput.appendChild(statusCard);

    if (!envelope.ok && envelope.error) {
      const errCard = document.createElement("div");
      errCard.className = "pg-summary-card";
      const errTitle = document.createElement("h3");
      errTitle.textContent = tr("errRemTitle");
      errCard.appendChild(errTitle);
      const errDl = document.createElement("dl");
      errDl.className = "pg-summary-kv";

      const codeDt = document.createElement("dt");
      codeDt.textContent = "code";
      const codeDd = document.createElement("dd");
      const errLink = document.createElement("a");
      const codeStr = String(envelope.error.code || "UNKNOWN");
      errLink.href = `../errors/index.html#${encodeURIComponent(codeStr)}`;
      errLink.textContent = codeStr;
      codeDd.appendChild(errLink);
      errDl.appendChild(codeDt);
      errDl.appendChild(codeDd);

      appendKvRow(errDl, "message", String(envelope.error.message || ""), false);
      errCard.appendChild(errDl);

      const remList = Array.isArray(envelope.error.remediation) ? envelope.error.remediation : [];
      remList.forEach((item) => {
        const note = document.createElement("p");
        note.style.margin = "0.65rem 0 0";
        note.style.fontSize = "0.84rem";
        note.textContent = `${item.description || item.action || ""}`;
        errCard.appendChild(note);
        if (item.command) {
          const btn = document.createElement("button");
          btn.type = "button";
          btn.className = "pg-mini-btn";
          btn.style.marginTop = "0.45rem";
          btn.textContent = `${tr("loadPrefix")}${item.command}`;
          btn.addEventListener("click", () => {
            rawMode = false;
            syncModeUi();
            cmdInput.value = item.command;
            cmdInput.focus();
          });
          errCard.appendChild(btn);
        }
      });
      summaryOutput.appendChild(errCard);
    }

    if (Array.isArray(envelope.warnings) && envelope.warnings.length) {
      const warnCard = document.createElement("div");
      warnCard.className = "pg-summary-card";
      const warnTitle = document.createElement("h3");
      warnTitle.textContent = tr("warningsTitle", { n: envelope.warnings.length });
      warnCard.appendChild(warnTitle);
      const ul = document.createElement("ul");
      ul.style.margin = "0";
      ul.style.paddingLeft = "1.2rem";
      envelope.warnings.forEach((item) => {
        const li = document.createElement("li");
        li.textContent = String(item);
        ul.appendChild(li);
      });
      warnCard.appendChild(ul);
      summaryOutput.appendChild(warnCard);
    }
  }

  function renderHistory() {
    historyOutput.textContent = "";
    if (!runHistory.length) {
      const empty = document.createElement("p");
      empty.className = "pg-tree-empty";
      empty.textContent = tr("historyEmpty");
      historyOutput.appendChild(empty);
      return;
    }
    const list = document.createElement("div");
    list.className = "pg-history-list";
    runHistory.forEach((entry) => {
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "pg-history-item";
      const left = document.createElement("span");
      left.textContent = entry.label;
      const right = document.createElement("span");
      right.textContent = `${entry.ok ? "ok" : entry.errorCode} · ${entry.elapsedMs}ms`;
      right.style.color = entry.ok ? "var(--ok)" : "var(--danger)";
      btn.appendChild(left);
      btn.appendChild(right);
      btn.addEventListener("click", () => {
        if (entry.rawMode) {
          rawMode = true;
          rawJsonInput.value = entry.label;
        } else {
          rawMode = false;
          cmdInput.value = entry.label;
        }
        syncModeUi();
        renderEnvelope(entry.envelope, entry.elapsedMs);
      });
      list.appendChild(btn);
    });
    historyOutput.appendChild(list);
  }

  function renderOutputMeta(envelope, elapsedMs) {
    outputMeta.textContent = "";
    const badge = document.createElement("span");
    badge.className = envelope.ok ? "badge badge-ok" : "badge badge-manual";
    badge.textContent = envelope.ok ? "ok: true" : String(envelope.error?.code || "error");
    const addSep = () => {
      const sep = document.createElement("span");
      sep.className = "pg-meta-sep";
      sep.textContent = "·";
      outputMeta.appendChild(sep);
    };
    const exitSpan = document.createElement("span");
    exitSpan.textContent = `exit ${envelope.exit_code}`;
    const timeSpan = document.createElement("span");
    timeSpan.textContent = `${elapsedMs} ms`;
    const coreSpan = document.createElement("span");
    coreSpan.textContent = `core ${envelope.duration_ms} ms`;
    outputMeta.appendChild(badge);
    outputMeta.appendChild(exitSpan);
    addSep();
    outputMeta.appendChild(timeSpan);
    addSep();
    outputMeta.appendChild(coreSpan);
  }

  function renderEnvelope(envelope, elapsedMs) {
    lastEnvelope = envelope;
    renderOutputMeta(envelope, elapsedMs);
    renderHighlightedJson(jsonOutput, envelope);
    renderSummary(envelope, elapsedMs);
  }

  function formatBytes(size) {
    if (size < 1024) return `${size}B`;
    return `${(size / 1024).toFixed(1)}K`;
  }

  function renderFileTree(snapshot) {
    if (!snapshot) return;
    lastSnapshot = snapshot;
    fileTree.textContent = "";
    const groups = [
      { label: "/workspace", items: snapshot.workspace || [] },
      { label: "/store (CAS)", items: snapshot.store || [] },
      { label: "/registry (file://)", items: snapshot.registry || [] },
    ];
    groups.forEach((group) => {
      const section = document.createElement("div");
      section.className = "pg-tree-group";
      const heading = document.createElement("h3");
      heading.textContent = `${group.label} (${group.items.length})`;
      section.appendChild(heading);
      if (!group.items.length) {
        const empty = document.createElement("div");
        empty.className = "pg-tree-empty";
        empty.textContent = tr("emptyDir");
        section.appendChild(empty);
      } else {
        group.items.forEach((item) => {
          const btn = document.createElement("button");
          btn.type = "button";
          btn.className = "pg-tree-item" + (item.path === activePath ? " active" : "");
          const nameSpan = document.createElement("span");
          nameSpan.className = "pg-tree-name";
          nameSpan.textContent = item.path.replace(/^\/(?:workspace|store|registry)\//, "");
          nameSpan.title = item.path;
          const sizeSpan = document.createElement("span");
          sizeSpan.className = "pg-tree-size";
          sizeSpan.textContent = formatBytes(item.size);
          btn.appendChild(nameSpan);
          btn.appendChild(sizeSpan);
          btn.addEventListener("click", () => {
            runExclusive(async () => {
              await saveActiveEditorIfDirty();
              await openFile(item.path);
            });
          });
          section.appendChild(btn);
        });
      }
      fileTree.appendChild(section);
    });
  }

  async function openFile(filePath, snapshotOverride) {
    openSeq += 1;
    const mySeq = openSeq;
    const res = await rpc("readFile", { path: filePath });
    if (mySeq !== openSeq) return;
    activePath = filePath;
    editorDirty = false;
    if (!res.ok) {
      activeReadOnly = true;
      editorPath.textContent = filePath + tr("readOnlyTag");
      editorSize.textContent = formatBytes(0);
      editorTextarea.value = "";
      editorTextarea.readOnly = true;
      saveFileBtn.disabled = true;
      deleteFileBtn.disabled = true;
      showBanner(tr("missingFile", { path: filePath }), "warn");
    } else {
      activeReadOnly = !filePath.startsWith("/workspace/") || Boolean(res.binary);
      editorPath.textContent = filePath + (activeReadOnly ? tr("readOnlyTag") : "");
      editorSize.textContent = formatBytes(res.size || 0);
      editorTextarea.value = res.content || "";
      editorTextarea.readOnly = activeReadOnly;
      saveFileBtn.disabled = activeReadOnly;
      deleteFileBtn.disabled = !filePath.startsWith("/workspace/");
    }
    if (snapshotOverride) {
      renderFileTree(snapshotOverride);
    } else if (lastSnapshot) {
      renderFileTree(lastSnapshot);
    }
  }

  function renderQuickCommands(cmds) {
    quickCmdsWrap.textContent = "";
    (cmds || []).forEach((cmd) => {
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "pg-mini-btn";
      btn.textContent = cmd;
      btn.addEventListener("click", () => {
        runExclusive(async () => {
          rawMode = false;
          syncModeUi();
          cmdInput.value = cmd;
          await executeCurrentCore();
        });
      });
      quickCmdsWrap.appendChild(btn);
    });
  }

  function syncModeUi() {
    rawWrap.classList.toggle("visible", rawMode);
    modeToggleBtn.textContent = rawMode ? tr("cliMode") : tr("rawJson");
  }

  async function saveActiveEditorIfDirty() {
    if (!activeReadOnly && editorDirty && activePath.startsWith("/workspace/")) {
      const res = await rpc("writeFile", { path: activePath, content: editorTextarea.value });
      editorDirty = false;
      return res;
    }
    return null;
  }

  async function executeCurrentCore(opts) {
    if (!opts || !opts.preserveBanner) hideBanner();
    await saveActiveEditorIfDirty();
    let req;
    let label;
    if (rawMode) {
      label = rawJsonInput.value.trim();
      try {
        req = JSON.parse(label);
      } catch (error) {
        showBanner(tr("invalidJson", { msg: error.message }), "danger");
        return;
      }
    } else {
      label = cmdInput.value.trim();
      const parsed = parseCliToRequest(label);
      if (parsed.error) {
        showBanner(parsed.error, "warn");
        return;
      }
      req = parsed.req;
      rawJsonInput.value = JSON.stringify(req, null, 2);
    }

    const selectedFlavor = ALLOWED_FLAVORS.has(hostFlavorSelect.value) ? hostFlavorSelect.value : "standard";
    const config = {
      host_godot_version: hostGodotInput.value.trim() || "4.7.2",
      host_engine_flavor: selectedFlavor,
    };
    const res = await rpc("exec", { req, config });
    renderEnvelope(res.envelope, res.elapsedMs);
    renderFileTree(res.files);
    updateVfsStatus(res.vfs);
    runHistory.unshift({
      label,
      rawMode,
      ok: Boolean(res.envelope.ok),
      errorCode: res.envelope.error ? res.envelope.error.code : "",
      elapsedMs: res.elapsedMs,
      envelope: res.envelope,
    });
    runHistory = runHistory.slice(0, 20);
    renderHistory();
    await openFile(activePath, res.files).catch(() => {});
  }

  async function applyScenario(scenario, overrideFiles) {
    currentScenario = scenario;
    scenarioSelect.value = scenario.id;
    hostGodotInput.value = scenario.hostGodot;
    hostFlavorSelect.value = ALLOWED_FLAVORS.has(scenario.hostFlavor) ? scenario.hostFlavor : "standard";
    cmdInput.value = scenario.command;
    renderQuickCommands(scenario.quickCmds);
    if (scenario.requiresCommunityIndex) {
      try {
        const fetched = await rpc("fetchCommunityRegistry");
        showBanner(tr("communityLoaded", { count: fetched.packageCount }), "warn");
      } catch (err) {
        showBanner(tr("communityOffline", { msg: err && err.message ? err.message : String(err) }), "warn");
      }
    }
    const filesToLoad = overrideFiles || scenario.files;
    const res = await rpc("loadScenario", { files: filesToLoad });
    renderFileTree(res.files);
    updateVfsStatus(res.vfs);
    const firstFile = Object.keys(filesToLoad)[0] || "/workspace/godot.json";
    await openFile(firstFile, res.files);
  }

  async function boot() {
    SCENARIOS.forEach((sc) => {
      const opt = document.createElement("option");
      opt.value = sc.id;
      opt.textContent = sc.label;
      scenarioSelect.appendChild(opt);
    });

    const shared = decodeStateHash();
    if (shared && shared.scenario) {
      const matched = SCENARIOS.find((item) => item.id === shared.scenario);
      if (matched) currentScenario = matched;
    }

    worker = new Worker(WORKER_URL);
    worker.onmessage = (event) => {
      const data = event.data || {};
      const entry = pending.get(data.id);
      if (!entry) return;
      pending.delete(data.id);
      if (data.ok === false && data.error && data.exists !== false) {
        entry.reject(new Error(data.error));
      } else {
        entry.resolve(data);
      }
    };
    const resetWorkerOnCrash = (errMsg) => {
      wasmReady = false;
      busy = false;
      if (worker) {
        try {
          worker.terminate();
        } catch {
        }
        worker = null;
      }
      setStatus("error", tr("wasmUnavailable"));
      showBanner(tr("wasmLoadError"), "danger");
      const crashError = new Error(errMsg || tr("workerCrashed"));
      for (const entry of pending.values()) {
        entry.reject(crashError);
      }
      pending.clear();
      if (vfsClearBtn) vfsClearBtn.disabled = false;
    };
    worker.onerror = (event) => {
      resetWorkerOnCrash(event && event.message);
    };
    worker.onmessageerror = () => {
      resetWorkerOnCrash(tr("workerCrashed"));
    };

    try {
      const initialFiles = (shared && shared.files && typeof shared.files === "object" && !Array.isArray(shared.files)) ? shared.files : currentScenario.files;
      const info = await rpc("init", {
        files: initialFiles,
        forceSeed: Boolean(shared),
        vfsMode: "opfs",
      });
      wasmReady = true;
      busy = true;
      try {
        setStatus("ready", tr("wasmReady", { v: info.coreVersion, abi: info.abiVersion }));
        renderFileTree(info.files);
        updateVfsStatus(info.vfs);
        scenarioSelect.value = currentScenario.id;
        hostGodotInput.value = (shared && shared.hostGodot) ? String(shared.hostGodot) : currentScenario.hostGodot;
        hostFlavorSelect.value = (shared && ALLOWED_FLAVORS.has(shared.hostFlavor)) ? shared.hostFlavor : currentScenario.hostFlavor;
        cmdInput.value = (shared && shared.command) ? String(shared.command) : currentScenario.command;
        renderQuickCommands(currentScenario.quickCmds);
        if (info.hydratedFromOpfs) {
          showBanner(tr("restoredOpfs"), "warn");
          await openFile("/workspace/godot.json", info.files);
        } else {
          let keepBanner = false;
          if (currentScenario.requiresCommunityIndex) {
            keepBanner = true;
            try {
              const fetched = await rpc("fetchCommunityRegistry");
              showBanner(tr("communityLoaded", { count: fetched.packageCount }), "warn");
              renderFileTree(fetched.files);
              updateVfsStatus(fetched.vfs);
            } catch (err) {
              showBanner(tr("communityOffline", { msg: err && err.message ? err.message : String(err) }), "warn");
            }
          }
          await openFile(Object.keys(initialFiles)[0] || "/workspace/godot.json", info.files);
          await executeCurrentCore({ preserveBanner: keepBanner });
        }
      } finally {
        busy = false;
      }
    } catch (error) {
      setStatus("error", tr("wasmUnavailable"));
      showBanner(tr("wasmInitError", { msg: error.message }), "danger");
      if (vfsClearBtn) vfsClearBtn.disabled = false;
    }
  }

  editorTextarea.addEventListener("input", () => {
    if (!activeReadOnly) {
      editorDirty = true;
      editorSize.textContent = formatBytes(new TextEncoder().encode(editorTextarea.value).length);
    }
  });

  tabButtons.forEach((btn) => {
    btn.addEventListener("click", () => {
      const target = btn.getAttribute("data-pg-tab");
      tabButtons.forEach((item) => {
        const isActive = item === btn;
        item.classList.toggle("active", isActive);
        item.setAttribute("aria-selected", isActive ? "true" : "false");
      });
      outPanes.forEach((pane) => pane.classList.toggle("active", pane.getAttribute("data-pg-pane") === target));
    });
  });

  scenarioSelect.addEventListener("change", () => {
    const requestedId = scenarioSelect.value;
    if (!wasmReady || busy) {
      scenarioSelect.value = currentScenario.id;
      return;
    }
    runExclusive(async () => {
      const matched = SCENARIOS.find((item) => item.id === requestedId) || SCENARIOS[0];
      try {
        await applyScenario(matched);
        await executeCurrentCore({ preserveBanner: Boolean(matched.requiresCommunityIndex) });
      } catch (err) {
        scenarioSelect.value = currentScenario.id;
        throw err;
      }
    });
  });

  runBtn.addEventListener("click", () => {
    runExclusive(() => executeCurrentCore());
  });

  cmdInput.addEventListener("keydown", (event) => {
    if (event.key === "Enter" && (event.metaKey || event.ctrlKey || !event.shiftKey)) {
      event.preventDefault();
      runExclusive(() => executeCurrentCore());
    }
  });

  editorTextarea.addEventListener("keydown", (event) => {
    if (event.key === "Enter" && (event.metaKey || event.ctrlKey)) {
      event.preventDefault();
      runExclusive(() => executeCurrentCore());
    }
  });

  rawJsonInput.addEventListener("keydown", (event) => {
    if (event.key === "Enter" && (event.metaKey || event.ctrlKey)) {
      event.preventDefault();
      runExclusive(() => executeCurrentCore());
    }
  });

  modeToggleBtn.addEventListener("click", () => {
    rawMode = !rawMode;
    if (rawMode) {
      const parsed = parseCliToRequest(cmdInput.value);
      if (parsed.req) rawJsonInput.value = JSON.stringify(parsed.req, null, 2);
    }
    syncModeUi();
  });

  saveFileBtn.addEventListener("click", () => {
    runExclusive(async () => {
      if (activeReadOnly) return;
      editorDirty = true;
      const res = await saveActiveEditorIfDirty();
      if (res) {
        renderFileTree(res.files);
        updateVfsStatus(res.vfs);
      }
      showBanner(tr("savedVfs", { path: activePath }), "warn");
    });
  });

  deleteFileBtn.addEventListener("click", () => {
    runExclusive(async () => {
      if (!activePath.startsWith("/workspace/")) return;
      editorDirty = false;
      const res = await rpc("deleteFile", { path: activePath });
      renderFileTree(res.files);
      updateVfsStatus(res.vfs);
      const nextFile = (res.files.workspace[0] && res.files.workspace[0].path) || "/registry/index.json";
      await openFile(nextFile, res.files);
    });
  });

  newFileBtn.addEventListener("click", () => {
    runExclusive(async () => {
      const rawName = window.prompt(tr("newFilePrompt"), "override.json");
      if (!rawName) return;
      const clean = rawName.trim().replace(/^\/+/, "");
      const segs = clean.split("/");
      if (!clean || clean.includes("\\") || segs.some((s) => !s || s === "." || s === "..")) {
        showBanner(tr("invalidRelFile"), "danger");
        return;
      }
      const target = `/workspace/${clean}`;
      const res = await rpc("writeFile", { path: target, content: "{}\n" });
      renderFileTree(res.files);
      updateVfsStatus(res.vfs);
      await openFile(target, res.files);
    });
  });

  tamperBtn.addEventListener("click", () => {
    runExclusive(async () => {
      const res = await rpc("tamperCasBlob");
      if (!res.ok) {
        showBanner(res.message || tr("needInstallCas"), "warn");
        return;
      }
      renderFileTree(res.files);
      updateVfsStatus(res.vfs);
      showBanner(tr("tamperedCas", { path: res.tamperedPath }), "warn");
      cmdInput.value = "gdpm store verify";
    });
  });

  if (vfsBackendSelect) {
    vfsBackendSelect.addEventListener("change", () => {
      runExclusive(async () => {
        const mode = vfsBackendSelect.value === "memfs" ? "memfs" : "opfs";
        const res = await rpc("vfsSwitchBackend", { mode });
        renderFileTree(res.files);
        updateVfsStatus(res.vfs);
        showBanner(tr("switchedBackend", { backend: res.vfs.backend }), "warn");
      });
    });
  }

  if (vfsSyncBtn) {
    vfsSyncBtn.addEventListener("click", () => {
      runExclusive(async () => {
        const res = await rpc("vfsSync");
        renderFileTree(res.files);
        updateVfsStatus(res.vfs);
        showBanner(tr("syncedOpfs", { files: res.vfs.opfsFiles, ms: res.vfs.lastSyncMs }), "warn");
      });
    });
  }

  if (vfsClearBtn) {
    vfsClearBtn.addEventListener("click", () => {
      if (!wasmReady) {
        (async () => {
          try {
            if (navigator.storage && typeof navigator.storage.getDirectory === "function") {
              const root = await navigator.storage.getDirectory();
              await root.removeEntry("gdpm-playground-v1", { recursive: true });
            }
            showBanner(tr("clearedOpfs"), "warn");
          } catch (err) {
            if (err && err.name !== "NotFoundError") {
              showBanner(err.message || String(err), "danger");
            }
          }
        })();
        return;
      }
      runExclusive(async () => {
        const res = await rpc("vfsWipeOpfs", { files: currentScenario.files });
        renderFileTree(res.files);
        updateVfsStatus(res.vfs);
        await openFile(Object.keys(currentScenario.files)[0] || "/workspace/godot.json", res.files);
        showBanner(tr("clearedOpfs"), "warn");
      });
    });
  }

  resetBtn.addEventListener("click", () => {
    runExclusive(async () => {
      hideBanner();
      await applyScenario(currentScenario);
      await executeCurrentCore({ preserveBanner: Boolean(currentScenario.requiresCommunityIndex) });
    });
  });

  shareBtn.addEventListener("click", () => {
    runExclusive(async () => {
      await saveActiveEditorIfDirty();
      const snap = await rpc("listFiles");
      const workspaceFiles = {};
      for (const item of snap.files.workspace || []) {
        if (
          item.path.startsWith("/workspace/") &&
          !item.path.startsWith("/workspace/addons/") &&
          !item.path.endsWith(".zip") &&
          item.size < 16384
        ) {
          const readRes = await rpc("readFile", { path: item.path });
          if (readRes.ok && !readRes.binary) workspaceFiles[item.path] = readRes.content;
        }
      }
      const encoded = encodeStateHash({
        scenario: currentScenario.id,
        hostGodot: hostGodotInput.value.trim() || "4.7.2",
        hostFlavor: ALLOWED_FLAVORS.has(hostFlavorSelect.value) ? hostFlavorSelect.value : "standard",
        command: cmdInput.value.trim(),
        files: workspaceFiles,
      });
      if (encoded.error) {
        showBanner(encoded.error, "warn");
        return;
      }
      history.replaceState(null, "", encoded.hash);
      let copied = false;
      if (navigator.clipboard && typeof navigator.clipboard.writeText === "function") {
        try {
          await navigator.clipboard.writeText(window.location.href);
          copied = true;
        } catch {
          copied = false;
        }
      }
      showBanner(copied ? tr("shareCopied") : tr("shareUpdatedOnly"), "warn");
    });
  });

  copyJsonBtn.addEventListener("click", async () => {
    if (!lastEnvelope || !navigator.clipboard || typeof navigator.clipboard.writeText !== "function") {
      copyJsonBtn.textContent = tr("copyFailed");
      if (copyTimer) clearTimeout(copyTimer);
      copyTimer = setTimeout(() => {
        copyJsonBtn.textContent = tr("copyJson");
      }, 1200);
      return;
    }
    let copied = false;
    try {
      await navigator.clipboard.writeText(JSON.stringify(lastEnvelope, null, 2));
      copied = true;
    } catch {
      copied = false;
    }
    copyJsonBtn.textContent = copied ? tr("copied") : tr("copyFailed");
    if (copyTimer) clearTimeout(copyTimer);
    copyTimer = setTimeout(() => {
      copyJsonBtn.textContent = tr("copyJson");
    }, 1200);
  });

  syncModeUi();
  boot();
})();
