import { execFile } from "node:child_process";
import { existsSync } from "node:fs";
import { promisify } from "node:util";
import { resolve, dirname } from "node:path";
import { fileURLToPath } from "node:url";

const execFileAsync = promisify(execFile);
const __dirname = dirname(fileURLToPath(import.meta.url));

function defaultBin() {
  if (process.env.GDPM_BIN) {
    return process.env.GDPM_BIN;
  }
  const exeName = process.platform === "win32" ? "gdpm.exe" : "gdpm";
  const repoCandidate = resolve(__dirname, "../../build", exeName);
  if (existsSync(repoCandidate)) {
    return repoCandidate;
  }
  if (process.platform === "win32" && process.env.PATH) {
    const cwdLower = resolve(".").toLowerCase();
    for (const rawEntry of process.env.PATH.split(";")) {
      const entry = rawEntry.trim().replace(/^"|"$/g, "");
      if (!entry || resolve(entry).toLowerCase() === cwdLower) continue;
      const cand = resolve(entry, exeName);
      if (existsSync(cand)) return cand;
    }
  }
  return exeName;
}

function assertPositionalArg(val, name) {
  const s = String(val);
  if (s.includes("\0")) {
    throw new Error(`Invalid ${name}: NUL byte forbidden`);
  }
  if (s.startsWith("-")) {
    throw new Error(`Invalid ${name}: positional argument cannot start with '-'`);
  }
  return s;
}

function assertSafeArg(val, name) {
  const s = String(val);
  if (s.includes("\0")) {
    throw new Error(`Invalid ${name}: NUL byte forbidden`);
  }
  return s;
}

function stripFlagWithValue(args, flagName) {
  const out = [];
  for (let i = 0; i < args.length; i += 1) {
    const tok = String(args[i]);
    if (tok === flagName) {
      i += 1;
      continue;
    }
    if (tok.startsWith(`${flagName}=`)) {
      continue;
    }
    out.push(tok);
  }
  return out;
}

function insertCommonFlags(args, project) {
  for (const item of args) {
    if (String(item).includes("\0")) {
      throw new Error("NUL byte forbidden in CLI argument");
    }
  }
  assertSafeArg(project, "project");
  const sepIndex = args.indexOf("--");
  const head = sepIndex >= 0 ? args.slice(0, sepIndex) : args.slice();
  const tail = sepIndex >= 0 ? args.slice(sepIndex) : [];
  return [...head, "--project", project, "--json", ...tail];
}

export class GdpmClient {
  constructor(project = ".", binPath = defaultBin()) {
    this.project = resolve(project);
    this.binPath = binPath;
  }

  async run(args, options = {}) {
    const argv = insertCommonFlags(args, this.project);
    const execOptions = {
      maxBuffer: 32 * 1024 * 1024,
      ...(options.signal ? { signal: options.signal } : {}),
    };
    try {
      const { stdout } = await execFileAsync(this.binPath, argv, execOptions);
      return JSON.parse(stdout);
    } catch (err) {
      if (err && typeof err.stdout === "string" && err.stdout.trim().length > 0) {
        try {
          return JSON.parse(err.stdout);
        } catch {
        }
      }
      throw err;
    }
  }

  init(extra = [], options = {}) { return this.run(["init", ...extra], options); }
  validate(file, extra = [], options = {}) { return this.run(file ? ["validate", ...extra, "--", assertSafeArg(file, "file")] : ["validate", ...extra], options); }
  validateMany(files = [], extra = [], options = {}) { return this.run(["validate", ...extra, "--", ...files.map((f) => assertSafeArg(f, "file"))], options); }
  dlx(tool, extra = [], options = {}) { return this.run(["dlx", assertPositionalArg(tool, "tool"), ...extra], options); }
  execTool(tool, extra = [], options = {}) { return this.run(["exec", assertPositionalArg(tool, "tool"), ...extra], options); }
  plan(extra = [], options = {}) { return this.run(["plan", ...extra], options); }
  install(extra = [], options = {}) { return this.run(["install", ...extra], options); }
  ciInstall(extra = [], options = {}) { return this.run(["ci-install", ...extra], options); }
  update(extra = [], options = {}) { return this.run(["update", ...extra], options); }
  add(spec, extra = [], options = {}) { return this.run(["add", assertPositionalArg(spec, "spec"), ...extra], options); }
  remove(pkg, extra = [], options = {}) { return this.run(["remove", assertPositionalArg(pkg, "pkg"), ...extra], options); }
  override(pkg, version, extra = [], options = {}) {
    const safePkg = assertPositionalArg(pkg, "pkg");
    const args = version == null
      ? ["override", safePkg, ...extra]
      : ["override", safePkg, assertPositionalArg(version, "version"), ...extra];
    return this.run(args, options);
  }
  eject(pkg, extra = [], options = {}) { return this.run(["eject", assertPositionalArg(pkg, "pkg"), ...extra], options); }
  exportPrepare(extra = [], options = {}) { return this.run(["export-prepare", ...extra], options); }
  search(query = "", extra = [], options = {}) { return this.run(["search", assertPositionalArg(query, "query"), ...extra], options); }
  outdated(extra = [], options = {}) { return this.run(["outdated", ...extra], options); }
  storeStatus(storeDir, options = {}) { return this.run(storeDir ? ["store", "status", "--store-dir", assertSafeArg(storeDir, "storeDir")] : ["store", "status"], options); }
  storeVerify(storeDir, extra = [], options = {}) { return this.run([...(storeDir ? ["store", "verify", "--store-dir", assertSafeArg(storeDir, "storeDir")] : ["store", "verify"]), ...extra], options); }
  storePrune(storeDir, extra = [], options = {}) { return this.run([...(storeDir ? ["store", "prune", "--store-dir", assertSafeArg(storeDir, "storeDir")] : ["store", "prune"]), ...extra], options); }
  pack(extra = [], options = {}) { return this.run(["pack", ...extra], options); }
  schema(extra = [], options = {}) { return this.run(["schema", ...extra], options); }
  list(extra = [], options = {}) { return this.run(["list", ...extra], options); }
  inspect(extra = [], options = {}) { return this.run(["inspect", ...extra], options); }

