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

  init() { return this.run(["init"]); }
  validate(file) { return this.run(file ? ["validate", file] : ["validate"]); }
  install(extra = []) { return this.run(["install", ...extra]); }
  ciInstall(extra = []) { return this.run(["ci-install", ...extra]); }
  storeStatus(storeDir) { return this.run(storeDir ? ["store", "status", "--store-dir", storeDir] : ["store", "status"]); }
  list() { return this.run(["list"]); }
}
