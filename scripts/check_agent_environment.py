#!/usr/bin/env python3
import argparse
import json
import re
import stat
import sys
import tomllib
from pathlib import Path

EXECUTABLE_SCRIPTS = (
    "scripts/gdpm_mcp_launcher.py",
    "scripts/agent_guard_hook.py",
    "scripts/doctor_agents.py",
)

REQUIRED_FILES = (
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
    ".codex/config.toml",
    "GEMINI.md",
    ".gemini/settings.json",
    ".gemini/commands/verify.toml",
    ".gemini/commands/doctor.toml",
    ".gemini/commands/sync-docs.toml",
    ".omp/config.yml",
    ".omp/mcp.json",
    ".omp/rules/gdpm-guardrails.md",
    ".omp/agents/invariant-verifier.md",
    ".omp/agents/security-auditor.md",
    ".devcontainer/devcontainer.json",
)

LOCAL_OVERRIDE_IGNORE_PATTERNS = (
    ".claude/settings.local.json",
    ".gemini/settings.local.json",
    ".codex/*.local.toml",
    ".omp/*.local.yml",
    ".agents/*.local.json",
    "CLAUDE.local.md",
)

FORBIDDEN_CODEX_PROJECT_KEYS = (
    "openai_base_url",
    "api_key",
    "bearer_token",
)

ALLOWED_CODEX_SANDBOX_MODES = {"read-only", "workspace-write"}
ALLOWED_CODEX_APPROVAL_POLICIES = {"on-request", "never"}
PERSONAL_PATH_PATTERN = re.compile("/" + "Users/(?!dev/)[A-Za-z0-9._-]+")
SECRET_PATTERN = re.compile(
    "("
    + "|".join(
        [
            "ghp" + r"_[A-Za-z0-9]{16,}",
            "gho" + r"_[A-Za-z0-9]{16,}",
            "github" + r"_pat_[A-Za-z0-9_]{16,}",
            "sk" + r"-[A-Za-z0-9]{20,}",
            "AK" + r"IA[0-9A-Z]{16}",
        ]
    )
    + ")"
)
ALLOWED_DUMMY_TOKENS = re.compile(r"^(?:ghp_x+|ghp_dummy_token_for_test)$")


def parse_frontmatter(text: str) -> dict[str, object] | None:
    lines = text.splitlines()
    if not lines or lines[0].strip() != "---":
        return None
    end_idx = None
    for idx in range(1, len(lines)):
        if lines[idx].strip() == "---":
            end_idx = idx
            break
    if end_idx is None:
        return None
    data: dict[str, object] = {}
    current_key: str | None = None
    for raw_line in lines[1:end_idx]:
        if not raw_line.strip() or raw_line.lstrip().startswith("#"):
            continue
        if raw_line.startswith((" ", "\t", "-")):
            stripped = raw_line.strip()
            if stripped.startswith("- ") and current_key is not None:
                existing = data.get(current_key)
                if isinstance(existing, list):
                    existing.append(stripped[2:].strip().strip("\"'"))
            continue
        if ":" in raw_line:
            key, val = raw_line.split(":", 1)
            key = key.strip()
            val = val.strip()
            if not val:
                data[key] = []
                current_key = key
            else:
                data[key] = val.strip("\"'")
                current_key = key
    return data


def audit_mcp_server_entry(source: str, entry: object) -> list[str]:
    violations: list[str] = []
    if not isinstance(entry, dict):
        return [f"{source}: MCP server entry 'gdpm' must be an object"]
    command = entry.get("command")
    args = entry.get("args")
    if command != "python3":
        violations.append(f"{source}: MCP server 'gdpm' must use command 'python3' (got {command!r})")
    if not isinstance(args, list) or "scripts/gdpm_mcp_launcher.py" not in args:
        violations.append(f"{source}: MCP server 'gdpm' must invoke scripts/gdpm_mcp_launcher.py")
    if not isinstance(args, list) or "--read-only" not in args:
        violations.append(f"{source}: MCP server 'gdpm' must default to '--read-only'")
    return violations


