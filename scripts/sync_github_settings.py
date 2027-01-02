#!/usr/bin/env python3
import argparse
import json
import subprocess
import sys
import urllib.parse
from pathlib import Path
from typing import Any

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))
import _audit_common  # noqa: E402


def run_gh_api(
    endpoint: str,
    method: str = "GET",
    payload: Any = None,
    accept: str | None = None,
    paginate: bool = False,
) -> tuple[int, str, str]:
    command = ["gh", "api", "-X", method]
    if paginate:
        command += ["--paginate", "--slurp"]
    command.append(endpoint)
    if accept:
        command += ["-H", f"Accept: {accept}"]
    input_data: str | None = None
    if payload is not None:
        command += ["--input", "-"]
        input_data = json.dumps(payload)
    try:
        result = subprocess.run(command, input=input_data, text=True, capture_output=True, timeout=30)
        return result.returncode, result.stdout, result.stderr
    except (FileNotFoundError, subprocess.TimeoutExpired) as error:
        return 1, "", str(error)


def load_spec(config_path: Path) -> dict[str, Any]:
    return json.loads(config_path.read_text(encoding="utf-8"))


def print_dry_run_plan(spec: dict[str, Any], include_ruleset: bool, include_pages: bool = False) -> None:
    repo = spec["repo"]
    print(f"[dry-run] Target repository: {repo}")
    print(f"[dry-run] Settings keys: {sorted(spec.get('settings', {}).keys())}")
    print(f"[dry-run] Topics ({len(spec.get('topics', []))}): {', '.join(spec.get('topics', []))}")
    print(f"[dry-run] Security toggles: {json.dumps(spec.get('security', {}))}")
    print(f"[dry-run] Labels ({len(spec.get('labels', []))}): {', '.join(label['name'] for label in spec.get('labels', []))}")
    if spec.get("pages"):
        mode_tag = "" if include_pages else " (skipped unless --apply-pages)"
        print(f"[dry-run] Pages{mode_tag}: build_type={spec['pages'].get('build_type')}")
    if include_ruleset and spec.get("ruleset"):
        print(f"[dry-run] Ruleset: {spec['ruleset'].get('name')} ({spec['ruleset'].get('enforcement')})")
    elif spec.get("ruleset"):
        print(f"[dry-run] Ruleset (skipped unless --apply-ruleset): {spec['ruleset'].get('name')}")


def apply_repository_settings(repo: str, settings: dict[str, Any]) -> None:
    code, _out, err = run_gh_api(f"repos/{repo}", method="PATCH", payload=settings)
    if code != 0:
        raise RuntimeError(f"Failed to update repo settings: {err.strip()}")
    print(f"[apply] Updated repository settings for {repo}")


def apply_topics(repo: str, topics: list[str]) -> None:
    code, _out, err = run_gh_api(f"repos/{repo}/topics", method="PUT", payload={"names": topics})
    if code != 0:
        raise RuntimeError(f"Failed to update repo topics: {err.strip()}")
    print(f"[apply] Updated {len(topics)} topics for {repo}")


def apply_security_settings(repo: str, security: dict[str, bool]) -> None:
    failures: list[str] = []
    toggle_endpoints = {
        "vulnerability_alerts": f"repos/{repo}/vulnerability-alerts",
        "automated_security_fixes": f"repos/{repo}/automated-security-fixes",
        "private_vulnerability_reporting": f"repos/{repo}/private-vulnerability-reporting",
    }
    for key, endpoint in toggle_endpoints.items():
        if key not in security:
            continue
        method = "PUT" if security[key] else "DELETE"
        code, _out, err = run_gh_api(endpoint, method=method)
        if code != 0:
            failures.append(f"security toggle '{key}' ({method} {endpoint}): {err.strip()}")
        else:
            print(f"[apply] Security toggle '{key}' set to {security[key]}")

    if "secret_scanning_validity_checks" in security:
        status_value = "enabled" if security["secret_scanning_validity_checks"] else "disabled"
        payload = {"security_and_analysis": {"secret_scanning_validity_checks": {"status": status_value}}}
        code, _out, err = run_gh_api(f"repos/{repo}", method="PATCH", payload=payload)
        if code != 0:
            failures.append(f"secret_scanning_validity_checks: {err.strip()}")
        else:
            print(f"[apply] secret_scanning_validity_checks set to {status_value}")

    if failures:
        raise RuntimeError("Failed to apply security settings: " + "; ".join(failures))


