#!/usr/bin/env python3
import argparse
import json
import os
import re
import stat
import sys
from pathlib import Path

REQUIRED_FILES = (
    "LICENSE",
    "SECURITY.md",
    "CONTRIBUTING.md",
    "CODE_OF_CONDUCT.md",
    "CHANGELOG.md",
    ".editorconfig",
    ".gitmessage",
    ".git-blame-ignore-revs",
    ".github/CODEOWNERS",
    ".github/PULL_REQUEST_TEMPLATE.md",
    ".github/dependabot.yml",
    ".github/labeler.yml",
    ".github/release.yml",
    ".github/repo-settings.json",
    ".github/ISSUE_TEMPLATE/bug_report.yml",
    ".github/ISSUE_TEMPLATE/feature_request.yml",
    ".github/ISSUE_TEMPLATE/config.yml",
    ".github/workflows/pages.yml",
)

REQUIRED_HOOKS = (
    ".githooks/pre-commit",
    ".githooks/commit-msg",
    ".githooks/pre-push",
)

PINNED_ACTION_PATTERN = re.compile(r"^[^/\s]+/[^@\s]+@[0-9a-f]{40}(\s+#\s+\S.*)?$")
UNTRUSTED_INTERPOLATION_TERMS = (
    "github.event.issue.title",
    "github.event.issue.body",
    "github.event.pull_request.title",
    "github.event.pull_request.body",
    "github.event.pull_request.head.ref",
    "github.event.pull_request.head.label",
    "github.event.comment.body",
    "github.event.review.body",
    "github.event.discussion.title",
    "github.event.discussion.body",
    "github.event.commits",
    "github.event.head_commit.message",
    "github.head_ref",
)


def try_parse_yaml(file_path: Path, text_content: str) -> list[str]:
    try:
        import yaml
    except ImportError:
        return []
    try:
        yaml.safe_load(text_content)
    except Exception as error:
        return [f"{file_path.name}: invalid YAML ({error})"]
    return []


def extract_labeler_keys(labeler_text: str) -> list[str]:
    keys: list[str] = []
    for raw_line in labeler_text.splitlines():
        if not raw_line or raw_line.startswith((" ", "\t", "#", "-")):
            continue
        match = re.match(r"^([A-Za-z0-9._/-]+):\s*$", raw_line)
        if match:
            keys.append(match.group(1))
    return keys


