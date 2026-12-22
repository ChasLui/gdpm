import { execFile } from "node:child_process";
import { promisify } from "node:util";
import { resolve, dirname } from "node:path";
import { fileURLToPath } from "node:url";

const execFileAsync = promisify(execFile);
const __dirname = dirname(fileURLToPath(import.meta.url));

function defaultBin() {
  return process.env.GDPM_BIN || resolve(__dirname, "../../build/gdpm");
}

export class GdpmClient {
  constructor(project = ".", binPath = defaultBin()) {
    this.project = resolve(project);
    this.binPath = binPath;
  }

  async run(args) {
    try {
      const { stdout } = await execFileAsync(this.binPath, [...args, "--project", this.project, "--json"]);
      return JSON.parse(stdout);
    } catch (err) {
      if (err && err.stdout) {
        return JSON.parse(err.stdout);
      }
      throw err;
    }
  }

  init(extra = []) { return this.run(["init", ...extra]); }
  validate(file, extra = []) { return this.run(file ? ["validate", file, ...extra] : ["validate", ...extra]); }
  validateMany(files = [], extra = []) { return this.run(["validate", ...files, ...extra]); }
  dlx(tool, extra = []) { return this.run(["dlx", tool, ...extra]); }
  execTool(tool, extra = []) { return this.run(["exec", tool, ...extra]); }
  plan(extra = []) { return this.run(["install", "--dry-run", ...extra]); }
  install(extra = []) { return this.run(["install", ...extra]); }
  ciInstall(extra = []) { return this.run(["ci-install", ...extra]); }
  update(extra = []) { return this.run(["update", ...extra]); }
  add(spec, extra = []) { return this.run(["add", spec, ...extra]); }
  remove(pkg, extra = []) { return this.run(["remove", pkg, ...extra]); }
  override(pkg, version, extra = []) { return this.run(["override", pkg, version, ...extra]); }
  eject(pkg, extra = []) { return this.run(["eject", pkg, ...extra]); }
  exportPrepare(extra = []) { return this.run(["export-prepare", ...extra]); }
  search(query = "", extra = []) { return this.run(["search", query, ...extra]); }
  outdated(extra = []) { return this.run(["outdated", ...extra]); }
  storeStatus(storeDir) { return this.run(storeDir ? ["store", "status", "--store-dir", storeDir] : ["store", "status"]); }
  storeVerify(storeDir, extra = []) { return this.run([...(storeDir ? ["store", "verify", "--store-dir", storeDir] : ["store", "verify"]), ...extra]); }
  storePrune(storeDir, extra = []) { return this.run([...(storeDir ? ["store", "prune", "--store-dir", storeDir] : ["store", "prune"]), ...extra]); }
  pack(extra = []) { return this.run(["pack", ...extra]); }
  schema(extra = []) { return this.run(["schema", ...extra]); }
  list(extra = []) { return this.run(["list", ...extra]); }
  inspect(extra = []) { return this.run(["list", ...extra]); }

  async planAndApply(options = {}) {
    const {
      allowToolScripts = false,
      allowEditorPlugins = false,
      allowGdextensions = false,
      allowExecutables = false,
      extra = [],
    } = options;
    const planRes = await this.plan(extra);
    if (!planRes.ok) {
      return planRes;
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
              description: "Inspect blockedRisks and explicitly allow the approved risk categories.",
              safe_auto: false,
            },
          ],
        },
      };
    }
    const installRes = await this.install(extra);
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