def apply_labels(repo: str, labels: list[dict[str, str]]) -> None:
    code, out, err = run_gh_api(f"repos/{repo}/labels?per_page=100", method="GET", paginate=True)
    if code != 0:
        raise RuntimeError(f"Failed to list existing labels: {err.strip()}")
    pages = json.loads(out)
    existing_by_lower = {entry["name"].lower(): entry["name"] for page in pages for entry in page}
    created_count = 0
    updated_count = 0

    for label in labels:
        name = label["name"]
        payload = {
            "name": name,
            "color": label["color"],
            "description": label.get("description", ""),
        }
        canonical_existing = existing_by_lower.get(name.lower())
        if canonical_existing is not None:
            encoded_name = urllib.parse.quote(canonical_existing, safe="")
            code, _out, err = run_gh_api(f"repos/{repo}/labels/{encoded_name}", method="PATCH", payload=payload)
            if code != 0:
                raise RuntimeError(f"Failed to update label '{name}': {err.strip()}")
            updated_count += 1
        else:
            code, _out, err = run_gh_api(f"repos/{repo}/labels", method="POST", payload=payload)
            if code != 0:
                raise RuntimeError(f"Failed to create label '{name}': {err.strip()}")
            created_count += 1

    print(f"[apply] Labels synced: {created_count} created, {updated_count} updated")


def apply_ruleset(repo: str, ruleset: dict[str, Any]) -> None:
    code, out, err = run_gh_api(f"repos/{repo}/rulesets?per_page=100", method="GET", paginate=True)
    if code != 0:
        raise RuntimeError(f"Failed to list rulesets: {err.strip()}")
    pages = json.loads(out)
    existing_rulesets = [item for page in pages for item in (page if isinstance(page, list) else [])]
    target_name = ruleset["name"]
    matched = next((item for item in existing_rulesets if item.get("name") == target_name), None)

    if matched:
        ruleset_id = matched["id"]
        code, _out, err = run_gh_api(f"repos/{repo}/rulesets/{ruleset_id}", method="PUT", payload=ruleset)
        if code != 0:
            raise RuntimeError(f"Failed to update ruleset '{target_name}' (id={ruleset_id}): {err.strip()}")
        print(f"[apply] Updated ruleset '{target_name}' (id={ruleset_id})")
    else:
        code, out, err = run_gh_api(f"repos/{repo}/rulesets", method="POST", payload=ruleset)
        if code != 0:
            raise RuntimeError(f"Failed to create ruleset '{target_name}': {err.strip()}")
        created_id = json.loads(out).get("id")
        print(f"[apply] Created ruleset '{target_name}' (id={created_id})")


def apply_pages_settings(repo: str, pages_cfg: dict[str, Any]) -> None:
    build_type = str(pages_cfg.get("build_type", "workflow"))
    payload = {"build_type": build_type}
    code, _out, err = run_gh_api(f"repos/{repo}/pages", method="GET")
    if code == 0:
        update_code, _update_out, update_err = run_gh_api(f"repos/{repo}/pages", method="PUT", payload=payload)
        if update_code != 0:
            raise RuntimeError(f"Failed to update GitHub Pages settings: {update_err.strip()}")
        print(f"[apply] Updated GitHub Pages for {repo} (build_type={build_type})")
    elif "404" in err or "Not Found" in err:
        create_code, _create_out, create_err = run_gh_api(f"repos/{repo}/pages", method="POST", payload=payload)
        if create_code != 0:
            raise RuntimeError(f"Failed to enable GitHub Pages: {create_err.strip()}")
        print(f"[apply] Enabled GitHub Pages for {repo} (build_type={build_type})")
    else:
        raise RuntimeError(f"Failed to query GitHub Pages settings: {err.strip()}")


def parse_arguments() -> argparse.Namespace:
    default_config = Path(__file__).resolve().parents[1] / ".github" / "repo-settings.json"
    parser = argparse.ArgumentParser(description="Sync declarative GitHub repository settings from JSON.")
    parser.add_argument("--config", type=Path, default=default_config, help="Path to repo-settings.json.")
    parser.add_argument("--dry-run", action="store_true", help="Print planned changes without calling mutating APIs.")
    parser.add_argument("--apply", action="store_true", help="Apply settings, topics, security toggles, and labels.")
    parser.add_argument("--apply-ruleset", action="store_true", help="Create or update the branch protection ruleset.")
    parser.add_argument("--apply-pages", action="store_true", help="Enable or update GitHub Pages build_type.")
    return parser.parse_args()


def main() -> int:
    _audit_common.configure_utf8_stdio()
    arguments = parse_arguments()
    spec = load_spec(arguments.config.resolve())
    repo = spec["repo"]

    if not arguments.apply and not arguments.apply_ruleset and not arguments.apply_pages:
        print_dry_run_plan(spec, include_ruleset=False, include_pages=False)
        return 0

    if arguments.dry_run:
        print_dry_run_plan(spec, include_ruleset=arguments.apply_ruleset, include_pages=arguments.apply_pages)
        return 0

    if arguments.apply:
        if spec.get("settings"):
            apply_repository_settings(repo, spec["settings"])
        if spec.get("topics") is not None:
            apply_topics(repo, spec["topics"])
        if spec.get("security"):
            apply_security_settings(repo, spec["security"])
        if spec.get("labels"):
            apply_labels(repo, spec["labels"])

    if arguments.apply_pages and spec.get("pages"):
        apply_pages_settings(repo, spec["pages"])

    if arguments.apply_ruleset and spec.get("ruleset"):
        apply_ruleset(repo, spec["ruleset"])

    return 0


if __name__ == "__main__":
    sys.exit(main())
