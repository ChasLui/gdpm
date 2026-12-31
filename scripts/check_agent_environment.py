#!/usr/bin/env python3
import argparse
import ast
import json
import os
import re
import shlex
import stat
import subprocess
import sys
import tomllib
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))
import _audit_common  # noqa: E402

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
    ".codex/hooks.json",
    ".codex/agents/invariant-auditor.toml",
    ".codex/agents/security-reviewer.toml",
    "GEMINI.md",
    ".gemini/settings.json",
    ".gemini/agents/invariant-auditor.md",
    ".gemini/agents/security-reviewer.md",
    ".gemini/commands/verify.toml",
    ".gemini/commands/doctor.toml",
    ".gemini/commands/sync-docs.toml",
    ".omp/config.yml",
    ".omp/mcp.json",
    ".omp/rules/gdpm-guardrails.md",
    ".omp/agents/invariant-verifier.md",
    ".omp/agents/security-auditor.md",
    ".omp/extensions/gdpm-guard.ts",
    ".pi/settings.json",
    ".pi/mcp.json",
    ".pi/APPEND_SYSTEM.md",
    ".pi/prompts/verify.md",
    ".pi/prompts/audit-security.md",
    ".pi/prompts/sync-docs.md",
    ".pi/prompts/doctor.md",
    ".pi/extensions/gdpm-guard.ts",
    ".dsh/gdpm.cordis.yml",
    ".dsh/gdpm-audit.cordis.yml",
    ".devcontainer/devcontainer.json",
)

LOCAL_OVERRIDE_IGNORE_PATTERNS = (
    ".claude/settings.local.json",
    ".gemini/settings.local.json",
    ".codex/*.local.toml",
    ".omp/*.local.yml",
    ".agents/*.local.json",
    ".pi/settings.local.json",
    ".pi/mcp.local.json",
    ".dsh/*.local.yml",
    "CLAUDE.local.md",
)

FORBIDDEN_CODEX_PROJECT_KEYS = (
    "openai_base_url",
    "api_key",
    "bearer_token",
)

FORBIDDEN_PI_PROJECT_KEYS = (
    "defaultProjectTrust",
    "httpProxy",
    "selfUpdateCommand",
    "cacheWarming",
)

ALLOWED_CODEX_SANDBOX_MODES = {"read-only", "workspace-write"}
ALLOWED_CODEX_APPROVAL_POLICIES = {"on-request", "never"}
ALLOWED_PI_EXPOSURES = {"codemode", "deferred", "direct", "hidden"}
HARNESS_SCAN_DIRS = (".agents", ".claude", ".codex", ".gemini", ".omp", ".pi", ".dsh", ".devcontainer")
PASEO_ALLOWED_ACTIONS = {"py", "test-wasm", "lint", "docs-sync", "i18n-check", "pages-preview"}
DOC_I18N_PARITY_FILES = (
    ".agents/rules/docs-and-schemas.md",
    ".claude/rules/schemas-and-docs.md",
    ".claude/commands/sync-docs.md",
    ".gemini/commands/sync-docs.toml",
    ".pi/prompts/sync-docs.md",
)


def audit_doc_i18n_harness_parity(repo_root: Path) -> list[str]:
    violations: list[str] = []
    for rel in DOC_I18N_PARITY_FILES:
        path = repo_root / rel
        if path.is_file():
            content = path.read_text(encoding="utf-8")
            if "sync_i18n_docs.py" not in content:
                violations.append(f"{rel}: missing bilingual SSOT gate reference 'sync_i18n_docs.py'")
    return violations


