#!/usr/bin/env python3
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))
import _audit_common  # noqa: E402

DEFAULT_DOCKER_IMAGE = "emscripten/emsdk:7.0.5"
REPO_ROOT = Path(__file__).resolve().parents[1]
EXPORTED_FUNCTIONS = (
    "_gdpm_wasm_abi_version",
    "_gdpm_wasm_core_version",
    "_gdpm_wasm_alloc",
    "_gdpm_wasm_free",
    "_gdpm_wasm_exec",
    "_gdpm_wasm_exec_with_config",
)
EXPORTED_RUNTIME_METHODS = (
    "FS",
    "ccall",
    "cwrap",
    "UTF8ToString",
    "stringToUTF8",
    "lengthBytesUTF8",
)


def parse_core_sources(repo_root: Path = REPO_ROOT) -> tuple[str, ...]:
    cmake_text = (repo_root / "core_cpp" / "CMakeLists.txt").read_text(encoding="utf-8")
    match = re.search(r"set\(GDPM_CORE_SOURCES\s+([^)]+)\)", cmake_text, re.DOTALL)
    if not match:
        raise RuntimeError("Could not parse GDPM_CORE_SOURCES from core_cpp/CMakeLists.txt")
    sources = [f"core_cpp/{item.strip()}" for item in match.group(1).split() if item.strip()]
    sources.append("core_cpp/targets/wasm/wasm_entry.cpp")
    return tuple(sources)


def parse_core_version(repo_root: Path = REPO_ROOT) -> str:
    header_text = (repo_root / "core_cpp" / "src" / "engine.hpp").read_text(encoding="utf-8")
    match = re.search(r'kGdpmVersion\s*=\s*"([^"]+)"', header_text)
    if not match:
        raise RuntimeError("Could not parse kGdpmVersion from core_cpp/src/engine.hpp")
    return match.group(1)


SOURCE_FILES = parse_core_sources(REPO_ROOT)


def compute_sha256(file_path: Path) -> str:
    digest = hashlib.sha256()
    with file_path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


def build_emxx_arguments(
    out_js_arg: str,
    source_files: tuple[str, ...] = SOURCE_FILES,
    emxx_bin: str = "em++",
) -> list[str]:
    exported_fns = "[" + ",".join(f"'{name}'" for name in EXPORTED_FUNCTIONS) + "]"
    exported_runtime = "[" + ",".join(f"'{name}'" for name in EXPORTED_RUNTIME_METHODS) + "]"
    return [
        emxx_bin,
        *source_files,
        "-std=c++20",
        "-O2",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-Icore_cpp/include",
        "-Icore_cpp/src",
        "-Icore_cpp/targets/libgodot_host",
        "-fwasm-exceptions",
        "-sUSE_ZLIB=1",
        "-sMODULARIZE=1",
        "-sEXPORT_NAME=createGdpmModule",
        "-sENVIRONMENT=web,worker,node",
        "-sALLOW_MEMORY_GROWTH=1",
        "-sINITIAL_MEMORY=33554432",
        "-sSTACK_SIZE=524288",
        "-sFORCE_FILESYSTEM=1",
        "-sNO_EXIT_RUNTIME=1",
        f"-sEXPORTED_FUNCTIONS={exported_fns}",
        f"-sEXPORTED_RUNTIME_METHODS={exported_runtime}",
        "-o",
        out_js_arg,
    ]


def resolve_emxx_binary() -> str | None:
    if os.name == "nt":
        hit = shutil.which("em++.bat")
        if hit:
            return hit
    return shutil.which("em++")


def resolve_backend(requested: str) -> str:
    if requested != "auto":
        return requested
    if resolve_emxx_binary():
        return "native"
    if shutil.which("docker"):
        return "docker"
    raise RuntimeError("Neither em++ nor docker is available to build gdpm.wasm")


