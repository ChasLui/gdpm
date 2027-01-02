#!/usr/bin/env python3
import os
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Dict, List

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))
import _audit_common  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[1]


def build_enriched_env() -> Dict[str, str]:
    env = dict(os.environ)
    existing_raw = env.get("PATH", "")
    existing_parts = [part for part in existing_raw.split(os.pathsep) if part]
    venv_dirs: List[str] = []
    active_venv = env.get("VIRTUAL_ENV", "").strip()
    if active_venv:
        venv_bin = Path(active_venv) / ("Scripts" if os.name == "nt" else "bin")
        if venv_bin.is_dir():
            venv_dirs.append(str(venv_bin))
    repo_venv_bin = REPO_ROOT / ".venv" / ("Scripts" if os.name == "nt" else "bin")
    if repo_venv_bin.is_dir():
        venv_dirs.append(str(repo_venv_bin))
    preferred_dirs = [
        *venv_dirs,
        str(Path.home() / ".local" / "share" / "mise" / "shims"),
        str(Path.home() / ".pyenv" / "shims"),
        "/opt/homebrew/bin",
        "/usr/local/bin",
    ]
    merged: List[str] = []
    seen = set()
    for directory in preferred_dirs:
        if os.path.isdir(directory) and directory not in seen:
            merged.append(directory)
            seen.add(directory)
    for directory in existing_parts:
        if directory not in seen:
            merged.append(directory)
            seen.add(directory)
    env["PATH"] = os.pathsep.join(merged)
    return env


def _is_python311_or_newer(candidate: str, env: Dict[str, str]) -> bool:
    if not candidate or not os.path.isfile(candidate) or not os.access(candidate, os.X_OK):
        return False
    try:
        result = subprocess.run(
            [
                candidate,
                "-c",
                "import sys; raise SystemExit(0 if sys.version_info >= (3, 11) else 1)",
            ],
            env=env,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            timeout=5,
        )
        return result.returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False


def resolve_python311(env: Dict[str, str]) -> str:
    if sys.version_info >= (3, 11):
        return sys.executable
    path_val = env.get("PATH", "")
    raw_candidates = [
        shutil.which("python3", path=path_val),
        shutil.which("python", path=path_val) if os.name == "nt" else None,
        shutil.which("python3.13", path=path_val),
        shutil.which("python3.12", path=path_val),
        shutil.which("python3.11", path=path_val),
        shutil.which("python3.14", path=path_val),
        shutil.which("python3.15", path=path_val),
        str(Path.home() / ".local" / "share" / "mise" / "shims" / "python3"),
        "/opt/homebrew/bin/python3",
        "/usr/local/bin/python3",
    ]
    checked = set()
    for candidate in raw_candidates:
        if not candidate or candidate in checked:
            continue
        checked.add(candidate)
        if _is_python311_or_newer(candidate, env):
            return candidate
    sys.stderr.write("paseo_run.py: Python 3.11+ is required but no matching interpreter was found.\n")
    sys.exit(1)


def resolve_tool(tool_name: str, env: Dict[str, str]) -> str:
    return shutil.which(tool_name, path=env.get("PATH", "")) or tool_name


def exec_or_run(argv: List[str], env: Dict[str, str], cwd: Path = REPO_ROOT) -> None:
    try:
        if os.name != "nt":
            os.chdir(cwd)
            os.execve(argv[0], argv, env)
        sys.exit(subprocess.call(argv, cwd=cwd, env=env))
    except OSError as error:
        sys.stderr.write(f"paseo_run.py: failed to execute {argv[0]!r}: {error}\n")
        sys.exit(127)


def run_sequence(commands: List[List[str]], env: Dict[str, str], cwd: Path = REPO_ROOT) -> int:
    for argv in commands:
        try:
            code = subprocess.call(argv, cwd=cwd, env=env)
        except OSError as error:
            sys.stderr.write(f"paseo_run.py: failed to execute {argv[0]!r}: {error}\n")
            return 127
        if code != 0:
            return code
    return 0


def main() -> int:
    _audit_common.configure_utf8_stdio()
    if len(sys.argv) < 2:
        sys.stderr.write("Usage: paseo_run.py <py|test-wasm|lint|docs-sync|i18n-check|pages-preview> [args...]\n")
        return 2
    env = build_enriched_env()
    action = sys.argv[1]
    if action == "py":
        if len(sys.argv) < 3:
            sys.stderr.write("Usage: paseo_run.py py <script> [args...]\n")
            return 2
        py_bin = resolve_python311(env)
        exec_or_run([py_bin, *sys.argv[2:]], env, cwd=Path.cwd())
        return 0
    if action == "test-wasm":
        node_bin = resolve_tool("node", env)
        return run_sequence(
            [
                [node_bin, str(REPO_ROOT / "tests/test_wasm_runtime.mjs"), str(REPO_ROOT / "build/wasm")],
                [node_bin, str(REPO_ROOT / "tests/test_opfs_vfs.mjs"), str(REPO_ROOT / "build/wasm")],
            ],
            env,
        )
    if action == "lint":
        ruff_bin = resolve_tool("ruff", env)
        mdlint_bin = resolve_tool("markdownlint-cli2", env)
        return run_sequence(
            [
                [ruff_bin, "check", "scripts", "tests", "bindings/python", ".githooks"],
                [mdlint_bin, "**/*.md", "#build/**", "#node_modules/**"],
            ],
            env,
        )
    if action == "docs-sync":
        py_bin = resolve_python311(env)
        return run_sequence(
            [
                [py_bin, str(REPO_ROOT / "scripts/sync_embedded_schemas.py"), "--write"],
                [py_bin, str(REPO_ROOT / "scripts/generate_docs.py"), "--write"],
                [py_bin, str(REPO_ROOT / "scripts/sync_i18n_docs.py"), "--check"],
            ],
            env,
        )
    if action == "i18n-check":
        py_bin = resolve_python311(env)
        return run_sequence(
            [[py_bin, str(REPO_ROOT / "scripts/sync_i18n_docs.py"), "--check"]],
            env,
        )
    if action == "pages-preview":
        py_bin = resolve_python311(env)
        port = env.get("PASEO_PORT") or "4173"
        host = env.get("HOST") or "127.0.0.1"
        url = env.get("PASEO_URL") or f"http://{host}:{port}"
        site_dir = str(REPO_ROOT / "_site")
        wasm_dir = str(REPO_ROOT / "build/wasm")
        build_code = run_sequence(
            [
                [
                    py_bin,
                    str(REPO_ROOT / "scripts/build_pages_site.py"),
                    "--out",
                    site_dir,
                    "--base-url",
                    url,
                    "--wasm-dir",
                    wasm_dir,
                ]
            ],
            env,
        )
        if build_code != 0:
            return build_code
        exec_or_run(
            [py_bin, "-m", "http.server", port, "--bind", host, "--directory", site_dir],
            env,
        )
        return 0
    sys.stderr.write(f"paseo_run.py: unknown action '{action}'\n")
    return 2


if __name__ == "__main__":
    sys.exit(main())