def audit_workflow_file(workflow_path: Path, repo_root: Path) -> list[str]:
    violations: list[str] = []
    relative_name = str(workflow_path.relative_to(repo_root))
    text_content = workflow_path.read_text(encoding="utf-8")

    violations.extend(
        f"{relative_name}: {message}" for message in try_parse_yaml(workflow_path, text_content)
    )

    non_comment_text = "\n".join(
        line for line in text_content.splitlines() if not line.lstrip().startswith("#")
    )
    if re.search(
        r"(?:^\s*pull_request_target\b|^on:\s*[^\n#]*\bpull_request_target\b)",
        non_comment_text,
        re.MULTILINE,
    ):
        violations.append(f"{relative_name}: forbidden pull_request_target trigger")

    if not re.search(r"^permissions:", text_content, re.MULTILINE):
        violations.append(f"{relative_name}: missing top-level permissions declaration")

    if "timeout-minutes:" not in text_content:
        violations.append(f"{relative_name}: missing timeout-minutes on jobs")

    jobs_match = re.search(r"^jobs:\s*$", text_content, re.MULTILINE)
    if jobs_match:
        jobs_section = text_content[jobs_match.end():]
        job_blocks = re.split(r"(?m)^  (?=[A-Za-z0-9_-]+:\s*$)", jobs_section)
        for block in job_blocks:
            header_match = re.match(r"^([A-Za-z0-9_-]+):\s*$", block.splitlines()[0] if block.splitlines() else "")
            if header_match:
                job_id = header_match.group(1)
                if "timeout-minutes:" not in block:
                    violations.append(f"{relative_name}: job '{job_id}' missing timeout-minutes")

    for line_number, raw_line in enumerate(text_content.splitlines(), 1):
        uses_match = re.match(r"^\s*(?:-\s*)?uses:\s*(.+?)\s*$", raw_line)
        if uses_match:
            action_ref = uses_match.group(1).strip()
            if action_ref.startswith(('"', "'")):
                action_ref = action_ref.strip("\"'")
            if action_ref.startswith("./"):
                continue
            if action_ref.startswith("docker://"):
                if "@sha256:" not in action_ref:
                    violations.append(
                        f"{relative_name}:{line_number}: docker action not pinned to @sha256 digest: {action_ref}"
                    )
                continue
            if not PINNED_ACTION_PATTERN.match(action_ref):
                violations.append(
                    f"{relative_name}:{line_number}: action not pinned to 40-char SHA with version comment: {action_ref}"
                )

    in_run_block = False
    run_indent = 0
    for line_number, raw_line in enumerate(text_content.splitlines(), 1):
        stripped = raw_line.strip()
        if not stripped or stripped.startswith("#"):
            continue
        indent = len(raw_line) - len(raw_line.lstrip(" "))
        run_match = re.match(r"^(\s*)(?:-\s*)?run:\s*(.*)$", raw_line)
        if run_match:
            run_indent = indent
            inline_value = run_match.group(2).strip()
            if inline_value in ("|", "|-", "|+", ">", ">-", ">+"):
                in_run_block = True
                continue
            in_run_block = False
            for term in UNTRUSTED_INTERPOLATION_TERMS:
                if "${{" in inline_value and term in inline_value:
                    violations.append(
                        f"{relative_name}:{line_number}: untrusted expression interpolation '{term}' in run command"
                    )
            continue
        if in_run_block:
            if indent <= run_indent:
                in_run_block = False
            else:
                for term in UNTRUSTED_INTERPOLATION_TERMS:
                    if "${{" in raw_line and term in raw_line:
                        violations.append(
                            f"{relative_name}:{line_number}: untrusted expression interpolation '{term}' in run block"
                        )

    return violations


def audit_pages_workflow(workflow_path: Path, repo_root: Path) -> list[str]:
    violations: list[str] = []
    relative_name = str(workflow_path.relative_to(repo_root)) if workflow_path.is_relative_to(repo_root) else workflow_path.name
    text_content = workflow_path.read_text(encoding="utf-8")

    violations.extend(audit_workflow_file(workflow_path, repo_root))

    top_section = text_content.split("\njobs:", 1)[0]
    if re.search(r"^\s*pages:\s*write\b", top_section, re.MULTILINE):
        violations.append(f"{relative_name}: top-level permissions must not grant 'pages: write'")
    if not re.search(r"^permissions:\s*\n\s+contents:\s*read\b", top_section, re.MULTILINE):
        violations.append(f"{relative_name}: top-level permissions must declare 'contents: read'")
    if "cancel-in-progress: false" not in top_section:
        violations.append(f"{relative_name}: Pages concurrency must set 'cancel-in-progress: false'")

    if "actions/upload-pages-artifact@" not in text_content:
        violations.append(f"{relative_name}: missing actions/upload-pages-artifact step")
    if "actions/deploy-pages@" not in text_content:
        violations.append(f"{relative_name}: missing actions/deploy-pages step")

    jobs_split = text_content.split("\njobs:", 1)
    if len(jobs_split) == 2:
        deploy_match = re.search(r"(?m)^  deploy-pages:\s*$(.*?)(?=^  [A-Za-z0-9_-]+:\s*$|\Z)", jobs_split[1], re.DOTALL)
        if not deploy_match:
            violations.append(f"{relative_name}: missing deploy-pages job")
        else:
            deploy_block = deploy_match.group(1)
            if "github.event_name != 'pull_request'" not in deploy_block:
                violations.append(f"{relative_name}: deploy-pages job must guard against pull_request events")
            if "pages: write" not in deploy_block or "id-token: write" not in deploy_block:
                violations.append(f"{relative_name}: deploy-pages job must declare 'pages: write' and 'id-token: write'")
            if not re.search(r"^\s*name:\s*github-pages\s*$", deploy_block, re.MULTILINE):
                violations.append(f"{relative_name}: deploy-pages job must target environment 'github-pages'")
    return violations