  async planAndApply(options = {}) {
    const {
      allowToolScripts = false,
      allowEditorPlugins = false,
      allowGdextensions = false,
      allowExecutables = false,
      allowRequiresEditor = false,
      extra = [],
      signal,
    } = options;
    const cleanExtra = stripFlagWithValue(extra.filter((arg) => arg !== "--dry-run"), "--fields");
    const runOpts = signal ? { signal } : {};
    const planRes = await this.plan(cleanExtra, runOpts);
    if (!planRes.ok) {
      return planRes;
    }
    const planHash = planRes.data?.plan_hash;
    if (typeof planHash !== "string" || !planHash) {
      return {
        schema_version: 1,
        command: "plan_and_apply",
        gdpm_version: planRes.gdpm_version,
        ok: false,
        exit_code: 7,
        duration_ms: planRes.duration_ms || 0,
        data: null,
        warnings: planRes.warnings || [],
        error: {
          code: "ERR_LOCKFILE_DRIFT",
          message: "Plan response missing plan_hash.",
          context: {},
          remediation: [],
        },
      };
    }
    const riskSummary = planRes.data?.risk_summary || {};
    const blockedRisks = {};
    if (!allowToolScripts && (riskSummary.tool_scripts?.length || 0) > 0) {
      blockedRisks.tool_scripts = riskSummary.tool_scripts;
    }
    if (!allowEditorPlugins && (riskSummary.editor_plugins?.length || 0) > 0) {
      blockedRisks.editor_plugins = riskSummary.editor_plugins;
    }
    if (!allowGdextensions && (riskSummary.gdextensions?.length || 0) > 0) {
      blockedRisks.gdextensions = riskSummary.gdextensions;
    }
    if (!allowExecutables && (riskSummary.executable_paths?.length || 0) > 0) {
      blockedRisks.executable_paths = riskSummary.executable_paths;
    }
    if (!allowRequiresEditor && riskSummary.requires_editor) {
      blockedRisks.requires_editor = true;
    }
    if (Object.keys(blockedRisks).length > 0) {
      return {
        schema_version: 1,
        command: "plan_and_apply",
        gdpm_version: planRes.gdpm_version,
        ok: false,
        exit_code: 5,
        duration_ms: planRes.duration_ms || 0,
        data: null,
        warnings: planRes.warnings || [],
        error: {
          code: "ERR_USER_REJECTED",
          message: "Plan contains unapproved risk files; review risk_summary before applying.",
          context: {
            plan_hash: planRes.data?.plan_hash,
            blocked_risks: blockedRisks,
          },
          remediation: [
            {
              action: "review_risk_summary",
              description: "Inspect blocked_risks and explicitly allow the approved risk categories.",
              safe_auto: false,
            },
          ],
        },
      };
    }
    const recheckRes = await this.plan(cleanExtra, runOpts);
    if (!recheckRes.ok) {
      return recheckRes;
    }
    if (recheckRes.data?.plan_hash !== planRes.data?.plan_hash) {
      return {
        schema_version: 1,
        command: "plan_and_apply",
        gdpm_version: recheckRes.gdpm_version,
        ok: false,
        exit_code: 7,
        duration_ms: (planRes.duration_ms || 0) + (recheckRes.duration_ms || 0),
        data: null,
        warnings: recheckRes.warnings || [],
        error: {
          code: "ERR_LOCKFILE_DRIFT",
          message: "State drifted between plan and apply; re-run planAndApply.",
          context: {
            expected_plan_hash: planRes.data?.plan_hash,
            actual_plan_hash: recheckRes.data?.plan_hash,
          },
          remediation: [
            {
              action: "refresh_plan_or_lock",
              description: "Re-run plan before applying changes.",
              safe_auto: false,
            },
          ],
        },
      };
    }
    const installRes = await this.install([...cleanExtra, "--expected-plan-hash", planHash], runOpts);
    if (!installRes.ok) {
      return installRes;
    }
    return {
      schema_version: 1,
      command: "plan_and_apply",
      gdpm_version: installRes.gdpm_version,
      ok: true,
      exit_code: 0,
      duration_ms: (planRes.duration_ms || 0) + (installRes.duration_ms || 0),
      data: {
        plan_hash: planRes.data?.plan_hash,
        operations: planRes.data?.operations || [],
        install: installRes.data,
      },
      warnings: [...(planRes.warnings || []), ...(installRes.warnings || [])],
      error: null,
    };
  }
}