def audit_codex_config(config_path: Path, repo_root: Path) -> list[str]:
    violations: list[str] = []
    rel = str(config_path.relative_to(repo_root)) if config_path.is_relative_to(repo_root) else config_path.name
    try:
        parsed = tomllib.loads(config_path.read_text(encoding="utf-8"))
    except tomllib.TOMLDecodeError as error:
        return [f"{rel}: invalid TOML ({error})"]

    for key in FORBIDDEN_CODEX_PROJECT_KEYS:
        if key in parsed:
            violations.append(f"{rel}: forbidden project-scoped key '{key}'")

    sandbox_mode = parsed.get("sandbox_mode")
    if sandbox_mode not in ALLOWED_CODEX_SANDBOX_MODES:
        violations.append(f"{rel}: invalid sandbox_mode {sandbox_mode!r}")

    approval_policy = parsed.get("approval_policy")
    if approval_policy not in ALLOWED_CODEX_APPROVAL_POLICIES:
        violations.append(f"{rel}: invalid approval_policy {approval_policy!r}")

    mcp_servers = parsed.get("mcp_servers")
    if not isinstance(mcp_servers, dict) or "gdpm" not in mcp_servers:
        violations.append(f"{rel}: missing [mcp_servers.gdpm] entry")
    else:
        violations.extend(audit_mcp_server_entry(rel, mcp_servers["gdpm"]))
    return violations


def extract_script_ref(command_string: str) -> str | None:
    parts = command_string.split()
    for part in parts:
        if part.endswith(".py"):
            return part
    return None


def scan_privacy(rel_path: str, text: str) -> list[str]:
    violations: list[str] = []
    for line_no, line in enumerate(text.splitlines(), 1):
        path_match = PERSONAL_PATH_PATTERN.search(line)
        if path_match:
            violations.append(f"{rel_path}:{line_no}: personal path leaked ({path_match.group(0)})")
        secret_match = SECRET_PATTERN.search(line)
        if secret_match and not ALLOWED_DUMMY_TOKENS.fullmatch(secret_match.group(1)):
            violations.append(f"{rel_path}:{line_no}: potential credential token detected")
    return violations