def verify_output(out_dir: Path, repo_root: Path = REPO_ROOT) -> dict[str, object]:
    wasm_path = out_dir / "gdpm.wasm"
    js_path = out_dir / "gdpm.js"
    if not wasm_path.is_file() or not js_path.is_file():
        raise RuntimeError(f"Expected gdpm.wasm and gdpm.js in {out_dir}")
    wasm_bytes = wasm_path.read_bytes()
    if len(wasm_bytes) < 32768 or wasm_bytes[:8] != _audit_common.WASM_MAGIC:
        raise RuntimeError(f"Invalid WASM artifact at {wasm_path}")
    wasm_path_hit = _audit_common.PERSONAL_PATH_PATTERN.search(wasm_bytes.decode("latin-1", errors="ignore"))
    if wasm_path_hit:
        raise RuntimeError(f"Personal path leaked in generated gdpm.wasm: {wasm_path_hit.group(0)}")
    js_text = js_path.read_text(encoding="utf-8", errors="replace")
    path_hit = _audit_common.PERSONAL_PATH_PATTERN.search(js_text)
    if path_hit:
        raise RuntimeError(f"Personal path leaked in generated gdpm.js: {path_hit.group(0)}")
    manifest: dict[str, object] = {
        "abi_version": 1,
        "core_version": parse_core_version(repo_root),
        "wasm_file": "gdpm.wasm",
        "js_file": "gdpm.js",
        "wasm_bytes": len(wasm_bytes),
        "js_bytes": js_path.stat().st_size,
        "wasm_sha256": compute_sha256(wasm_path),
        "js_sha256": compute_sha256(js_path),
        "exports": [name.lstrip("_") for name in EXPORTED_FUNCTIONS],
        "runtime_methods": list(EXPORTED_RUNTIME_METHODS),
    }
    (out_dir / "manifest.json").write_text(
        json.dumps(manifest, indent=2, sort_keys=True) + "\n",
        encoding="utf-8",
        newline="\n",
    )
    return manifest


def _format_bind_mount(source_path: Path, target_path: str) -> str:
    raw_source = str(source_path)
    if any(ch in raw_source for ch in (",", '"', "\n", "\r")):
        raw_source = '"' + raw_source.replace('"', '""') + '"'
    return f"type=bind,source={raw_source},target={target_path}"


def run_build(repo_root: Path, out_dir: Path, backend: str, docker_image: str) -> dict[str, object]:
    repo_root = repo_root.resolve()
    out_dir = out_dir.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    source_files = parse_core_sources(repo_root)
    selected_backend = resolve_backend(backend)
    if selected_backend == "native":
        emxx_bin = resolve_emxx_binary() or "em++"
        cmd = build_emxx_arguments(str(out_dir / "gdpm.js"), source_files=source_files, emxx_bin=emxx_bin)
        proc = subprocess.run(cmd, cwd=repo_root, timeout=600)
    else:
        try:
            rel_out = out_dir.relative_to(repo_root)
            out_js_in_container = f"/work/{rel_out.as_posix()}/gdpm.js"
            extra_mounts: list[str] = []
        except ValueError:
            out_js_in_container = "/out/gdpm.js"
            extra_mounts = ["--mount", _format_bind_mount(out_dir, "/out")]
        user_args: list[str] = []
        if hasattr(os, "getuid") and hasattr(os, "getgid"):
            user_args = ["-u", f"{os.getuid()}:{os.getgid()}"]
        cmd = [
            "docker",
            "run",
            "--rm",
            *user_args,
            "-e",
            "EM_CACHE=/tmp/emcache",
            "-e",
            "HOME=/tmp",
            "--mount",
            _format_bind_mount(repo_root, "/work"),
            *extra_mounts,
            "-w",
            "/work",
            docker_image,
            *build_emxx_arguments(out_js_in_container, source_files=source_files, emxx_bin="em++"),
        ]
        proc = subprocess.run(cmd, cwd=repo_root, timeout=600)
    if proc.returncode != 0:
        raise RuntimeError(f"WASM build failed with exit code {proc.returncode}")
    return verify_output(out_dir, repo_root=repo_root)


def parse_arguments() -> argparse.Namespace:
    repo_default = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description="Compile core_cpp to single-threaded browser/worker/node WASM.")
    parser.add_argument("--repo", type=Path, default=repo_default, help="Repository root directory.")
    parser.add_argument("--out", type=Path, default=repo_default / "build" / "wasm", help="Output directory.")
    parser.add_argument("--backend", choices=("auto", "native", "docker"), default="auto", help="Emscripten backend.")
    parser.add_argument("--docker-image", default=DEFAULT_DOCKER_IMAGE, help="Docker image for emsdk backend.")
    return parser.parse_args()


def main() -> int:
    _audit_common.configure_utf8_stdio()
    arguments = parse_arguments()
    manifest = run_build(arguments.repo, arguments.out, arguments.backend, arguments.docker_image)
    print(
        f"[PASS] Built gdpm.wasm ({manifest['wasm_bytes']} bytes, sha256={str(manifest['wasm_sha256'])[:12]}) "
        f"and gdpm.js ({manifest['js_bytes']} bytes) at {arguments.out.resolve()}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