def audit_paseo_config(repo_root: Path) -> list[str]:
    violations: list[str] = []
    paseo_path = repo_root / "paseo.json"
    if not paseo_path.is_file():
        return violations
    raw_text = paseo_path.read_text(encoding="utf-8")
    violations.extend(_audit_common.scan_text_privacy(raw_text, "paseo.json", allow_dummy_tokens=True))
    try:
        parsed = json.loads(raw_text)
    except json.JSONDecodeError as error:
        return [*violations, f"paseo.json: invalid JSON ({error})"]
    if not isinstance(parsed, dict):
        return [*violations, "paseo.json: root JSON value must be an object"]

    runner_path = repo_root / "scripts/paseo_run.py"
    if not runner_path.is_file():
        violations.append("paseo.json: missing scripts/paseo_run.py")
    else:
        try:
            ast.parse(runner_path.read_text(encoding="utf-8"), filename=str(runner_path))
        except SyntaxError as error:
            violations.append(f"scripts/paseo_run.py: invalid Python syntax ({error})")

    commands: list[tuple[str, str]] = []
    worktree_cfg = parsed.get("worktree")
    if isinstance(worktree_cfg, dict) and isinstance(worktree_cfg.get("setup"), list):
        for idx, item in enumerate(worktree_cfg["setup"]):
            if isinstance(item, str):
                commands.append((f"worktree.setup[{idx}]", item))
    scripts_cfg = parsed.get("scripts")
    if isinstance(scripts_cfg, dict):
        for name, cfg in scripts_cfg.items():
            if isinstance(cfg, dict) and isinstance(cfg.get("command"), str):
                commands.append((f"scripts.{name}.command", cfg["command"]))

    for label, cmd in commands:
        try:
            tokens = shlex.split(cmd)
        except ValueError as error:
            violations.append(f"paseo.json:{label}: invalid shell command ({error})")
            continue
        for idx, tok in enumerate(tokens):
            if tok.endswith("scripts/paseo_run.py"):
                if idx + 1 >= len(tokens):
                    violations.append(f"paseo.json:{label}: missing action after scripts/paseo_run.py")
                    break
                action = tokens[idx + 1]
                if action not in PASEO_ALLOWED_ACTIONS:
                    violations.append(f"paseo.json:{label}: unknown paseo_run action '{action}'")
                    break
                if action == "py":
                    if idx + 2 >= len(tokens):
                        violations.append(f"paseo.json:{label}: missing script path after 'paseo_run.py py'")
                    else:
                        script_rel = tokens[idx + 2]
                        if not (repo_root / script_rel).is_file():
                            violations.append(f"paseo.json:{label}: missing target script '{script_rel}'")
                break
    return violations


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
            if not val or val == "[]":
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
    if not isinstance(args, list) or not args or args[0] != "scripts/gdpm_mcp_launcher.py":
        violations.append(f"{source}: MCP server 'gdpm' must invoke scripts/gdpm_mcp_launcher.py")
    if not isinstance(args, list) or "--read-only" not in args:
        violations.append(f"{source}: MCP server 'gdpm' must default to '--read-only'")
    if isinstance(args, list) and "--read-write" in args:
        violations.append(f"{source}: MCP server 'gdpm' must not enable '--read-write'")
    env_cfg = entry.get("env")
    if isinstance(env_cfg, dict):
        mcp_mode = str(env_cfg.get("GDPM_MCP_MODE", "")).strip().lower()
        if mcp_mode in ("read-write", "readwrite", "rw", "write"):
            violations.append(f"{source}: MCP server 'gdpm' must not set GDPM_MCP_MODE={mcp_mode!r}")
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
    for table_name in ("profiles", "model_providers"):
        table_val = parsed.get(table_name)
        if isinstance(table_val, dict):
            for section_name, section_cfg in table_val.items():
                if isinstance(section_cfg, dict):
                    for key in FORBIDDEN_CODEX_PROJECT_KEYS:
                        if key in section_cfg:
                            violations.append(
                                f"{rel}: forbidden project-scoped key '{key}' in [{table_name}.{section_name}]"
                            )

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