def audit_repository(repo_root: Path) -> list[str]:
    violations: list[str] = []

    for rel_path in REQUIRED_FILES:
        if not (repo_root / rel_path).is_file():
            violations.append(f"missing required Git/GitHub engineering file: {rel_path}")

    for hook_rel in REQUIRED_HOOKS:
        hook_path = repo_root / hook_rel
        if not hook_path.is_file():
            violations.append(f"missing required git hook: {hook_rel}")
        elif os.name != "nt" and not (hook_path.stat().st_mode & stat.S_IXUSR):
            violations.append(f"git hook is not executable: {hook_rel}")

    workflows_dir = repo_root / ".github" / "workflows"
    if not workflows_dir.is_dir():
        violations.append("missing directory: .github/workflows")
    else:
        workflow_files = sorted(workflows_dir.glob("*.yml")) + sorted(workflows_dir.glob("*.yaml"))
        if not workflow_files:
            violations.append("no workflow files found under .github/workflows")
        for workflow_path in workflow_files:
            if workflow_path.name == "pages.yml":
                violations.extend(audit_pages_workflow(workflow_path, repo_root))
            else:
                violations.extend(audit_workflow_file(workflow_path, repo_root))

    yaml_governance_files = [
        repo_root / ".github" / "dependabot.yml",
        *sorted((repo_root / ".github" / "ISSUE_TEMPLATE").glob("*.yml")),
    ]
    for yaml_path in yaml_governance_files:
        if yaml_path.is_file():
            violations.extend(
                f"{yaml_path.relative_to(repo_root)}: {message}"
                for message in try_parse_yaml(yaml_path, yaml_path.read_text(encoding="utf-8"))
            )

    codeowners_path = repo_root / ".github" / "CODEOWNERS"
    if codeowners_path.is_file():
        for line_number, raw_line in enumerate(codeowners_path.read_text(encoding="utf-8").splitlines(), 1):
            stripped = raw_line.strip()
            if not stripped or stripped.startswith("#"):
                continue
            pattern = stripped.split()[0]
            if pattern == "*":
                continue
            target_path = repo_root / pattern.lstrip("/")
            if not target_path.exists():
                violations.append(f".github/CODEOWNERS:{line_number}: path does not exist: {pattern}")

    labeler_path = repo_root / ".github" / "labeler.yml"
    settings_path = repo_root / ".github" / "repo-settings.json"
    if labeler_path.is_file() and settings_path.is_file():
        try:
            settings_data = json.loads(settings_path.read_text(encoding="utf-8"))
            homepage = settings_data.get("settings", {}).get("homepage", "")
            if not isinstance(homepage, str) or not homepage.startswith("https://"):
                violations.append(".github/repo-settings.json: settings.homepage must be an https:// URL")
            pages_cfg = settings_data.get("pages", {})
            if not isinstance(pages_cfg, dict) or pages_cfg.get("build_type") != "workflow":
                violations.append(".github/repo-settings.json: pages.build_type must be 'workflow'")
            configured_labels = {entry["name"] for entry in settings_data.get("labels", []) if "name" in entry}
            for label_key in extract_labeler_keys(labeler_path.read_text(encoding="utf-8")):
                if label_key not in configured_labels:
                    violations.append(
                        f".github/labeler.yml: label '{label_key}' missing from .github/repo-settings.json"
                    )
        except json.JSONDecodeError as error:
            violations.append(f".github/repo-settings.json: invalid JSON ({error})")

    return violations


def parse_arguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Audit Git and GitHub engineering hygiene for gdpm.")
    parser.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[1], help="Repository root path.")
    return parser.parse_args()


def main() -> int:
    arguments = parse_arguments()
    repo_root = arguments.repo.resolve()
    violations = audit_repository(repo_root)
    if violations:
        for violation in violations:
            print(f"[github-hygiene] ERROR: {violation}", file=sys.stderr)
        return 1
    print(f"[PASS] Git/GitHub hygiene audit passed for {repo_root}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
