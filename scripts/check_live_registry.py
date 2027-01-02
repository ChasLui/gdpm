#!/usr/bin/env python3
import argparse
import json
import sys
import tempfile
import urllib.request
from pathlib import Path
import subprocess

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))
import _audit_common  # noqa: E402

DEFAULT_INDEX_URL = "https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json"


def run_gdpm(gdpm_bin: Path, args: list[str], env=None) -> tuple[int, dict, str]:
    proc = subprocess.run(
        [str(gdpm_bin), *args],
        env=env,
        stdin=subprocess.DEVNULL,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=120,
    )
    try:
        envelope = json.loads(proc.stdout)
    except json.JSONDecodeError:
        envelope = {}
    return proc.returncode, envelope, proc.stderr.strip()


def parse_args() -> argparse.Namespace:
    repo_root = Path(__file__).resolve().parents[1]
    default_bin = repo_root / "build" / ("gdpm.exe" if sys.platform == "win32" else "gdpm")
    parser = argparse.ArgumentParser(description="Live contract check against gdpm-registry index.json.")
    parser.add_argument("--url", default=DEFAULT_INDEX_URL)
    parser.add_argument("--gdpm-bin", type=Path, default=default_bin)
    parser.add_argument("--sample-pkg", default="debug_menu")
    parser.add_argument("--skip-install", action="store_true")
    return parser.parse_args()


def main() -> int:
    _audit_common.configure_utf8_stdio()
    args = parse_args()
    gdpm_bin = args.gdpm_bin.resolve()
    if not gdpm_bin.is_file():
        print(f"[live-registry] ERROR: gdpm binary not found: {gdpm_bin}", file=sys.stderr)
        return 1

    with tempfile.TemporaryDirectory(prefix="gdpm_live_reg_") as tmp:
        tmp_dir = Path(tmp)
        index_path = tmp_dir / "index.json"
        req = urllib.request.Request(args.url, headers={"Accept": "application/json", "User-Agent": "gdpm-live-smoke/1"})
        with urllib.request.urlopen(req, timeout=20) as resp:
            raw = resp.read()
        index_path.write_bytes(raw)
        data = json.loads(raw.decode("utf-8"))
        packages = data.get("packages", {})
        details = data.get("package_details", {})
        if not isinstance(packages, dict) or not packages:
            print("[live-registry] ERROR: index.json contains no packages", file=sys.stderr)
            return 1

        rc, env, err = run_gdpm(gdpm_bin, ["validate", str(index_path), "--schema", "registry-index", "--json"])
        if rc != 0 or not env.get("ok"):
            print(f"[live-registry] ERROR: registry-index validation failed: {env or err}", file=sys.stderr)
            return 1

        pkg_dir = tmp_dir / "pkg_details"
        pkg_dir.mkdir()
        for name, detail in details.items():
            target = pkg_dir / f"{name}.json"
            target.write_text(json.dumps(detail), encoding="utf-8")
            rc_p, env_p, err_p = run_gdpm(gdpm_bin, ["validate", str(target), "--schema", "registry-package", "--json"])
            if rc_p != 0 or not env_p.get("ok"):
                print(f"[live-registry] ERROR: registry-package failed for '{name}': {env_p or err_p}", file=sys.stderr)
                return 1

        proj_dir = tmp_dir / "proj"
        proj_dir.mkdir()
        store_dir = tmp_dir / "store"
        file_reg_url = index_path.as_uri()
        manifest = {
            "name": "live-registry-smoke",
            "version": "0.1.0",
            "godot_version": ">=4.4.0 <5.0.0",
            "engine_flavor": "standard",
            "install_root": "res://addons",
            "registries": {"default": file_reg_url},
            "dependencies": {},
            "dev_dependencies": {},
            "overrides": {},
        }
        manifest_path = proj_dir / "godot.json"
        manifest_path.write_text(json.dumps(manifest), encoding="utf-8")

        rc_tag, env_tag, err_tag = run_gdpm(gdpm_bin, ["--project", str(proj_dir), "search", "--tag", "3d", "--limit", "100", "--json"])
        tag_hits = (env_tag.get("data") or {}).get("results", [])
        if rc_tag != 0 or not tag_hits:
            print(f"[live-registry] ERROR: search --tag 3d failed: {env_tag or err_tag}", file=sys.stderr)
            return 1

        rc_src, env_src, err_src = run_gdpm(gdpm_bin, ["--project", str(proj_dir), "search", "--source", "asset_store", "--limit", "100", "--json"])
        src_hits = (env_src.get("data") or {}).get("results", [])
        if rc_src != 0 or not src_hits:
            print(f"[live-registry] ERROR: search --source asset_store failed: {env_src or err_src}", file=sys.stderr)
            return 1

        manifest["dependencies"] = {
            name: {"source": "registry", "version": f"^{meta['latest']}"}
            for name, meta in packages.items()
        }
        manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
        rc_plan, env_plan, err_plan = run_gdpm(gdpm_bin, ["--project", str(proj_dir), "plan", "--json"])
        ops = (env_plan.get("data") or {}).get("operations", [])
        if rc_plan != 0 or not env_plan.get("ok") or len(ops) != len(packages):
            print(f"[live-registry] ERROR: full plan failed ({len(ops)}/{len(packages)}): {env_plan or err_plan}", file=sys.stderr)
            return 1

        installed_files = 0
        if not args.skip_install:
            sample = args.sample_pkg
            if sample not in packages:
                print(f"[live-registry] ERROR: sample pkg '{sample}' missing from index", file=sys.stderr)
                return 1
            sample_ver = packages[sample]["latest"]
            manifest["registries"]["default"] = args.url
            manifest["dependencies"] = {sample: {"source": "registry", "version": f"^{sample_ver}"}}
            manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
            rc_inst, env_inst, err_inst = run_gdpm(
                gdpm_bin,
                ["--project", str(proj_dir), "--store-dir", str(store_dir), "install", "--json"],
            )
            if rc_inst != 0 or not env_inst.get("ok"):
                print(f"[live-registry] ERROR: live install '{sample}' failed: {env_inst or err_inst}", file=sys.stderr)
                return 1
            lock_path = proj_dir / "godot-lock.json"
            rc_lk, env_lk, err_lk = run_gdpm(gdpm_bin, ["validate", str(lock_path), "--schema", "lock", "--json"])
            if rc_lk != 0 or not env_lk.get("ok"):
                print(f"[live-registry] ERROR: lockfile validation failed: {env_lk or err_lk}", file=sys.stderr)
                return 1
            sample_dir = proj_dir / "addons" / sample
            installed_files = sum(1 for p in sample_dir.rglob("*") if p.is_file())
            if installed_files == 0:
                print(f"[live-registry] ERROR: sample pkg '{sample}' extracted 0 files", file=sys.stderr)
                return 1

        print(
            f"[PASS] Live registry smoke passed: {len(packages)} packages validated, "
            f"{len(tag_hits)} tag=3d hits, {len(src_hits)} asset_store hits, "
            f"{len(ops)}/{len(packages)} planned"
            + ("" if args.skip_install else f", {args.sample_pkg} installed ({installed_files} files)")
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
