import { execFileSync } from "node:child_process";
import { existsSync } from "node:fs";
import { join } from "node:path";
import type { ExtensionAPI } from "@oh-my-pi/pi-coding-agent";
import { isToolCallEventType } from "@oh-my-pi/pi-coding-agent";

interface GuardHookResponse {
  block?: boolean;
  reason?: string;
}

export default function (pi: ExtensionAPI) {
  pi.on("tool_call", async (event, context) => {
    if (!isToolCallEventType("bash", event)) {
      return;
    }
    const workingDirectory = context.cwd || process.cwd();
    const hookScriptPath = join(workingDirectory, "scripts", "agent_guard_hook.py");
    if (!existsSync(hookScriptPath)) {
      return;
    }
    try {
      const stdout = execFileSync("python3", [hookScriptPath, "--harness", "omp"], {
        input: JSON.stringify({ command: event.input.command }),
        encoding: "utf8",
        timeout: 5000,
      });
      const decision = JSON.parse(stdout.trim() || "{}") as GuardHookResponse;
      if (decision.block === true) {
        return {
          block: true,
          reason: decision.reason ?? "Blocked by gdpm safety guard.",
        };
      }
    } catch {
      return;
    }
  });
}
