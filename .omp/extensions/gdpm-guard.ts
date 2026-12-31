import { execFile } from "node:child_process";
import { existsSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import type { ExtensionAPI } from "@oh-my-pi/pi-coding-agent";
import { isToolCallEventType } from "@oh-my-pi/pi-coding-agent";

interface GuardHookResponse {
  block?: boolean;
  reason?: string;
}

function resolveHookScript(cwd: string): string {
  const fromExt = resolve(dirname(fileURLToPath(import.meta.url)), "..", "..", "scripts", "agent_guard_hook.py");
  if (existsSync(fromExt)) {
    return fromExt;
  }
  return join(cwd, "scripts", "agent_guard_hook.py");
}

function runGuardHook(hookPath: string, command: string): Promise<string> {
  const pythonBin = process.platform === "win32" ? "python" : "python3";
  return new Promise((resolvePromise, rejectPromise) => {
    const child = execFile(pythonBin, [hookPath, "--harness", "omp"], { encoding: "utf8", timeout: 5000 }, (err, stdout) => {
      if (err) rejectPromise(err);
      else resolvePromise(stdout);
    });
    if (child.stdin) {
      child.stdin.on("error", () => {});
      child.stdin.end(JSON.stringify({ command }));
    }
  });
}

export default function (pi: ExtensionAPI) {
  pi.on("tool_call", async (event, context) => {
    if (!isToolCallEventType("bash", event)) {
      return;
    }
    const workingDirectory = context.cwd || process.cwd();
    const hookScriptPath = resolveHookScript(workingDirectory);
    if (!existsSync(hookScriptPath)) {
      return {
        block: true,
        reason: "Blocked by gdpm safety guard (missing scripts/agent_guard_hook.py).",
      };
    }
    try {
      const stdout = await runGuardHook(hookScriptPath, event.input.command);
      const decision = JSON.parse(stdout.trim() || "{}") as GuardHookResponse;
      if (decision.block === true) {
        return {
          block: true,
          reason: decision.reason ?? "Blocked by gdpm safety guard.",
        };
      }
    } catch (error) {
      const detail = error instanceof Error ? error.message : String(error);
      return {
        block: true,
        reason: `Blocked by gdpm safety guard (hook error: ${detail}).`,
      };
    }
  });
}