def audit_pi_settings(settings_path: Path, repo_root: Path) -> list[str]:
    violations: list[str] = []
    rel = str(settings_path.relative_to(repo_root)) if settings_path.is_relative_to(repo_root) else settings_path.name
    try:
        parsed = json.loads(settings_path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as error:
        return [f"{rel}: invalid JSON ({error})"]
    if not isinstance(parsed, dict):
        return [f"{rel}: root JSON value must be an object"]

    for key in FORBIDDEN_PI_PROJECT_KEYS:
        if key in parsed:
            violations.append(f"{rel}: forbidden global-only key '{key}'")

    skills_entries = parsed.get("skills")
    if not isinstance(skills_entries, list) or not skills_entries:
        violations.append(f"{rel}: 'skills' must be a non-empty list")
    else:
        skill_found = False
        for entry in skills_entries:
            if isinstance(entry, str):
                candidate = (settings_path.parent / entry / "gdpm" / "SKILL.md").resolve()
                if candidate.is_file():
                    skill_found = True
        if not skill_found:
            violations.append(f"{rel}: 'skills' entries do not resolve to gdpm/SKILL.md")
    return violations


def audit_pi_mcp(mcp_path: Path, repo_root: Path) -> list[str]:
    violations: list[str] = []
    rel = str(mcp_path.relative_to(repo_root)) if mcp_path.is_relative_to(repo_root) else mcp_path.name
    try:
        parsed = json.loads(mcp_path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as error:
        return [f"{rel}: invalid JSON ({error})"]
    if not isinstance(parsed, dict):
        return [f"{rel}: root JSON value must be an object"]

    servers = parsed.get("mcpServers")
    if not isinstance(servers, dict) or "gdpm" not in servers:
        violations.append(f"{rel}: missing mcpServers.gdpm entry")
        return violations

    gdpm_entry = servers["gdpm"]
    violations.extend(audit_mcp_server_entry(rel, gdpm_entry))
    if isinstance(gdpm_entry, dict):
        if gdpm_entry.get("type") != "stdio":
            violations.append(f"{rel}: mcpServers.gdpm.type must be 'stdio'")
        exposure = gdpm_entry.get("exposure")
        if exposure is not None and exposure not in ALLOWED_PI_EXPOSURES:
            violations.append(f"{rel}: invalid mcpServers.gdpm.exposure {exposure!r}")
    return violations


def audit_dsh_overlay(
    overlay_path: Path,
    repo_root: Path,
    require_read_only_preset: bool = False,
) -> list[str]:
    violations: list[str] = []
    rel = str(overlay_path.relative_to(repo_root)) if overlay_path.is_relative_to(repo_root) else overlay_path.name
    raw_text = overlay_path.read_text(encoding="utf-8")
    if not raw_text.strip():
        return [f"{rel}: overlay file must not be empty"]

    parsed_yaml: object = None
    yaml_available = False
    try:
        import yaml

        yaml_available = True
        try:
            parsed_yaml = yaml.safe_load(raw_text)
        except Exception as error:
            return [f"{rel}: invalid YAML ({error})"]
    except ImportError:
        yaml_available = False

    if yaml_available:
        if not isinstance(parsed_yaml, list):
            return [f"{rel}: root Cordis patch overlay must be a list"]
        found_mcp = False
        found_skill = False
        found_read_only_preset = False
        for patch in parsed_yaml:
            if not isinstance(patch, dict):
                continue
            insert_items = patch.get("insert")
            if isinstance(insert_items, list):
                for item in insert_items:
                    if not isinstance(item, dict):
                        continue
                    if item.get("name") == "@deepseek-ai/dsh-mcp-client":
                        found_mcp = True
                        config = item.get("config")
                        if not isinstance(config, dict):
                            violations.append(f"{rel}: gdpm-mcp entry missing config mapping")
                            continue
                        if config.get("transport") != "stdio":
                            violations.append(f"{rel}: gdpm-mcp transport must be 'stdio'")
                        if config.get("serverName") != "gdpm":
                            violations.append(f"{rel}: gdpm-mcp serverName must be 'gdpm'")
                        if config.get("command") != "python3":
                            violations.append(f"{rel}: gdpm-mcp command must be 'python3'")
                        args = config.get("args")
                        if not isinstance(args, list) or "scripts/gdpm_mcp_launcher.py" not in args:
                            violations.append(f"{rel}: gdpm-mcp args must include scripts/gdpm_mcp_launcher.py")
                        if not isinstance(args, list) or "--read-only" not in args:
                            violations.append(f"{rel}: gdpm-mcp args must include '--read-only'")
            if patch.get("id") == "skill-filesystem":
                config = patch.get("config")
                custom_dirs = config.get("customSkillDirs") if isinstance(config, dict) else None
                if isinstance(custom_dirs, list) and "skills" in custom_dirs:
                    found_skill = True
            if patch.get("id") == "permission":
                config = patch.get("config")
                if isinstance(config, dict) and config.get("defaultPreset") == "read-only":
                    found_read_only_preset = True
        if not found_mcp:
            violations.append(f"{rel}: missing @deepseek-ai/dsh-mcp-client insert entry")
        if not found_skill:
            violations.append(f"{rel}: missing skill-filesystem patch with customSkillDirs: [skills]")
        if require_read_only_preset and not found_read_only_preset:
            violations.append(f"{rel}: missing permission patch with defaultPreset: read-only")
        return violations

    if "@deepseek-ai/dsh-mcp-client" not in raw_text:
        violations.append(f"{rel}: missing @deepseek-ai/dsh-mcp-client entry")
    if not re.search(r"^\s*transport:\s*['\"]?stdio['\"]?\s*$", raw_text, re.MULTILINE):
        violations.append(f"{rel}: missing transport: stdio")
    if not re.search(r"^\s*serverName:\s*['\"]?gdpm['\"]?\s*$", raw_text, re.MULTILINE):
        violations.append(f"{rel}: missing serverName: gdpm")
    if not re.search(r"^\s*command:\s*['\"]?python3['\"]?\s*$", raw_text, re.MULTILINE):
        violations.append(f"{rel}: missing command: python3")
    if "scripts/gdpm_mcp_launcher.py" not in raw_text:
        violations.append(f"{rel}: missing scripts/gdpm_mcp_launcher.py in args")
    if not re.search(r"^\s*-\s*--read-only\s*$", raw_text, re.MULTILINE):
        violations.append(f"{rel}: missing '--read-only' in args")
    if "skill-filesystem" not in raw_text or not re.search(r"^\s*-\s*skills\s*$", raw_text, re.MULTILINE):
        violations.append(f"{rel}: missing skill-filesystem customSkillDirs entry for 'skills'")
    if require_read_only_preset and not re.search(
        r"^\s*defaultPreset:\s*['\"]?read-only['\"]?\s*$", raw_text, re.MULTILINE
    ):
        violations.append(f"{rel}: missing defaultPreset: read-only")
    return violations


def audit_omp_config(omp_cfg_path: Path, repo_root: Path) -> list[str]:
    violations: list[str] = []
    rel = str(omp_cfg_path.relative_to(repo_root)) if omp_cfg_path.is_relative_to(repo_root) else omp_cfg_path.name
    omp_text = omp_cfg_path.read_text(encoding="utf-8")
    if not omp_text.strip() or ":" not in omp_text:
        return [f"{rel}: expected non-empty YAML mapping"]

    try:
        import yaml

        try:
            parsed_yaml = yaml.safe_load(omp_text)
        except Exception as error:
            return [f"{rel}: invalid YAML ({error})"]
        if not isinstance(parsed_yaml, dict):
            return [f"{rel}: root YAML value must be a mapping"]
        task_cfg = parsed_yaml.get("task")
        isolation = task_cfg.get("isolation") if isinstance(task_cfg, dict) else None
        if not isinstance(isolation, dict) or isolation.get("enabled") is not True:
            violations.append(f"{rel}: task.isolation must be a mapping with enabled: true")
        bash_cfg = parsed_yaml.get("bash")
        patterns = bash_cfg.get("patterns") if isinstance(bash_cfg, dict) else None
        has_deny = isinstance(patterns, list) and any(
            isinstance(item, dict) and item.get("approval") == "deny" for item in patterns
        )
        if not has_deny:
            violations.append(f"{rel}: bash.patterns must contain approval: deny safety entries")
        return violations
    except ImportError:
        pass

    if re.search(r"^\s*isolation:\s*worktree\s*$", omp_text, re.MULTILINE):
        violations.append(f"{rel}: task.isolation must be a mapping with enabled: true, not string 'worktree'")
    if not re.search(r"^\s*enabled:\s*true\s*$", omp_text, re.MULTILINE):
        violations.append(f"{rel}: task.isolation.enabled must be true")
    if not re.search(r"^\s*approval:\s*deny\s*$", omp_text, re.MULTILINE):
        violations.append(f"{rel}: bash.patterns must contain approval: deny safety entries")
    return violations


def extract_script_ref(command_string: str) -> str | None:
    try:
        parts = shlex.split(command_string)
    except ValueError:
        parts = command_string.split()
    for part in parts:
        if part.endswith(".py"):
            return part
    return None


def scan_privacy(rel_path: str, text: str) -> list[str]:
    return [
        issue.replace("potential credential token leaked", "potential credential token detected")
        for issue in _audit_common.scan_text_privacy(text, rel_path, allow_dummy_tokens=True)
    ]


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


def validate_guard_hook_groups(
    file_rel: str,
    groups: object,
    base_dir: Path,
    expected_harness: str,
    violations: list[str],
) -> None:
    if not isinstance(groups, list) or not groups:
        violations.append(f"{file_rel}: missing hook groups for harness '{expected_harness}'")
        return
    matched_expected = False
    for group in groups:
        if not isinstance(group, dict):
            continue
        for handler in group.get("hooks", []):
            if not isinstance(handler, dict) or not isinstance(handler.get("command"), str):
                continue
            command_str = handler["command"]
            script_ref = extract_script_ref(command_str)
            if not script_ref or not (base_dir / script_ref).resolve().is_file():
                violations.append(f"{file_rel}: hook references missing script '{script_ref}'")
            if f"--harness {expected_harness}" in command_str:
                matched_expected = True
    if not matched_expected:
        violations.append(
            f"{file_rel}: expected command hook invoking agent_guard_hook.py with '--harness {expected_harness}'"
        )


def validate_guard_extension(ext_path: Path, repo_root: Path, expected_harness: str, violations: list[str]) -> None:
    rel = str(ext_path.relative_to(repo_root))
    text = ext_path.read_text(encoding="utf-8")
    if "scripts" not in text or "agent_guard_hook.py" not in text:
        violations.append(f"{rel}: must invoke scripts/agent_guard_hook.py")
    if f'"{expected_harness}"' not in text and f"'{expected_harness}'" not in text:
        violations.append(f"{rel}: must pass harness '{expected_harness}' to agent_guard_hook.py")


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
        elif os.name != "nt" and not (script_path.stat().st_mode & stat.S_IXUSR):
            violations.append(f"shared agent script is not executable: {script_rel}")

    scanned_paths: set[Path] = set()
    for rel_path in REQUIRED_FILES:
        full_path = repo_root / rel_path
        if full_path.is_file():
            scanned_paths.add(full_path.resolve())
            violations.extend(scan_privacy(rel_path, full_path.read_text(encoding="utf-8")))
    extra_candidates: list[tuple[str, Path]] = []
    for scan_dir in HARNESS_SCAN_DIRS:
        root = repo_root / scan_dir
        if root.is_dir():
            for candidate in sorted(root.rglob("*")):
                if candidate.is_file() and candidate.resolve() not in scanned_paths:
                    rel_cand = candidate.relative_to(repo_root).as_posix()
                    if ".local." in candidate.name:
                        continue
                    extra_candidates.append((rel_cand, candidate))
    ignored_rels: set[str] = set()
    if extra_candidates and (repo_root / ".git").exists():
        try:
            ign_proc = subprocess.run(
                ["git", "check-ignore", "--stdin", "-z"],
                cwd=repo_root,
                input=b"\x00".join(rel.encode("utf-8") for rel, _ in extra_candidates) + b"\x00",
                capture_output=True,
                timeout=10,
            )
            if ign_proc.stdout:
                ignored_rels = {
                    entry.decode("utf-8", errors="surrogateescape")
                    for entry in ign_proc.stdout.split(b"\x00")
                    if entry
                }
        except (OSError, subprocess.TimeoutExpired):
            ignored_rels = set()
    for rel_cand, candidate in extra_candidates:
        if rel_cand in ignored_rels:
            continue
        violations.extend(scan_privacy(rel_cand, candidate.read_text(encoding="utf-8", errors="replace")))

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
                matched_agy = False
                for hook_name, spec in hook_cfg.items():
                    if not isinstance(spec, dict):
                        continue
                    for event_group in spec.get("PreToolUse", []):
                        if not isinstance(event_group, dict):
                            continue
                        for handler in event_group.get("hooks", []):
                            if isinstance(handler, dict) and isinstance(handler.get("command"), str):
                                command_str = handler["command"]
                                script_ref = extract_script_ref(command_str)
                                if not script_ref or not (hook_path.parent / script_ref).resolve().is_file():
                                    violations.append(
                                        f"{hook_rel}: hook '{hook_name}' references missing script '{script_ref}'"
                                    )
                                if "agent_guard_hook.py" in command_str and "--harness agy" in command_str:
                                    matched_agy = True
                if not matched_agy:
                    violations.append(
                        f"{hook_rel}: expected command hook invoking agent_guard_hook.py with '--harness agy'"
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
            validate_guard_hook_groups(".claude/settings.json", pre_tool_use, repo_root, "claude", violations)

    codex_path = repo_root / ".codex/config.toml"
    if codex_path.is_file():
        violations.extend(audit_codex_config(codex_path, repo_root))

    codex_hooks_path = repo_root / ".codex/hooks.json"
    if codex_hooks_path.is_file():
        codex_hooks_cfg = load_json_checked(codex_hooks_path, repo_root, violations)
        if codex_hooks_cfg is not None:
            hooks = codex_hooks_cfg.get("hooks", {})
            pre_tool_use = hooks.get("PreToolUse", []) if isinstance(hooks, dict) else []
            validate_guard_hook_groups(".codex/hooks.json", pre_tool_use, repo_root, "codex", violations)

    codex_agents_dir = repo_root / ".codex/agents"
    if codex_agents_dir.is_dir():
        for toml_path in sorted(codex_agents_dir.glob("*.toml")):
            rel = str(toml_path.relative_to(repo_root))
            try:
                parsed = tomllib.loads(toml_path.read_text(encoding="utf-8"))
            except tomllib.TOMLDecodeError as error:
                violations.append(f"{rel}: invalid TOML ({error})")
                continue
            for field in ("name", "description", "developer_instructions"):
                if not isinstance(parsed.get(field), str) or not parsed[field].strip():
                    violations.append(f"{rel}: missing non-empty '{field}'")

    gemini_settings_path = repo_root / ".gemini/settings.json"
    if gemini_settings_path.is_file():
        gemini_cfg = load_json_checked(gemini_settings_path, repo_root, violations)
        if gemini_cfg is not None:
            hooks = gemini_cfg.get("hooks", {})
            before_tool = hooks.get("BeforeTool", []) if isinstance(hooks, dict) else []
            validate_guard_hook_groups(".gemini/settings.json", before_tool, repo_root, "gemini", violations)

    gemini_agents_dir = repo_root / ".gemini/agents"
    if gemini_agents_dir.is_dir():
        for agent_path in sorted(gemini_agents_dir.glob("*.md")):
            fm = parse_frontmatter(agent_path.read_text(encoding="utf-8"))
            for field in ("name", "description", "tools"):
                if not fm or not fm.get(field):
                    violations.append(f"{agent_path.relative_to(repo_root)}: missing '{field}' frontmatter")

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
        violations.extend(audit_omp_config(omp_cfg_path, repo_root))

    omp_ext_path = repo_root / ".omp/extensions/gdpm-guard.ts"
    if omp_ext_path.is_file():
        validate_guard_extension(omp_ext_path, repo_root, "omp", violations)

    pi_settings_path = repo_root / ".pi/settings.json"
    if pi_settings_path.is_file():
        violations.extend(audit_pi_settings(pi_settings_path, repo_root))

    pi_mcp_path = repo_root / ".pi/mcp.json"
    if pi_mcp_path.is_file():
        violations.extend(audit_pi_mcp(pi_mcp_path, repo_root))

    pi_prompts_dir = repo_root / ".pi/prompts"
    if pi_prompts_dir.is_dir():
        for prompt_path in sorted(pi_prompts_dir.glob("*.md")):
            fm = parse_frontmatter(prompt_path.read_text(encoding="utf-8"))
            if not fm or not fm.get("description"):
                violations.append(f"{prompt_path.relative_to(repo_root)}: missing 'description' frontmatter")

    pi_ext_path = repo_root / ".pi/extensions/gdpm-guard.ts"
    if pi_ext_path.is_file():
        validate_guard_extension(pi_ext_path, repo_root, "pi", violations)

    dsh_default_overlay = repo_root / ".dsh/gdpm.cordis.yml"
    if dsh_default_overlay.is_file():
        violations.extend(audit_dsh_overlay(dsh_default_overlay, repo_root, require_read_only_preset=False))

    dsh_audit_overlay = repo_root / ".dsh/gdpm-audit.cordis.yml"
    if dsh_audit_overlay.is_file():
        violations.extend(audit_dsh_overlay(dsh_audit_overlay, repo_root, require_read_only_preset=True))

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
            for field in ("name", "description", "thinking-level", "tools"):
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

    if (repo_root / "paseo.json").is_file():
        violations.extend(audit_paseo_config(repo_root))

    violations.extend(audit_doc_i18n_harness_parity(repo_root))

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
    _audit_common.configure_utf8_stdio()
    arguments = parse_arguments()
    repo_root = arguments.repo.resolve()
    violations = audit_repository(repo_root)
    if violations:
        for violation in violations:
            print(f"[agent-env] ERROR: {violation}", file=sys.stderr)
        return 1
    print(f"[PASS] Multi-agent environment audit passed for {repo_root} (8 harnesses)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
