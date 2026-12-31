#!/usr/bin/env python3
from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]


def _is_executable(path: Path) -> bool:
    return path.is_file() and (os.name == "nt" or os.access(path, os.X_OK))


def find_gdpm_binary(repo_root: Path = REPO_ROOT) -> Path | None:
    binary_name = "gdpm.exe" if os.name == "nt" else "gdpm"
    env_bin = os.environ.get("GDPM_BIN", "").strip()
    if env_bin:
        candidate = Path(env_bin).expanduser().resolve()
        return candidate if _is_executable(candidate) else None
    env_build_dir = os.environ.get("GDPM_BUILD_DIR", "").strip()
    if env_build_dir:
        candidate = Path(env_build_dir).expanduser().resolve() / binary_name
        return candidate if _is_executable(candidate) else None
    default_candidate = repo_root.resolve() / "build" / binary_name
    if _is_executable(default_candidate):
        return default_candidate
    search_path = os.environ.get("PATH", "")
    if os.name == "nt":
        cwd_norm = os.path.normcase(os.path.abspath(os.getcwd()))
        parts = [
            entry
            for entry in search_path.split(os.pathsep)
            if entry and entry != "." and os.path.normcase(os.path.abspath(entry)) != cwd_norm
        ]
        search_path = os.pathsep.join(parts)
    which_hit = shutil.which("gdpm", path=search_path)
    if which_hit:
        candidate = Path(which_hit).resolve()
        if _is_executable(candidate):
            return candidate
    return None


def resolve_read_only(read_only_flag: bool, read_write_flag: bool) -> bool:
    if read_write_flag:
        return False
    if read_only_flag:
        return True
    env_mode = os.environ.get("GDPM_MCP_MODE", "").strip().lower()
    if env_mode in ("read-write", "readwrite", "rw", "write"):
        return False
    return True


def parse_arguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Portable stdio MCP launcher for gdpm.")
    parser.add_argument("--project", default=".", help="Godot project root directory.")
    mode_group = parser.add_mutually_exclusive_group()
    mode_group.add_argument("--read-only", action="store_true", help="Expose only read-only MCP tools (default).")
    mode_group.add_argument("--read-write", action="store_true", help="Expose full MCP toolset including write tools.")
    parser.add_argument("--check", action="store_true", help="Check binary availability and emit JSON status.")
    return parser.parse_args()


def main() -> int:
    arguments = parse_arguments()
    project_path = Path(arguments.project).expanduser().resolve()
    read_only = resolve_read_only(arguments.read_only, arguments.read_write)
    mode_label = "read-only" if read_only else "read-write"
    binary_path = find_gdpm_binary(REPO_ROOT)

    if binary_path is None:
        message = (
            "gdpm binary not found. Build it via 'python3 scripts/verify_local.py' "
            "or 'cmake --build build', or set GDPM_BIN."
        )
        if arguments.check:
            print(json.dumps({"ok": False, "binary": None, "mode": mode_label, "project": str(project_path), "error": message}))
        else:
            print(f"[gdpm-mcp-launcher] ERROR: {message}", file=sys.stderr)
        return 1

    if arguments.check:
        try:
            version_proc = subprocess.run([str(binary_path), "--version"], capture_output=True, text=True, timeout=15)
        except (subprocess.TimeoutExpired, OSError) as error:
            print(json.dumps({"ok": False, "binary": str(binary_path), "mode": mode_label, "project": str(project_path), "error": str(error)}))
            return 1
        payload = {
            "ok": version_proc.returncode == 0,
            "binary": str(binary_path),
            "version": version_proc.stdout.strip() or version_proc.stderr.strip(),
            "mode": mode_label,
            "project": str(project_path),
        }
        print(json.dumps(payload))
        return 0 if version_proc.returncode == 0 else 1

    command = [str(binary_path), "mcp", "--project", str(project_path)]
    if read_only:
        command.append("--read-only")

    if os.name == "nt":
        proc = subprocess.run(command)
        return proc.returncode
    os.execv(str(binary_path), command)
    return 0


if __name__ == "__main__":
    sys.exit(main())
