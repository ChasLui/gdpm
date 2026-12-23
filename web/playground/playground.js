(function () {
  const WORKER_URL = "./worker.js";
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
      label: "Quickstart: Plan & Install",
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
      label: "Schema Validation (Draft 2020-12)",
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
      label: "Engine Flavor Conflict (standard vs mono)",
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
      label: "CAS Integrity & Tamper Detection",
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
      label: "gdx Ephemeral Tool Gate",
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
      label: "Schema & Stub Codegen (TS / PYI)",
      hostGodot: "4.7.2",
      hostFlavor: "standard",
      command: "gdpm schema --format ts",
      quickCmds: ["gdpm schema --format ts", "gdpm schema --format pyi", "gdpm schema --target mcp-plan"],
      files: {
        "/workspace/godot.json": JSON.stringify(BASE_MANIFEST, null, 2) + "\n",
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
  const pending = new Map();
  let wasmReady = false;
  let rawMode = false;
  let activePath = "/workspace/godot.json";
  let activeReadOnly = false;
  let currentScenario = SCENARIOS[0];
  let lastEnvelope = null;
  let runHistory = [];

  function setStatus(state, text) {
    statusBadge.setAttribute("data-state", state);
    statusText.textContent = text;
  }

  function updateVfsStatus(vfsStats) {
    if (!vfsStats || !vfsStatusBadge || !vfsStatusText) return;
    const isOpfs = vfsStats.backend && vfsStats.backend.startsWith("opfs");
    if (isOpfs) {
      vfsStatusBadge.setAttribute("data-state", "ready");
      const modeLabel = vfsStats.backend === "opfs-sync-handle" ? "OPFS SyncHandle" : "OPFS Writable";
      vfsStatusText.textContent = `${modeLabel} · ${vfsStats.opfsFiles} files`;
    } else {
      vfsStatusBadge.setAttribute("data-state", vfsStats.opfsSupported ? "loading" : "error");
      vfsStatusText.textContent = vfsStats.opfsSupported ? "MEMFS · Ephemeral" : "MEMFS Fallback";
    }
    if (vfsBackendSelect) {
      vfsBackendSelect.value = isOpfs ? "opfs" : "memfs";
      const opfsOpt = vfsBackendSelect.querySelector('option[value="opfs"]');
      if (opfsOpt) opfsOpt.disabled = !vfsStats.opfsSupported;
    }
    if (vfsSyncBtn) vfsSyncBtn.disabled = !isOpfs;
    if (vfsClearBtn) vfsClearBtn.disabled = !vfsStats.opfsSupported;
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
    title.textContent = "OPFS / VFS Telemetry";
    card.appendChild(title);
    const dl = document.createElement("dl");
    dl.className = "pg-summary-kv";
    appendKvRow(dl, "active_backend", String(vfsStats.backend || "memfs"), true);
    appendKvRow(dl, "namespace", String(vfsStats.namespace || "-"), true);
    appendKvRow(dl, "opfs_supported", String(Boolean(vfsStats.opfsSupported)), true);
    appendKvRow(dl, "hydrated_reload", String(Boolean(vfsStats.hydratedFromOpfs)), true);
    appendKvRow(dl, "persisted", `${vfsStats.opfsFiles || 0} files (${formatQuota(vfsStats.opfsBytes || 0)})`, true);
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
    mountTitle.textContent = "Mount Table";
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

  function encodeStateHash(stateObj) {
    const jsonBytes = new TextEncoder().encode(JSON.stringify(stateObj));
    let binary = "";
    for (let idx = 0; idx < jsonBytes.length; idx += 1) {
      binary += String.fromCharCode(jsonBytes[idx]);
    }
    return "#v1=" + btoa(binary).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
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
      return parsed && typeof parsed === "object" ? parsed : null;
    } catch {
      return null;
    }
  }

  function tokenizeCommand(rawText) {
    const tokens = [];
    let current = "";
    let quote = "";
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
      } else if (/\s/.test(ch)) {
        if (current) {
          tokens.push(current);
          current = "";
        }
      } else {
        current += ch;
      }
    }
    if (current) tokens.push(current);
    return tokens;
  }

  function parseCliToRequest(rawText) {
    const tokens = tokenizeCommand(rawText.trim());
    if (!tokens.length) {
      return { error: "Enter a gdpm or gdx command first." };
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
      return { error: "Missing command after prefix." };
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
        return { error: "Usage: gdpm store <status|verify|prune>" };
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
    };

    for (; idx < tokens.length; idx += 1) {
      const tok = tokens[idx];
      if (tok === "--json" || tok === "--verbose" || tok === "--quiet" || tok === "--no-color") {
        continue;
      }
      if (tok === "--store-dir" && idx + 1 < tokens.length) {
        idx += 1;
        req.store_dir = tokens[idx];
      } else if (tok === "--project" && idx + 1 < tokens.length) {
        idx += 1;
        req.project = tokens[idx];
      } else if (Object.prototype.hasOwnProperty.call(valueFlags, tok) && idx + 1 < tokens.length) {
        idx += 1;
        req[valueFlags[tok]] = tokens[idx];
      } else if (Object.prototype.hasOwnProperty.call(intFlags, tok) && idx + 1 < tokens.length) {
        idx += 1;
        const parsedInt = Number.parseInt(tokens[idx], 10);
        if (!Number.isInteger(parsedInt) || parsedInt < 0) {
          return { error: `Invalid non-negative integer for ${tok}: ${tokens[idx]}` };
        }
        req[intFlags[tok]] = parsedInt;
      } else if (Object.prototype.hasOwnProperty.call(boolFlags, tok)) {
        req[boolFlags[tok]] = true;
      } else if (tok === "--") {
        req.args = tokens.slice(idx + 1);
        break;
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
    heading.textContent = envelope.ok ? "Command succeeded" : "Command returned structured error";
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
      errTitle.textContent = "Error & Remediation";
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
          btn.textContent = `Load: ${item.command}`;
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
      warnTitle.textContent = `Warnings (${envelope.warnings.length})`;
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
      empty.textContent = "Run a command to record execution history.";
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
        empty.textContent = "Empty";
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
            openFile(item.path).catch(() => {});
          });
          section.appendChild(btn);
        });
      }
      fileTree.appendChild(section);
    });
  }

  async function openFile(filePath) {
    const res = await rpc("readFile", { path: filePath });
    activePath = filePath;
    activeReadOnly = !filePath.startsWith("/workspace/") || Boolean(res.binary);
    editorPath.textContent = filePath + (activeReadOnly ? " (read-only)" : "");
    editorSize.textContent = formatBytes(res.size || 0);
    editorTextarea.value = res.content || "";
    editorTextarea.readOnly = activeReadOnly;
    saveFileBtn.disabled = activeReadOnly;
    deleteFileBtn.disabled = !filePath.startsWith("/workspace/");
    const snap = await rpc("listFiles");
    renderFileTree(snap.files);
  }

  function renderQuickCommands(cmds) {
    quickCmdsWrap.textContent = "";
    (cmds || []).forEach((cmd) => {
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "pg-mini-btn";
      btn.textContent = cmd;
      btn.addEventListener("click", () => {
        rawMode = false;
        syncModeUi();
        cmdInput.value = cmd;
        executeCurrent().catch(() => {});
      });
      quickCmdsWrap.appendChild(btn);
    });
  }

  function syncModeUi() {
    rawWrap.classList.toggle("visible", rawMode);
    modeToggleBtn.textContent = rawMode ? "CLI Mode" : "Raw JSON";
  }

  async function saveActiveEditorIfDirty() {
    if (!activeReadOnly && activePath.startsWith("/workspace/")) {
      await rpc("writeFile", { path: activePath, content: editorTextarea.value });
    }
  }

  async function executeCurrent() {
    if (!wasmReady) return;
    hideBanner();
    await saveActiveEditorIfDirty();
    let req;
    let label;
    if (rawMode) {
      label = rawJsonInput.value.trim();
      try {
        req = JSON.parse(label);
      } catch (error) {
        showBanner(`Invalid JSON request payload: ${error.message}`, "danger");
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

    const config = {
      host_godot_version: hostGodotInput.value.trim() || "4.7.2",
      host_engine_flavor: hostFlavorSelect.value,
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
    await openFile(activePath).catch(() => {});
  }

  async function applyScenario(scenario, overrideFiles) {
    currentScenario = scenario;
    scenarioSelect.value = scenario.id;
    hostGodotInput.value = scenario.hostGodot;
    hostFlavorSelect.value = scenario.hostFlavor;
    cmdInput.value = scenario.command;
    renderQuickCommands(scenario.quickCmds);
    const filesToLoad = overrideFiles || scenario.files;
    const res = await rpc("loadScenario", { files: filesToLoad });
    renderFileTree(res.files);
    updateVfsStatus(res.vfs);
    const firstFile = Object.keys(filesToLoad)[0] || "/workspace/godot.json";
    await openFile(firstFile);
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
      if (data.ok === false && data.error) {
        entry.reject(new Error(data.error));
      } else {
        entry.resolve(data);
      }
    };
    worker.onerror = (event) => {
      setStatus("error", "WASM unavailable");
      showBanner(
        "Failed to load playground/wasm/gdpm.wasm. If running a local static preview, build WASM with `python3 scripts/build_wasm.py --out build/wasm` and pass `--wasm-dir build/wasm`.",
        "danger"
      );
      if (event && event.message) console.error(event.message);
    };

    try {
      const initialFiles = (shared && shared.files) ? shared.files : currentScenario.files;
      const info = await rpc("init", {
        files: initialFiles,
        forceSeed: Boolean(shared),
        vfsMode: "opfs",
      });
      wasmReady = true;
      setStatus("ready", `WASM Ready · v${info.coreVersion} (ABI v${info.abiVersion})`);
      renderFileTree(info.files);
      updateVfsStatus(info.vfs);
      scenarioSelect.value = currentScenario.id;
      hostGodotInput.value = (shared && shared.hostGodot) ? shared.hostGodot : currentScenario.hostGodot;
      hostFlavorSelect.value = (shared && shared.hostFlavor) ? shared.hostFlavor : currentScenario.hostFlavor;
      cmdInput.value = (shared && shared.command) ? shared.command : currentScenario.command;
      renderQuickCommands(currentScenario.quickCmds);
      if (info.hydratedFromOpfs) {
        showBanner("Restored /workspace and /store CAS from browser OPFS.", "warn");
        await openFile("/workspace/godot.json");
      } else {
        await openFile(Object.keys(initialFiles)[0] || "/workspace/godot.json");
        await executeCurrent();
      }
    } catch (error) {
      setStatus("error", "WASM unavailable");
      showBanner(
        `WASM runtime failed to initialize: ${error.message}. Run \`python3 scripts/build_wasm.py --out build/wasm\` to enable the live engine.`,
        "danger"
      );
    }
  }

  tabButtons.forEach((btn) => {
    btn.addEventListener("click", () => {
      const target = btn.getAttribute("data-pg-tab");
      tabButtons.forEach((item) => item.classList.toggle("active", item === btn));
      outPanes.forEach((pane) => pane.classList.toggle("active", pane.getAttribute("data-pg-pane") === target));
    });
  });

  scenarioSelect.addEventListener("change", () => {
    const matched = SCENARIOS.find((item) => item.id === scenarioSelect.value) || SCENARIOS[0];
    applyScenario(matched).then(() => executeCurrent()).catch((err) => showBanner(err.message, "danger"));
  });

  runBtn.addEventListener("click", () => {
    executeCurrent().catch((err) => showBanner(err.message, "danger"));
  });

  cmdInput.addEventListener("keydown", (event) => {
    if (event.key === "Enter" && (event.metaKey || event.ctrlKey || !event.shiftKey)) {
      event.preventDefault();
      executeCurrent().catch((err) => showBanner(err.message, "danger"));
    }
  });

  editorTextarea.addEventListener("keydown", (event) => {
    if (event.key === "Enter" && (event.metaKey || event.ctrlKey)) {
      event.preventDefault();
      executeCurrent().catch((err) => showBanner(err.message, "danger"));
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

  saveFileBtn.addEventListener("click", async () => {
    if (activeReadOnly) return;
    await saveActiveEditorIfDirty();
    const snap = await rpc("listFiles");
    renderFileTree(snap.files);
    updateVfsStatus(snap.vfs);
    showBanner(`Saved ${activePath} and synced to VFS.`, "warn");
  });

  deleteFileBtn.addEventListener("click", async () => {
    if (!activePath.startsWith("/workspace/")) return;
    const res = await rpc("deleteFile", { path: activePath });
    renderFileTree(res.files);
    updateVfsStatus(res.vfs);
    const nextFile = (res.files.workspace[0] && res.files.workspace[0].path) || "/registry/index.json";
    await openFile(nextFile);
  });

  newFileBtn.addEventListener("click", async () => {
    const rawName = window.prompt("New file path inside /workspace:", "override.json");
    if (!rawName) return;
    const clean = rawName.trim().replace(/^\/+/, "");
    if (!clean || clean.includes("..")) {
      showBanner("Invalid relative file name.", "danger");
      return;
    }
    const target = `/workspace/${clean}`;
    const res = await rpc("writeFile", { path: target, content: "{}\n" });
    renderFileTree(res.files);
    updateVfsStatus(res.vfs);
    await openFile(target);
  });

  tamperBtn.addEventListener("click", async () => {
    const res = await rpc("tamperCasBlob");
    if (!res.ok) {
      showBanner(res.message || "Install a package first to populate /store/files.", "warn");
      return;
    }
    renderFileTree(res.files);
    updateVfsStatus(res.vfs);
    showBanner(`Tampered CAS blob: ${res.tamperedPath}. Run \`gdpm store verify\` to trigger ERR_HASH_MISMATCH.`, "warn");
    cmdInput.value = "gdpm store verify";
  });

  if (vfsBackendSelect) {
    vfsBackendSelect.addEventListener("change", async () => {
      const mode = vfsBackendSelect.value === "memfs" ? "memfs" : "opfs";
      const res = await rpc("vfsSwitchBackend", { mode });
      renderFileTree(res.files);
      updateVfsStatus(res.vfs);
      showBanner(`Switched VFS mount backend to ${res.vfs.backend}.`, "warn");
    });
  }

  if (vfsSyncBtn) {
    vfsSyncBtn.addEventListener("click", async () => {
      const res = await rpc("vfsSync");
      renderFileTree(res.files);
      updateVfsStatus(res.vfs);
      showBanner(`Synced VFS to OPFS (${res.vfs.opfsFiles} files, ${res.vfs.lastSyncMs} ms).`, "warn");
    });
  }

  if (vfsClearBtn) {
    vfsClearBtn.addEventListener("click", async () => {
      const res = await rpc("vfsWipeOpfs", { files: currentScenario.files });
      renderFileTree(res.files);
      updateVfsStatus(res.vfs);
      await openFile(Object.keys(currentScenario.files)[0] || "/workspace/godot.json");
      showBanner("Cleared browser OPFS namespace and reset /workspace.", "warn");
    });
  }

  resetBtn.addEventListener("click", () => {
    hideBanner();
    applyScenario(currentScenario).then(() => executeCurrent()).catch((err) => showBanner(err.message, "danger"));
  });

  shareBtn.addEventListener("click", async () => {
    const snap = await rpc("listFiles");
    const workspaceFiles = {};
    for (const item of snap.files.workspace || []) {
      if (item.path.startsWith("/workspace/") && !item.path.endsWith(".zip") && item.size < 16384) {
        const readRes = await rpc("readFile", { path: item.path });
        if (!readRes.binary) workspaceFiles[item.path] = readRes.content;
      }
    }
    const hash = encodeStateHash({
      scenario: currentScenario.id,
      hostGodot: hostGodotInput.value.trim() || "4.7.2",
      hostFlavor: hostFlavorSelect.value,
      command: cmdInput.value.trim(),
      files: workspaceFiles,
    });
    history.replaceState(null, "", hash);
    if (navigator.clipboard) {
      navigator.clipboard.writeText(window.location.href).catch(() => {});
    }
    showBanner("Shareable playground URL copied to clipboard (encoded in URL hash).", "warn");
  });

  copyJsonBtn.addEventListener("click", () => {
    if (!lastEnvelope || !navigator.clipboard) return;
    navigator.clipboard.writeText(JSON.stringify(lastEnvelope, null, 2)).catch(() => {});
    copyJsonBtn.textContent = "Copied";
    setTimeout(() => {
      copyJsonBtn.textContent = "Copy JSON";
    }, 1200);
  });

  syncModeUi();
  boot();
})();