def load_json_checked(file_path: Path, repo_root: Path, violations: list[str]) -> dict[str, object] | None:
    rel = str(file_path.relative_to(repo_root))
    try:
        parsed = json.loads(file_path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as error:
        violations.append(f"{rel}: invalid JSON ({error})")
        return None
    if not isinstance(parsed, dict):
        violations.append(f"{rel}: root JSON value must be an object")
        return None
    return parsed


def audit_repository(repo_root: Path) -> list[str]:
    repo_root = repo_root.resolve()
    violations: list[str] = []

    for rel_path in REQUIRED_FILES:
        if not (repo_root / rel_path).is_file():
            violations.append(f"missing required agent environment file: {rel_path}")

    for script_rel in EXECUTABLE_SCRIPTS:
        script_path = repo_root / script_rel
        if not script_path.is_file():
            violations.append(f"missing shared agent script: {script_rel}")
        elif not (script_path.stat().st_mode & stat.S_IXUSR):
            violations.append(f"shared agent script is not executable: {script_rel}")

    for rel_path in REQUIRED_FILES:
        full_path = repo_root / rel_path
        if full_path.is_file():
            violations.extend(scan_privacy(rel_path, full_path.read_text(encoding="utf-8")))

    skills_cfg_path = repo_root / ".agents/skills.json"
    if skills_cfg_path.is_file():
        skills_cfg = load_json_checked(skills_cfg_path, repo_root, violations)
        if skills_cfg is not None:
            entries = skills_cfg.get("entries", [])
            skill_found = False
            if isinstance(entries, list):
                for entry in entries:
                    if isinstance(entry, dict) and isinstance(entry.get("path"), str):
                        if (repo_root / entry["path"] / "gdpm" / "SKILL.md").is_file():
                            skill_found = True
            if not skill_found:
                violations.append(".agents/skills.json: entries do not resolve to gdpm/SKILL.md")

    plugins_cfg_path = repo_root / ".agents/plugins.json"
    if plugins_cfg_path.is_file():
        plugins_cfg = load_json_checked(plugins_cfg_path, repo_root, violations)
        if plugins_cfg is not None:
            entries = plugins_cfg.get("entries", [])
            plugin_found = False
            if isinstance(entries, list):
                for entry in entries:
                    if isinstance(entry, dict) and isinstance(entry.get("path"), str):
                        if (repo_root / entry["path"] / "gdpm-dev" / "plugin.json").is_file():
                            plugin_found = True
            if not plugin_found:
                violations.append(".agents/plugins.json: entries do not resolve to gdpm-dev/plugin.json")

    for hook_rel in (".agents/hooks.json", ".agents/plugins/gdpm-dev/hooks.json"):
        hook_path = repo_root / hook_rel
        if hook_path.is_file():
            hook_cfg = load_json_checked(hook_path, repo_root, violations)
            if hook_cfg is not None:
                for hook_name, spec in hook_cfg.items():
                    if not isinstance(spec, dict):
                        continue
                    for event_group in spec.get("PreToolUse", []):
                        if not isinstance(event_group, dict):
                            continue
                        for handler in event_group.get("hooks", []):
                            if isinstance(handler, dict) and isinstance(handler.get("command"), str):
                                script_ref = extract_script_ref(handler["command"])
                                if not script_ref or not (hook_path.parent / script_ref).resolve().is_file():
                                    violations.append(
                                        f"{hook_rel}: hook '{hook_name}' references missing script '{script_ref}'"
                                    )

    mcp_json_files = (
        ".agents/plugins/gdpm-dev/mcp_config.json",
        ".mcp.json",
        ".gemini/settings.json",
        ".omp/mcp.json",
    )
    for mcp_rel in mcp_json_files:
        mcp_path = repo_root / mcp_rel
        if mcp_path.is_file():
            data = load_json_checked(mcp_path, repo_root, violations)
            if data is not None:
                servers = data.get("mcpServers")
                if not isinstance(servers, dict) or "gdpm" not in servers:
                    violations.append(f"{mcp_rel}: missing mcpServers.gdpm entry")
                else:
                    violations.extend(audit_mcp_server_entry(mcp_rel, servers["gdpm"]))

    plugin_manifest_path = repo_root / ".agents/plugins/gdpm-dev/plugin.json"
    if plugin_manifest_path.is_file():
        plugin_data = load_json_checked(plugin_manifest_path, repo_root, violations)
        if plugin_data is not None and not plugin_data.get("name"):
            violations.append(".agents/plugins/gdpm-dev/plugin.json: missing name field")

    claude_settings_path = repo_root / ".claude/settings.json"
    if claude_settings_path.is_file():
        claude_cfg = load_json_checked(claude_settings_path, repo_root, violations)
        if claude_cfg is not None:
            hooks = claude_cfg.get("hooks", {})
            pre_tool_use = hooks.get("PreToolUse", []) if isinstance(hooks, dict) else []
            hook_checked = False
            for group in pre_tool_use:
                if not isinstance(group, dict):
                    continue
                for handler in group.get("hooks", []):
                    if isinstance(handler, dict) and isinstance(handler.get("command"), str):
                        script_ref = extract_script_ref(handler["command"])
                        hook_checked = True
                        if not script_ref or not (repo_root / script_ref).resolve().is_file():
                            violations.append(
                                f".claude/settings.json: hook references missing script '{script_ref}'"
                            )
            if not hook_checked:
                violations.append(".claude/settings.json: missing PreToolUse command hook")

    codex_path = repo_root / ".codex/config.toml"
    if codex_path.is_file():
        violations.extend(audit_codex_config(codex_path, repo_root))

    gemini_commands_dir = repo_root / ".gemini/commands"
    if gemini_commands_dir.is_dir():
        for toml_path in sorted(gemini_commands_dir.glob("*.toml")):
            rel = str(toml_path.relative_to(repo_root))
            try:
                parsed = tomllib.loads(toml_path.read_text(encoding="utf-8"))
            except tomllib.TOMLDecodeError as error:
                violations.append(f"{rel}: invalid TOML ({error})")
                continue
            if not isinstance(parsed.get("description"), str) or not parsed["description"].strip():
                violations.append(f"{rel}: missing non-empty 'description'")
            if not isinstance(parsed.get("prompt"), str) or not parsed["prompt"].strip():
                violations.append(f"{rel}: missing non-empty 'prompt'")

    omp_cfg_path = repo_root / ".omp/config.yml"
    if omp_cfg_path.is_file():
        omp_text = omp_cfg_path.read_text(encoding="utf-8")
        if not omp_text.strip() or ":" not in omp_text:
            violations.append(".omp/config.yml: expected non-empty YAML mapping")
        else:
            try:
                import yaml

                parsed_yaml = yaml.safe_load(omp_text)
                if not isinstance(parsed_yaml, dict):
                    violations.append(".omp/config.yml: root YAML value must be a mapping")
            except ImportError:
                pass
            except Exception as error:
                violations.append(f".omp/config.yml: invalid YAML ({error})")

    claude_rules_dir = repo_root / ".claude/rules"
    if claude_rules_dir.is_dir():
        for rule_path in sorted(claude_rules_dir.glob("*.md")):
            fm = parse_frontmatter(rule_path.read_text(encoding="utf-8"))
            if not fm or not fm.get("paths"):
                violations.append(f"{rule_path.relative_to(repo_root)}: missing 'paths' frontmatter")

    claude_agents_dir = repo_root / ".claude/agents"
    if claude_agents_dir.is_dir():
        for agent_path in sorted(claude_agents_dir.glob("*.md")):
            fm = parse_frontmatter(agent_path.read_text(encoding="utf-8"))
            for field in ("name", "description", "tools"):
                if not fm or not fm.get(field):
                    violations.append(f"{agent_path.relative_to(repo_root)}: missing '{field}' frontmatter")

    omp_agents_dir = repo_root / ".omp/agents"
    if omp_agents_dir.is_dir():
        for agent_path in sorted(omp_agents_dir.glob("*.md")):
            fm = parse_frontmatter(agent_path.read_text(encoding="utf-8"))
            for field in ("tools", "thinkingLevel"):
                if not fm or not fm.get(field):
                    violations.append(f"{agent_path.relative_to(repo_root)}: missing '{field}' frontmatter")

    devcontainer_path = repo_root / ".devcontainer/devcontainer.json"
    if devcontainer_path.is_file():
        dc_data = load_json_checked(devcontainer_path, repo_root, violations)
        if dc_data is not None:
            remote_user = dc_data.get("remoteUser")
            if not isinstance(remote_user, str) or not remote_user.strip() or remote_user == "root":
                violations.append(".devcontainer/devcontainer.json: remoteUser must be non-root")
            post_create = dc_data.get("postCreateCommand")
            if not isinstance(post_create, str) or not post_create.strip():
                violations.append(".devcontainer/devcontainer.json: missing postCreateCommand")

    gitignore_path = repo_root / ".gitignore"
    if gitignore_path.is_file():
        gitignore_lines = {
            line.strip()
            for line in gitignore_path.read_text(encoding="utf-8").splitlines()
            if line.strip() and not line.lstrip().startswith("#")
        }
        for pattern in LOCAL_OVERRIDE_IGNORE_PATTERNS:
            if pattern not in gitignore_lines:
                violations.append(f".gitignore: missing local agent override ignore '{pattern}'")

    return violations


def parse_arguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Audit multi-agent environment configurations for gdpm.")
    parser.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[1], help="Repository root.")
    return parser.parse_args()


def main() -> int:
    arguments = parse_arguments()
    repo_root = arguments.repo.resolve()
    violations = audit_repository(repo_root)
    if violations:
        for violation in violations:
            print(f"[agent-env] ERROR: {violation}", file=sys.stderr)
        return 1
    print(f"[PASS] Multi-agent environment audit passed for {repo_root} (6 harnesses)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
