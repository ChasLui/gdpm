#!/usr/bin/env python3
import argparse
import os
import stat
import subprocess
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))
import _audit_common  # noqa: E402

HOOK_NAMES = ("pre-commit", "commit-msg", "pre-push")

GIT_CONFIG_SETTINGS = {
    "core.hooksPath": ".githooks",
    "commit.template": ".gitmessage",
    "blame.ignoreRevsFile": ".git-blame-ignore-revs",
    "diff.algorithm": "histogram",
    "merge.conflictstyle": "zdiff3",
    "rerere.enabled": "true",
    "fetch.prune": "true",
    "branch.sort": "-committerdate",
    "tag.sort": "version:refname",
}


def run_git(repo_root: Path, args: list[str], check: bool = True) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        ["git", *args],
        cwd=repo_root,
        capture_output=True,
        text=True,
        check=check,
        timeout=15,
    )


def ensure_executable_hooks(repo_root: Path) -> None:
    hooks_dir = repo_root / ".githooks"
    if not hooks_dir.is_dir():
        raise FileNotFoundError(f"Missing hooks directory: {hooks_dir}")
    for hook_name in HOOK_NAMES:
        hook_path = hooks_dir / hook_name
        if not hook_path.is_file():
            raise FileNotFoundError(f"Missing hook file: {hook_path}")
        if os.name != "nt":
            current_mode = hook_path.stat().st_mode
            hook_path.chmod(current_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH | 0o755)


def install_configuration(repo_root: Path) -> int:
    ensure_executable_hooks(repo_root)
    for key, value in GIT_CONFIG_SETTINGS.items():
        run_git(repo_root, ["config", "--local", key, value])
    print(f"[install_git_hooks] Configured {len(GIT_CONFIG_SETTINGS)} local git settings in {repo_root}")
    return 0


def check_configuration(repo_root: Path) -> int:
    errors: list[str] = []
    for key, expected_value in GIT_CONFIG_SETTINGS.items():
        result = run_git(repo_root, ["config", "--local", "--get", key], check=False)
        actual_value = result.stdout.strip()
        if result.returncode != 0 or actual_value != expected_value:
            errors.append(f"{key}: expected {expected_value!r}, got {actual_value!r}")

    hooks_dir = repo_root / ".githooks"
    if not hooks_dir.is_dir():
        errors.append(f"missing hooks directory: {hooks_dir}")
    else:
        for hook_name in HOOK_NAMES:
            hook_path = hooks_dir / hook_name
            if not hook_path.is_file():
                errors.append(f"missing hook: {hook_path}")
            elif os.name != "nt" and not (hook_path.stat().st_mode & stat.S_IXUSR):
                errors.append(f"hook not executable: {hook_path}")

    if errors:
        for error in errors:
            print(f"[install_git_hooks] CHECK FAILED: {error}", file=sys.stderr)
        return 1

    print(f"[install_git_hooks] All {len(GIT_CONFIG_SETTINGS)} local git settings and hooks verified.")
    return 0


def uninstall_configuration(repo_root: Path, force: bool = False) -> int:
    git_dir_proc = run_git(repo_root, ["rev-parse", "--git-dir"], check=False)
    common_dir_proc = run_git(repo_root, ["rev-parse", "--git-common-dir"], check=False)
    if git_dir_proc.returncode == 0 and common_dir_proc.returncode == 0:
        git_dir = (repo_root / git_dir_proc.stdout.strip()).resolve()
        common_dir = (repo_root / common_dir_proc.stdout.strip()).resolve()
        if git_dir != common_dir and not force:
            print(
                "[install_git_hooks] ERROR: refusing to unset shared local git config from a linked worktree. "
                "Re-run with --force to override.",
                file=sys.stderr,
            )
            return 1
    for key in GIT_CONFIG_SETTINGS:
        run_git(repo_root, ["config", "--local", "--unset-all", key], check=False)
    print(f"[install_git_hooks] Removed {len(GIT_CONFIG_SETTINGS)} local git settings in {repo_root}")
    return 0


def parse_arguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Install, verify, or remove gdpm local git configuration and hooks.")
    parser.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[1], help="Target git repository path.")
    parser.add_argument("--force", action="store_true", help="Allow --uninstall from a linked git worktree.")
    mode_group = parser.add_mutually_exclusive_group()
    mode_group.add_argument("--check", action="store_true", help="Verify local git config and hook permissions.")
    mode_group.add_argument("--uninstall", action="store_true", help="Remove configured local git settings.")
    return parser.parse_args()


def main() -> int:
    _audit_common.configure_utf8_stdio()
    arguments = parse_arguments()
    repo_root = arguments.repo.resolve()
    if arguments.check:
        return check_configuration(repo_root)
    if arguments.uninstall:
        return uninstall_configuration(repo_root, force=arguments.force)
    return install_configuration(repo_root)


if __name__ == "__main__":
    sys.exit(main())
