#!/usr/bin/env python3
from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
from pathlib import Path

try:
    import tomllib
except ImportError:
    tomllib = None

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))
import _audit_common  # noqa: E402
import gdpm_mcp_launcher  # noqa: E402

BUILD_TOOLS = ("python3", "git", "cmake", "ninja", "godot", "markdownlint-cli2", "mermaid-lint", "docker")
AGENT_CLIS = ("agy", "claude", "codex", "gemini", "omp", "pi", "dsh")

HARNESS_SPECS = {
    "agy": (
        ".agents/skills.json",
        ".agents/plugins.json",
        ".agents/hooks.json",
        ".agents/rules/core-cpp.md",
        ".agents/rules/docs-and-schemas.md",
        ".agents/rules/security-gates.md",
        ".agents/plugins/gdpm-dev/plugin.json",
        ".agents/plugins/gdpm-dev/mcp_config.json",
        ".agents/plugins/gdpm-dev/hooks.json",
        ".agents/plugins/gdpm-dev/rules/AGENTS.md",
    ),
    "claude": (
        "CLAUDE.md",
        ".mcp.json",
        ".claude/settings.json",
        ".claude/rules/core-cpp.md",
        ".claude/rules/schemas-and-docs.md",
        ".claude/rules/ci-and-github.md",
        ".claude/agents/invariant-auditor.md",
        ".claude/agents/security-reviewer.md",
        ".claude/commands/verify.md",
        ".claude/commands/audit-security.md",
        ".claude/commands/sync-docs.md",
    ),
    "codex": (
        ".codex/config.toml",
        ".codex/hooks.json",
        ".codex/agents/invariant-auditor.toml",
        ".codex/agents/security-reviewer.toml",
    ),
    "gemini": (
        "GEMINI.md",
        ".gemini/settings.json",
        ".gemini/agents/invariant-auditor.md",
        ".gemini/agents/security-reviewer.md",
        ".gemini/commands/verify.toml",
        ".gemini/commands/doctor.toml",
        ".gemini/commands/sync-docs.toml",
    ),
    "omp": (
        ".omp/config.yml",
        ".omp/mcp.json",
        ".omp/rules/gdpm-guardrails.md",
        ".omp/agents/invariant-verifier.md",
        ".omp/agents/security-auditor.md",
        ".omp/extensions/gdpm-guard.ts",
    ),
    "pi": (
        ".pi/settings.json",
        ".pi/mcp.json",
        ".pi/APPEND_SYSTEM.md",
        ".pi/prompts/verify.md",
        ".pi/prompts/audit-security.md",
        ".pi/prompts/sync-docs.md",
        ".pi/prompts/doctor.md",
        ".pi/extensions/gdpm-guard.ts",
    ),
    "dsh": (
        ".dsh/gdpm.cordis.yml",
        ".dsh/gdpm-audit.cordis.yml",
    ),
    "devcontainer": (
        ".devcontainer/devcontainer.json",
    ),
}


def check_git_hooks_configured(repo_root: Path) -> bool:
    try:
        proc = subprocess.run(
            ["git", "config", "--local", "--get", "core.hooksPath"],
            cwd=repo_root,
            capture_output=True,
            text=True,
            timeout=10,
        )
    except (FileNotFoundError, subprocess.TimeoutExpired):
        return False
    return proc.returncode == 0 and proc.stdout.strip() == ".githooks"


def inspect_harnesses(repo_root: Path) -> dict[str, dict[str, object]]:
    results: dict[str, dict[str, object]] = {}
    for harness_name, required_files in HARNESS_SPECS.items():
        missing: list[str] = []
        invalid: list[str] = []
        for rel in required_files:
            full_path = repo_root / rel
            if not full_path.is_file():
                missing.append(rel)
                continue
            if full_path.suffix == ".json":
                try:
                    json.loads(full_path.read_text(encoding="utf-8"))
                except (OSError, json.JSONDecodeError) as error:
                    invalid.append(f"{rel}: {error}")
            elif full_path.suffix == ".toml" and tomllib is not None:
                try:
                    tomllib.loads(full_path.read_text(encoding="utf-8"))
                except (OSError, tomllib.TOMLDecodeError) as error:
                    invalid.append(f"{rel}: {error}")
        results[harness_name] = {
            "ok": len(missing) == 0 and len(invalid) == 0,
            "file_count": len(required_files) - len(missing),
            "missing": missing,
            "invalid": invalid,
        }
    return results


def build_report(repo_root: Path, portable: bool) -> dict[str, object]:
    harnesses = inspect_harnesses(repo_root)
    gdpm_binary = gdpm_mcp_launcher.find_gdpm_binary(repo_root)
    tools_status = {tool: shutil.which(tool) is not None for tool in BUILD_TOOLS}
    agent_cli_status = {cli: shutil.which(cli) is not None for cli in AGENT_CLIS}
    git_hooks_ok = check_git_hooks_configured(repo_root)
    all_harnesses_ok = all(bool(entry["ok"]) for entry in harnesses.values())
    if portable:
        if gdpm_binary:
            build_root = (repo_root / "build").resolve()
            if gdpm_binary.resolve().is_relative_to(build_root):
                binary_label = f"build/{gdpm_binary.name}"
            else:
                binary_label = gdpm_binary.name
        else:
            binary_label = None
        repo_label = "."
    else:
        binary_label = str(gdpm_binary) if gdpm_binary else None
        repo_label = str(repo_root)
    return {
        "ok": all_harnesses_ok,
        "repo": repo_label,
        "gdpm_binary": binary_label,
        "git_hooks_configured": git_hooks_ok,
        "tools": tools_status,
        "agent_clis": agent_cli_status,
        "harnesses": harnesses,
    }


def parse_arguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Inspect multi-agent environment readiness for gdpm.")
    parser.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[1], help="Repository root.")
    parser.add_argument("--json", action="store_true", help="Emit JSON report.")
    parser.add_argument("--portable", action="store_true", help="Redact host-specific absolute paths.")
    return parser.parse_args()


def main() -> int:
    _audit_common.configure_utf8_stdio()
    arguments = parse_arguments()
    repo_root = arguments.repo.resolve()
    report = build_report(repo_root, portable=arguments.portable)
    if arguments.json:
        print(json.dumps(report, indent=2))
    else:
        status_label = "PASS" if report["ok"] else "FAIL"
        print(f"[{status_label}] gdpm Multi-Agent Environment Doctor ({report['repo']})")
        print(f"  gdpm binary: {report['gdpm_binary'] or 'missing'}")
        print(f"  git hooks configured: {report['git_hooks_configured']}")
        print("  harnesses:")
        for name, entry in report["harnesses"].items():
            mark = "OK" if entry["ok"] else "MISSING"
            print(f"    - {name}: {mark} ({entry['file_count']} files)")
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
