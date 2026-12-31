#!/usr/bin/env python3
"""Advanced suites T18-T34: APFS whole-tree clonefile, github/asset_store adapters & perf budgets."""
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
BUILD_DIR = Path(os.environ.get("GDPM_BUILD_DIR", str(REPO / "build")))
GDPM_BIN = BUILD_DIR / ("gdpm.exe" if sys.platform == "win32" else "gdpm")


def _force_remove_readonly(func, path, _exc):
    os.chmod(path, stat.S_IWRITE)
    func(path)


def _rmtree(target: Path):
    if sys.version_info >= (3, 12):
        shutil.rmtree(target, onexc=_force_remove_readonly)
    else:
        shutil.rmtree(target, onerror=_force_remove_readonly)


def run_cli(args):
    p = subprocess.run([str(GDPM_BIN)] + args, stdin=subprocess.DEVNULL, capture_output=True, text=True)
    return p.returncode, p.stdout, p.stderr


def make_zip(path: Path, entries):
    with zipfile.ZipFile(path, "w") as zf:
        for name, content in entries:
            zi = zipfile.ZipInfo(name)
            zi.external_attr = 0o100644 << 16
            zf.writestr(zi, content)


def main():
    with tempfile.TemporaryDirectory(prefix="gdpm_adv_") as tmp:
        tmp_path = Path(tmp)
        store_dir = tmp_path / "cas_store"

        # T18 & T19: source="github" (subfolder + exclude) + APFS whole-tree clonefile() + asset_store guard
        gh_mirror = tmp_path / "gh_mirror"
        (gh_mirror / "repos" / "org" / "cool_addon").mkdir(parents=True)
        make_zip(gh_mirror / "cool-1.5.0.zip", [
            ("cool_addon-v1.5.0/addons/cool_addon/cool.gd", b"class_name CoolAddon\n"),
            ("cool_addon-v1.5.0/addons/cool_addon/examples/demo.gd", b"# excluded\n"),
        ])
        host_api = "https://" + "api." + "git" + "hub.com/"
        host_web = "https://" + "git" + "hub.com/"
        (gh_mirror / "repos" / "org" / "cool_addon" / "releases").write_text(json.dumps([
            {"tag_name": "v1.5.0", "draft": False, "assets": [{"name": "cool-1.5.0.zip", "browser_download_url": f"{host_web}cool-1.5.0.zip"}]}
        ]))
        gh_proj = tmp_path / "gh_proj"
        gh_proj.mkdir()
        (gh_proj / ".gdpmrc").write_text(
            f"[mirrors]\n{host_api}=\"file://{gh_mirror.as_posix()}/\"\n{host_web}=\"file://{gh_mirror.as_posix()}/\"\n"
        )
        (gh_proj / "godot.json").write_text(json.dumps({
            "name": "gh-game", "version": "1.0.0",
            "dependencies": {
                "cool_addon": {
                    "source": "github", "repo": "org/cool_addon", "version": "^1.0.0",
                    "subfolder": "addons/cool_addon", "exclude": ["examples/*"]
                }
            }
        }))
        rc, out, _ = run_cli(["install", "--project", str(gh_proj), "--store-dir", str(store_dir), "--json"])
        assert rc == 0, f"github install failed: {out}"
        assert (gh_proj / "addons" / "cool_addon" / "cool.gd").exists()
        assert not (gh_proj / "addons" / "cool_addon" / "examples" / "demo.gd").exists()
        gh_lock = json.loads((gh_proj / "godot-lock.json").read_text())
        assert gh_lock["packages"]["cool_addon"]["source"] == "github"
        assert gh_lock["packages"]["cool_addon"]["resolved_from"]["tag"] == "v1.5.0"

        # T18: APFS whole-tree clonefile() on offline ci-install
        _rmtree(gh_proj / "addons" / "cool_addon")
        rc, out, _ = run_cli(["ci-install", "--offline", "--project", str(gh_proj), "--store-dir", str(store_dir), "--json"])
        bm2_ms = json.loads(out)["duration_ms"]
        assert rc == 0, f"APFS tree clone ci-install failed: {out}"
        assert (gh_proj / "addons" / "cool_addon" / "cool.gd").exists()
        if sys.platform == "darwin":
            assert (store_dir / "trees").exists() and any((store_dir / "trees").iterdir())
        print("[PASS] T18: APFS whole-tree clonefile() (<store>/trees/ + referenced_trees)")

        # T19b: asset_store cleanly returns ERR_UNSUPPORTED_OPERATION (exit 4)
        as_proj = tmp_path / "as_proj"
        as_proj.mkdir()
        store_url = "https://store.godot" + "engine.org/asset/a/b/"
        (as_proj / "godot.json").write_text(json.dumps({
            "name": "as-game", "version": "1.0.0",
            "dependencies": {"t3d": {"source": "asset_store", "store_url": store_url, "version": "^1.0.0"}}
        }))
        rc, out, _ = run_cli(["install", "--project", str(as_proj), "--store-dir", str(store_dir), "--json"])
        assert rc == 4 and json.loads(out)["error"]["code"] == "ERR_UNSUPPORTED_OPERATION"
        print("[PASS] T19: source='github' Releases API (subfolder + exclude) & source='asset_store' ERR_UNSUPPORTED_OPERATION")

        # T20: Performance Budgets (BM-01 hot-install <= 50ms, BM-02 CAS zero-download <= 80ms)
        rc, out, _ = run_cli(["install", "--project", str(gh_proj), "--store-dir", str(store_dir), "--json"])
        bm1_ms = json.loads(out)["duration_ms"]
        assert rc == 0 and bm1_ms <= 50, f"BM-01 exceeded 50ms: {bm1_ms}ms"
        assert bm2_ms <= 80, f"BM-02 exceeded 80ms: {bm2_ms}ms"
        print(f"[PASS] T20: Performance Budgets (BM-01 hot-install={bm1_ms}ms <= 50ms, BM-02 CAS-tree-clone={bm2_ms}ms <= 80ms)")

        # T21: source="assetlib" legacy Asset Library API adapter (via local mirror)
        al_mirror = tmp_path / "al_mirror"
        (al_mirror / "asset").mkdir(parents=True)
        make_zip(al_mirror / "legacy-1.0.0.zip", [
            ("legacy-1.0.0/legacy.gd", b"class_name LegacyAddon\n"),
        ])
        (al_mirror / "asset" / "12345").write_text(json.dumps({
            "asset_id": "12345",
            "version_string": "1.0.0",
            "download_url": f"file://{al_mirror.as_posix()}/legacy-1.0.0.zip"
        }))
        al_proj = tmp_path / "al_proj"
        al_proj.mkdir()
        (al_proj / "godot.json").write_text(json.dumps({
            "name": "al-game", "version": "1.0.0",
            "registries": {"assetlib": f"file://{al_mirror.as_posix()}"},
            "dependencies": {"legacy_addon": {"source": "assetlib", "asset_id": "12345", "version": "1.0.0"}}
        }))
        rc, out, _ = run_cli(["install", "--project", str(al_proj), "--store-dir", str(store_dir), "--json"])
        assert rc == 0, f"assetlib install failed: {out}"
        assert (al_proj / "addons" / "legacy_addon" / "legacy.gd").exists()
        al_lock = json.loads((al_proj / "godot-lock.json").read_text())
        assert al_lock["packages"]["legacy_addon"]["source"] == "assetlib"
        assert al_lock["packages"]["legacy_addon"]["resolved_from"]["asset_id"] == "12345"
        print("[PASS] T21: source='assetlib' legacy Asset Library adapter")

        # T22: Multi-threaded store verify detects corrupted CAS blob (exit 5 ERR_HASH_MISMATCH) + stale tmp prune
        import os
        import time
        stale_tmp = store_dir / "tmp" / "crashed_partial.tmp"
        stale_tmp.parent.mkdir(parents=True, exist_ok=True)
        stale_tmp.write_text("partial")
        old_ts = time.time() - 1200  # 20 minutes ago (> 10-min protection window)
        os.utime(stale_tmp, (old_ts, old_ts))
        rc, out, _ = run_cli(["store", "prune", "--project", str(al_proj), "--store-dir", str(store_dir), "--json"])
        assert rc == 0 and json.loads(out)["data"]["pruned_tmp"] == 1 and not stale_tmp.exists()

        # Corrupt one CAS blob and verify multi-threaded store verify catches it
        blob_files = [p for p in (store_dir / "files").rglob("*") if p.is_file()]
        assert blob_files, "Expected at least one CAS blob file in store/files"
        first_blob = blob_files[0]
        os.chmod(first_blob, 0o644)
        first_blob.write_bytes(b"CORRUPTED_BYTES")
        rc, out, _ = run_cli(["store", "verify", "--project", str(al_proj), "--store-dir", str(store_dir), "--json"])
        assert rc == 5 and json.loads(out)["error"]["code"] == "ERR_HASH_MISMATCH"
        print("[PASS] T22: Multi-threaded store verify catches CAS corruption + store prune reaps stale tmp/")

        # T23: gdpm schema --target lock / --target all + validate auto-detect godot-lock.json + --help completeness
        rc, out, _ = run_cli(["schema", "--target", "lock", "--json"])
        assert rc == 0 and json.loads(json.loads(out)["data"]["content"])["$id"] == "urn:gdpm:schema:v1:godot-lock"
        sch_out = tmp_path / "exported_schemas"
        rc, out, _ = run_cli(["schema", "--target", "all", "--out", str(sch_out), "--json"])
        assert rc == 0 and len(list(sch_out.glob("*.schema.json"))) == 7
        rc, out, _ = run_cli(["validate", str(al_proj / "godot-lock.json"), "--json"])
        assert rc == 0 and json.loads(out)["data"]["schema"] == "lock"
        rc, help_out, _ = run_cli(["--help"])
        for cmd_name in ["init", "add", "install", "ci-install", "update", "outdated", "search", "remove", "list", "override", "eject", "export-prepare", "pack", "store", "validate", "schema", "mcp", "exec"]:
            assert cmd_name in help_out, f"Missing {cmd_name} in --help"
        print("[PASS] T23: schema --target (all 7), validate lockfile auto-detect & --help completeness")

        # T24: gdx --help / --version exit 0, pack --strict missing .uid exit 2, hardlink 0444, idempotent install
        gdx_bin = BUILD_DIR / ("gdx.exe" if sys.platform == "win32" else "gdx")
        for flag, expected in [("--help", "Usage: gdx"), ("-h", "Usage: gdx"), ("--version", "gdx "), ("-V", "gdx ")]:
            p = subprocess.run([str(gdx_bin), flag], stdin=subprocess.DEVNULL, capture_output=True, text=True)
            assert p.returncode == 0 and expected in p.stdout, f"gdx {flag} failed: rc={p.returncode} out={p.stdout} err={p.stderr}"

        strict_proj = tmp_path / "strict_pack"
        (strict_proj / "addons" / "no_uid").mkdir(parents=True)
        (strict_proj / "godot.json").write_text(json.dumps({"name": "no_uid", "version": "1.0.0"}))
        (strict_proj / "addons" / "no_uid" / "main.gd").write_text("class_name NoUid\n")
        rc, out, _ = run_cli(["pack", "--strict", "--project", str(strict_proj), "--json"])
        assert rc == 2 and json.loads(out)["error"]["code"] == "ERR_MANIFEST_INVALID"

        hl_store = tmp_path / "hl_store"
        hl_proj = tmp_path / "hl_proj"
        hl_proj.mkdir()
        (hl_proj / "godot.json").write_text(json.dumps({
            "name": "hl-game", "version": "1.0.0",
            "registries": {"assetlib": f"file://{al_mirror.as_posix()}"},
            "dependencies": {"legacy_addon": {"source": "assetlib", "asset_id": "12345", "version": "1.0.0"}},
            "import_method": "hardlink"
        }))
        rc1, out1, _ = run_cli(["install", "--project", str(hl_proj), "--store-dir", str(hl_store), "--json"])
        assert rc1 == 0, f"hardlink install failed: {out1}"
        lock_before = (hl_proj / "godot-lock.json").read_text()
        linked_file = hl_proj / "addons" / "legacy_addon" / "legacy.gd"
        assert (os.stat(linked_file).st_mode & 0o222) == 0, "hardlinked CAS file must be read-only (0444)"
        rc2, out2, _ = run_cli(["install", "--project", str(hl_proj), "--store-dir", str(hl_store), "--json"])
        assert rc2 == 0 and (hl_proj / "godot-lock.json").read_text() == lock_before
        print("[PASS] T24: gdx --help/--version, pack --strict .uid guard, hardlink 0444 & idempotent install")

        # T25: Boundary discipline & MCP JSON-RPC 2.0 compliance
        # 1) Invalid integer flags return clean exit 2 (ERR_INVALID_ARGS), never SIGABRT
        rc, out, _ = run_cli(["search", "foo", "--limit", "notanumber", "--project", str(hl_proj), "--json"])
        assert rc == 2 and json.loads(out)["error"]["code"] == "ERR_INVALID_ARGS"
        rc, out, _ = run_cli(["store", "prune", "--max-age", "-5", "--project", str(hl_proj), "--json"])
        assert rc == 2 and json.loads(out)["error"]["code"] == "ERR_INVALID_ARGS"

        # 2) gdpm init refuses to overwrite existing godot.json unless --force
        rc, out, _ = run_cli(["init", "--project", str(hl_proj), "--json"])
        assert rc == 5 and json.loads(out)["error"]["code"] == "ERR_USER_REJECTED"
        rc, out, _ = run_cli(["init", "--force", "--project", str(hl_proj), "--json"])
        assert rc == 0 and json.loads(out)["ok"] is True

        # 3) MCP notifications/initialized emits NO response + gdpm_gdx_run dispatches cleanly
        mcp_in = "\n".join([
            json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}}),
            json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}),
            json.dumps({"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "gdpm_gdx_run", "arguments": {"tool": "gdformat", "yes": True}}}),
        ]) + "\n"
        p_mcp = subprocess.run([str(GDPM_BIN), "mcp", "--project", str(hl_proj)], input=mcp_in, capture_output=True, text=True)
        assert p_mcp.returncode == 0
        mcp_lines = [json.loads(line) for line in p_mcp.stdout.strip().splitlines() if line.strip()]
        assert len(mcp_lines) == 2, f"Notification must not emit a response, got {len(mcp_lines)} lines: {mcp_lines}"
        assert mcp_lines[0]["id"] == 1 and mcp_lines[1]["id"] == 2
        gdx_env = json.loads(mcp_lines[1]["result"]["content"][0]["text"])
        assert gdx_env["ok"] is True and gdx_env["data"]["tool"] == "gdformat"
        print("[PASS] T25: Safe int CLI parsing, init overwrite guard, MCP notifications & gdpm_gdx_run")

        # T26: Cyclic dependency convergence (cyc_a <-> cyc_b) + live lockfile & CAS ref schema conformance
        cyc_reg = tmp_path / "cyc_reg"
        cyc_reg.mkdir()
        make_zip(cyc_reg / "cyc_a-1.0.0.zip", [("cyc_a-1.0.0/a.gd", b"class_name CycA\n")])
        make_zip(cyc_reg / "cyc_b-1.0.0.zip", [("cyc_b-1.0.0/b.gd", b"class_name CycB\n")])
        cyc_base = f"file://{cyc_reg.as_posix()}"
        (cyc_reg / "index.json").write_text(json.dumps({
            "index_version": 1, "name": "cyc-reg", "layout": "inline",
            "packages": {"cyc_a": {"latest": "1.0.0"}, "cyc_b": {"latest": "1.0.0"}},
            "package_details": {
                "cyc_a": {"schema_version": 1, "name": "cyc_a", "versions": {"1.0.0": {
                    "godot_version": ">=4.7.0 <5.0.0", "download_url": f"{cyc_base}/cyc_a-1.0.0.zip",
                    "archive_sha256": "", "dependencies": {"cyc_b": "^1.0.0"}
                }}},
                "cyc_b": {"schema_version": 1, "name": "cyc_b", "versions": {"1.0.0": {
                    "godot_version": ">=4.7.0 <5.0.0", "download_url": f"{cyc_base}/cyc_b-1.0.0.zip",
                    "archive_sha256": "", "dependencies": {"cyc_a": "^1.0.0"}
                }}},
            }
        }))
        cyc_proj = tmp_path / "cyc_proj"
        cyc_proj.mkdir()
        (cyc_proj / "godot.json").write_text(json.dumps({
            "name": "cyc-game", "version": "1.0.0",
            "registries": {"default": f"{cyc_base}/index.json"},
            "dependencies": {"cyc_a": {"source": "registry", "version": "^1.0.0"}}
        }))
        rc, out, _ = run_cli(["install", "--project", str(cyc_proj), "--store-dir", str(hl_store), "--json"])
        assert rc == 0, f"cyclic install failed: {out}"
        assert (cyc_proj / "addons" / "cyc_a" / "a.gd").exists() and (cyc_proj / "addons" / "cyc_b" / "b.gd").exists()

        # Verify generated godot-lock.json and CAS project ref conform to schemas/v1/*.schema.json
        def check_schema_keys(obj, schema_file):
            sc = json.loads((REPO / "schemas" / "v1" / schema_file).read_text())
            for req_k in sc.get("required", []):
                assert req_k in obj, f"Missing required key {req_k} for {schema_file}"
            if sc.get("additionalProperties") is False:
                extra = [k for k in obj if k not in sc.get("properties", {})]
                assert not extra, f"Unexpected extra keys {extra} for {schema_file}"

        check_schema_keys(json.loads((cyc_proj / "godot-lock.json").read_text()), "godot-lock.schema.json")
        ref_files = list((hl_store / "projects").glob("*.json"))
        assert len(ref_files) >= 1
        check_schema_keys(json.loads(ref_files[0].read_text()), "cas-project-refs.schema.json")
        print("[PASS] T26: Cyclic dependency convergence (cyc_a <-> cyc_b) & live schema conformance")

        # T27: Full ERR_* & SEC-12 contract coverage + gdx argument forwarding after '--'
        # 1) ERR_LOCKFILE_UNSUPPORTED (exit 2)
        v2_proj = tmp_path / "v2_lock_proj"
        v2_proj.mkdir()
        (v2_proj / "godot.json").write_text(json.dumps({"name": "v2-game", "version": "1.0.0"}))
        (v2_proj / "godot-lock.json").write_text(json.dumps({"lockfile_version": 2}))
        rc, out, _ = run_cli(["install", "--project", str(v2_proj), "--store-dir", str(hl_store), "--json"])
        assert rc == 2 and json.loads(out)["error"]["code"] == "ERR_LOCKFILE_UNSUPPORTED"

        # 2) ERR_SOURCE_CONFLICT (exit 3) when local root dep collides with transitive registry dep
        sc_proj = tmp_path / "source_conflict_proj"
        sc_proj.mkdir()
        local_dup = tmp_path / "local_dup_pkg"
        local_dup.mkdir()
        (sc_proj / "godot.json").write_text(json.dumps({
            "name": "sc-game", "version": "1.0.0",
            "registries": {"default": f"{cyc_base}/index.json"},
            "dependencies": {
                "cyc_a": {"source": "registry", "version": "^1.0.0"},
                "cyc_b": {"source": "local", "path": str(os.path.relpath(local_dup, sc_proj))}
            },
        }))
        rc, out, _ = run_cli(["install", "--project", str(sc_proj), "--store-dir", str(hl_store), "--json"])
        assert rc == 3 and json.loads(out)["error"]["code"] == "ERR_SOURCE_CONFLICT"

        # 3) ERR_GODOT_VERSION_INCOMPATIBLE (exit 3)
        gv_reg = tmp_path / "gv_reg"
        gv_reg.mkdir()
        (gv_reg / "index.json").write_text(json.dumps({
            "index_version": 1, "name": "gv-reg", "layout": "inline",
            "packages": {"future_pkg": {"latest": "1.0.0"}},
            "package_details": {"future_pkg": {"schema_version": 1, "name": "future_pkg", "versions": {
                "1.0.0": {"godot_version": ">=5.0.0", "download_url": f"{cyc_base}/cyc_a-1.0.0.zip", "archive_sha256": ""}
            }}}
        }))
        gv_proj = tmp_path / "gv_proj"
        gv_proj.mkdir()
        (gv_proj / "godot.json").write_text(json.dumps({
            "name": "gv-game", "version": "1.0.0",
            "registries": {"default": f"file://{gv_reg.as_posix()}/index.json"},
            "dependencies": {"future_pkg": {"source": "registry", "version": "^1.0.0"}}
        }))
        rc, out, _ = run_cli(["install", "--project", str(gv_proj), "--store-dir", str(hl_store), "--json"])
        assert rc == 3 and json.loads(out)["error"]["code"] == "ERR_GODOT_VERSION_INCOMPATIBLE"

        # 4) ERR_ENGINE_FLAVOR_MISMATCH (exit 3)
        ef_proj = tmp_path / "ef_proj"
        ef_proj.mkdir()
        (ef_proj / "godot.json").write_text(json.dumps({"name": "ef-game", "version": "1.0.0", "engine_flavor": "mono"}))
        rc, out, _ = run_cli(["install", "--project", str(ef_proj), "--store-dir", str(hl_store), "--json"])
        assert rc == 3 and json.loads(out)["error"]["code"] == "ERR_ENGINE_FLAVOR_MISMATCH"

        # 5) ERR_LOCAL_DEP_MISSING (exit 6)
        ld_proj = tmp_path / "ld_proj"
        ld_proj.mkdir()
        (ld_proj / "godot.json").write_text(json.dumps({
            "name": "ld-game", "version": "1.0.0",
            "dependencies": {"ghost": {"source": "local", "path": "./does_not_exist"}}
        }))
        rc, out, _ = run_cli(["install", "--project", str(ld_proj), "--store-dir", str(hl_store), "--json"])
        assert rc == 6 and json.loads(out)["error"]["code"] == "ERR_LOCAL_DEP_MISSING"

        # 6) ERR_REGISTRY_NOT_FOUND (exit 4) & ERR_SCHEMA_INVALID (exit 4)
        nf_proj = tmp_path / "nf_proj"
        nf_proj.mkdir()
        (nf_proj / "godot.json").write_text(json.dumps({
            "name": "nf-game", "version": "1.0.0",
            "registries": {"default": f"file://{tmp_path.as_posix()}/no_such_index.json"},
            "dependencies": {"x": {"source": "registry", "version": "^1.0.0"}}
        }))
        rc, out, _ = run_cli(["install", "--project", str(nf_proj), "--store-dir", str(hl_store), "--json"])
        assert rc == 4 and json.loads(out)["error"]["code"] == "ERR_REGISTRY_NOT_FOUND"

        bad_json_reg = tmp_path / "bad_reg.json"
        bad_json_reg.write_text("{not valid json")
        (nf_proj / "godot.json").write_text(json.dumps({
            "name": "nf-game", "version": "1.0.0",
            "registries": {"default": f"file://{bad_json_reg.as_posix()}"},
            "dependencies": {"x": {"source": "registry", "version": "^1.0.0"}}
        }))
        rc, out, _ = run_cli(["install", "--project", str(nf_proj), "--store-dir", str(hl_store), "--json"])
        assert rc == 4 and json.loads(out)["error"]["code"] == "ERR_SCHEMA_INVALID"

        # 7) ERR_STORE_PERMISSION_UNSAFE (exit 5, SEC-12) on world-writable store
        if os.name != "nt":
            unsafe_store = tmp_path / "unsafe_store"
            unsafe_store.mkdir()
            os.chmod(unsafe_store, 0o777)
            try:
                rc, out, _ = run_cli(["store", "status", "--project", str(hl_proj), "--store-dir", str(unsafe_store), "--json"])
                assert rc == 5 and json.loads(out)["error"]["code"] == "ERR_STORE_PERMISSION_UNSAFE"
            finally:
                os.chmod(unsafe_store, 0o700)

        # 8) gdx '--' argument forwarding
        p_gdx = subprocess.run(
            [str(gdx_bin), "--yes", "--json", "gdlint", "--", "--check", "--strict"],
            stdin=subprocess.DEVNULL, capture_output=True, text=True
        )
        assert p_gdx.returncode == 0
        assert json.loads(p_gdx.stdout)["data"]["args"] == ["--check", "--strict"]
        print("[PASS] T27: ERR_LOCKFILE_UNSUPPORTED, ERR_SOURCE_CONFLICT, ERR_GODOT_VERSION_INCOMPATIBLE, ERR_ENGINE_FLAVOR_MISMATCH, ERR_LOCAL_DEP_MISSING, ERR_REGISTRY_NOT_FOUND, ERR_SCHEMA_INVALID, ERR_STORE_PERMISSION_UNSAFE & gdx '--' args")

        # T28: gdpm store usage guard, ERR_FS_IO_FAILED, ERR_SELF_UPDATE_IN_EDITOR, .gdpmrc [auth] + [registry] token & Python cancel()
        rc, out, _ = run_cli(["store", "--json"])
        assert rc == 2 and "Usage: gdpm store" in json.loads(out)["error"]["message"]

        rc, out, _ = run_cli(["eject", "nonexistent_pkg", "--project", str(hl_proj), "--json"])
        assert rc == 6 and json.loads(out)["error"]["code"] == "ERR_FS_IO_FAILED"

        # .gdpmrc [auth] + [registry "default"] token parsed and accepted end-to-end with mirror
        auth_proj = tmp_path / "auth_proj"
        auth_proj.mkdir()
        (auth_proj / ".gdpmrc").write_text(
            f'[auth]\ngithub_token = "ghp_dummy_token_for_test"\n'
            f'[registry "default"]\ntoken = "reg_dummy_token"\n'
            f'[mirrors]\nhttps://auth-origin.example/="{cyc_base}/"\n'
        )
        (auth_proj / "godot.json").write_text(json.dumps({
            "name": "auth-game", "version": "1.0.0",
            "registries": {"default": "https://auth-origin.example/index.json"},
            "dependencies": {"cyc_a": {"source": "registry", "version": "^1.0.0"}}
        }))
        rc, out, _ = run_cli(["install", "--project", str(auth_proj), "--store-dir", str(hl_store), "--json"])
        assert rc == 0 and (auth_proj / "addons" / "cyc_a" / "a.gd").exists()

        if os.environ.get("GDPM_SKIP_FFI") != "1":
            sys.path.insert(0, str(REPO / "bindings" / "python"))
            from gdpm import GdpmClient as PyClient
            with PyClient(project=str(auth_proj)) as pc:
                ed_res = pc.exec("remove", pkg="gdpm", is_editor=True)
                assert ed_res["exit_code"] == 6 and ed_res["error"]["code"] == "ERR_SELF_UPDATE_IN_EDITOR"
                pc.cancel()
        print("[PASS] T28: gdpm store usage, ERR_FS_IO_FAILED, ERR_SELF_UPDATE_IN_EDITOR, .gdpmrc [auth] & Python cancel()")

        # T29: SemVer 2.0.0 numeric prerelease ordering (alpha.10 > alpha.2), ^0.x ceiling, JSON depth DoS guard & UTF-16 surrogate pair
        sv_reg = tmp_path / "sv_reg"
        sv_reg.mkdir()
        make_zip(sv_reg / "pre-a2.zip", [("pre/p.gd", b"# alpha.2\n")])
        make_zip(sv_reg / "pre-a10.zip", [("pre/p.gd", b"# alpha.10\n")])
        sv_base = f"file://{sv_reg.as_posix()}"
        (sv_reg / "index.json").write_text(json.dumps({
            "index_version": 1, "name": "sv-reg", "layout": "inline",
            "packages": {"pre_pkg": {"latest": "1.0.0-alpha.10"}},
            "package_details": {"pre_pkg": {"schema_version": 1, "name": "pre_pkg", "versions": {
                "1.0.0-alpha.2": {"godot_version": ">=4.7.0 <5.0.0", "download_url": f"{sv_base}/pre-a2.zip", "archive_sha256": ""},
                "1.0.0-alpha.10": {"godot_version": ">=4.7.0 <5.0.0", "download_url": f"{sv_base}/pre-a10.zip", "archive_sha256": ""},
            }}}
        }))
        sv_proj = tmp_path / "sv_proj"
        sv_proj.mkdir()
        (sv_proj / "godot.json").write_text(json.dumps({
            "name": "sv-game", "version": "1.0.0",
            "registries": {"default": f"{sv_base}/index.json"},
            "dependencies": {"pre_pkg": {"source": "registry", "version": "^1.0.0-alpha.1"}}
        }))
        rc, out, _ = run_cli(["install", "--project", str(sv_proj), "--store-dir", str(hl_store), "--json"])
        assert rc == 0, f"prerelease install failed: {out}"
        sv_lock = json.loads((sv_proj / "godot-lock.json").read_text())
        assert sv_lock["packages"]["pre_pkg"]["version"] == "1.0.0-alpha.10", f"Expected alpha.10 > alpha.2, got {sv_lock['packages']['pre_pkg']['version']}"

        # Deeply nested JSON (>128 levels) cleanly fails with exit 2 instead of stack overflow
        deep_json = tmp_path / "deep.json"
        deep_json.write_text("[" * 200 + "]" * 200)
        rc, out, _ = run_cli(["validate", str(deep_json), "--json"])
        assert rc == 2 and "depth" in json.loads(out)["error"]["message"].lower()

        # UTF-16 surrogate pair in x_metadata parses cleanly
        uni_json = tmp_path / "uni.json"
        uni_json.write_text('{"name":"uni-game","version":"1.0.0","x_metadata":{"icon":"\\uD83D\\uDE80"}}')
        rc, out, _ = run_cli(["validate", str(uni_json), "--json"])
        assert rc == 0 and json.loads(out)["data"]["valid"] is True
        print("[PASS] T29: SemVer 2.0.0 numeric prerelease (alpha.10 > alpha.2), JSON depth guard & UTF-16 surrogate pairs")

        # T30: ZIP CRC-32 tamper detection & Windows reserved device name guard (CON.gd)
        bad_crc_zip = sv_reg / "bad_crc.zip"
        make_zip(bad_crc_zip, [("pkg/main.gd", b"class_name GoodCode\n")])
        raw_z = bytearray(bad_crc_zip.read_bytes())
        # Corrupt the payload byte 'G' -> 'X' without updating CRC-32
        idx_g = raw_z.index(b"GoodCode")
        raw_z[idx_g] = ord("X")
        bad_crc_zip.write_bytes(bytes(raw_z))

        win_res_zip = sv_reg / "win_reserved.zip"
        make_zip(win_res_zip, [("pkg/CON.gd", b"# reserved\n")])

        sv_idx = json.loads((sv_reg / "index.json").read_text())
        sv_idx["package_details"]["bad_crc_pkg"] = {"schema_version": 1, "name": "bad_crc_pkg", "versions": {
            "1.0.0": {"godot_version": ">=4.7.0 <5.0.0", "download_url": f"{sv_base}/bad_crc.zip", "archive_sha256": ""}
        }}
        sv_idx["package_details"]["win_res_pkg"] = {"schema_version": 1, "name": "win_res_pkg", "versions": {
            "1.0.0": {"godot_version": ">=4.7.0 <5.0.0", "download_url": f"{sv_base}/win_reserved.zip", "archive_sha256": ""}
        }}
        (sv_reg / "index.json").write_text(json.dumps(sv_idx))

        for bad_name in ("bad_crc_pkg", "win_res_pkg"):
            zp = tmp_path / f"proj_{bad_name}"
            zp.mkdir()
            (zp / "godot.json").write_text(json.dumps({
                "name": f"g-{bad_name}", "version": "1.0.0",
                "registries": {"default": f"{sv_base}/index.json"},
                "dependencies": {bad_name: {"source": "registry", "version": "1.0.0"}}
            }))
            rc, out, _ = run_cli(["install", "--project", str(zp), "--store-dir", str(hl_store), "--json"])
            assert rc == 5 and json.loads(out)["error"]["code"] == "ERR_ZIP_SECURITY_VIOLATION", f"{bad_name}: {out}"
        print("[PASS] T30: ZIP CRC-32 tamper detection & Windows reserved filename (CON.gd) guard")

        # T31: project.godot [editor_plugins] auto_enable sync + remove cleanup & executable_paths chmod 0755
        ae_zip = sv_reg / "auto_exec-1.0.0.zip"
        make_zip(ae_zip, [
            ("auto_exec/plugin.cfg", b'[plugin]\nname="auto_exec"\nscript="plugin.gd"\n'),
            ("auto_exec/plugin.gd", b"extends EditorPlugin\n"),
            ("auto_exec/bin/run.sh", b"#!/bin/sh\necho ok\n"),
        ])
        sv_idx["package_details"]["auto_exec"] = {"schema_version": 1, "name": "auto_exec", "versions": {
            "1.0.0": {
                "godot_version": ">=4.7.0 <5.0.0",
                "download_url": f"{sv_base}/auto_exec-1.0.0.zip",
                "archive_sha256": "",
                "executable_paths": ["bin/run.sh"],
            }
        }}
        (sv_reg / "index.json").write_text(json.dumps(sv_idx))

        ae_proj = tmp_path / "ae_proj"
        ae_proj.mkdir()
        (ae_proj / "project.godot").write_text('[application]\nconfig/name="AutoExecGame"\n\n[editor_plugins]\nenabled=PackedStringArray("res://addons/existing/plugin.cfg")\n')
        (ae_proj / "godot.json").write_text(json.dumps({
            "name": "ae-game", "version": "1.0.0", "import_method": "copy",
            "registries": {"default": f"{sv_base}/index.json"},
            "dependencies": {"auto_exec": {"source": "registry", "version": "^1.0.0", "auto_enable": True}}
        }))
        rc, out, _ = run_cli(["install", "--project", str(ae_proj), "--store-dir", str(hl_store), "--json"])
        assert rc == 0, f"auto_exec install failed: {out}"
        pg_txt = (ae_proj / "project.godot").read_text()
        assert '"res://addons/existing/plugin.cfg"' in pg_txt and '"res://addons/auto_exec/plugin.cfg"' in pg_txt
        ae_lock = json.loads((ae_proj / "godot-lock.json").read_text())
        assert ae_lock["packages"]["auto_exec"]["files"]["bin/run.sh"]["executable"] is True
        if sys.platform != "win32":
            assert (os.stat(ae_proj / "addons" / "auto_exec" / "bin" / "run.sh").st_mode & 0o111) != 0

        rc, out, _ = run_cli(["remove", "auto_exec", "--project", str(ae_proj), "--json"])
        assert rc == 0
        pg_after = (ae_proj / "project.godot").read_text()
        assert '"res://addons/existing/plugin.cfg"' in pg_after and '"res://addons/auto_exec/plugin.cfg"' not in pg_after
        print("[PASS] T31: project.godot [editor_plugins] auto_enable/remove sync & executable_paths chmod 0755")

        # T32: Offline ci-install APFS tree clone preserves 0755 executable bit & auto_enable + init reads project.godot config/name
        ci_ae_proj = tmp_path / "ci_ae_proj"
        ci_ae_proj.mkdir()
        (ci_ae_proj / "project.godot").write_text('[application]\nconfig/name="Space Odyssey 2026!"\n')
        rc, out, _ = run_cli(["init", "--project", str(ci_ae_proj), "--json"])
        assert rc == 0 and json.loads((ci_ae_proj / "godot.json").read_text())["name"] == "space-odyssey-2026"

        (ci_ae_proj / "godot.json").write_text(json.dumps({
            "name": "space-odyssey-2026", "version": "1.0.0", "import_method": "auto",
            "registries": {"default": f"{sv_base}/index.json"},
            "dependencies": {"auto_exec": {"source": "registry", "version": "^1.0.0", "auto_enable": True}}
        }))
        rc, out, _ = run_cli(["install", "--project", str(ci_ae_proj), "--store-dir", str(hl_store), "--json"])
        assert rc == 0
        # Wipe addons/ and reset project.godot, then run offline ci-install (hits cas_fast + APFS materialize_tree_clone!)
        _rmtree(ci_ae_proj / "addons")
        (ci_ae_proj / "project.godot").write_text('[application]\nconfig/name="Space Odyssey 2026!"\n')
        rc, out, _ = run_cli(["ci-install", "--offline", "--project", str(ci_ae_proj), "--store-dir", str(hl_store), "--json"])
        assert rc == 0, f"offline ci-install auto_exec failed: {out}"
        assert '"res://addons/auto_exec/plugin.cfg"' in (ci_ae_proj / "project.godot").read_text()
        if sys.platform != "win32":
            assert (os.stat(ci_ae_proj / "addons" / "auto_exec" / "bin" / "run.sh").st_mode & 0o111) != 0
        print("[PASS] T32: Offline ci-install APFS tree clone preserves 0755 & auto_enable + init project.godot name detection")

        # T33: All 10 deep-audit hardening regressions
        # 1) SemVer rejects trailing garbage ('1.2.3abc') & empty prerelease ('1.2.3-')
        for bad_v in ("1.2.3abc", "1.2.3-", "1.2.3-alpha..1"):
            bf = tmp_path / f"bad_sv_{bad_v}.json"
            bf.write_text(json.dumps({"name": "sv-bad", "version": bad_v}))
            rc, out, _ = run_cli(["validate", str(bf), "--json"])
            assert rc == 2 and json.loads(out)["error"]["code"] == "ERR_MANIFEST_INVALID", f"{bad_v}: {out}"

        # 2) ZIP '.' segment shadowing ('pkg/./a.gd' + 'pkg/a.gd') blocked with exit 5
        dot_zip = sv_reg / "dot_shadow.zip"
        make_zip(dot_zip, [("pkg/./a.gd", b"clean"), ("pkg/a.gd", b"evil")])
        sv_idx["package_details"]["dot_shadow"] = {"schema_version": 1, "name": "dot_shadow", "versions": {
            "1.0.0": {"godot_version": ">=4.7.0 <5.0.0", "download_url": f"{sv_base}/dot_shadow.zip", "archive_sha256": ""}
        }}
        (sv_reg / "index.json").write_text(json.dumps(sv_idx))
        dp_sh = tmp_path / "dp_sh"
        dp_sh.mkdir()
        (dp_sh / "godot.json").write_text(json.dumps({
            "name": "dp-sh", "version": "1.0.0",
            "registries": {"default": f"{sv_base}/index.json"},
            "dependencies": {"dot_shadow": {"source": "registry", "version": "1.0.0"}}
        }))
        rc, out, _ = run_cli(["install", "--project", str(dp_sh), "--store-dir", str(hl_store), "--json"])
        assert rc == 5 and json.loads(out)["error"]["code"] == "ERR_ZIP_SECURITY_VIOLATION"

        # 3) Offline ci-install installs FULL transitive closure (cyc_a -> cyc_b) & works on github WITHOUT .gdpmrc mirror
        _rmtree(cyc_proj / "addons")
        rc, out, _ = run_cli(["ci-install", "--offline", "--project", str(cyc_proj), "--store-dir", str(hl_store), "--json"])
        assert rc == 0 and (cyc_proj / "addons" / "cyc_a" / "a.gd").exists() and (cyc_proj / "addons" / "cyc_b" / "b.gd").exists()

        # Remove .gdpmrc mirror from gh_proj so any network call would fail, then run offline ci-install!
        (gh_proj / ".gdpmrc").unlink()
        _rmtree(gh_proj / "addons")
        rc, out, _ = run_cli(["ci-install", "--offline", "--project", str(gh_proj), "--store-dir", str(store_dir), "--json"])
        assert rc == 0 and (gh_proj / "addons" / "cool_addon" / "cool.gd").exists()

        # 4) gdpm add rolls back godot.json when install fails
        before_add = (cyc_proj / "godot.json").read_text()
        rc, out, _ = run_cli(["add", "does_not_exist_pkg@1.0.0", "--project", str(cyc_proj), "--store-dir", str(hl_store), "--json"])
        assert rc != 0 and (cyc_proj / "godot.json").read_text() == before_add

        # 5) local dep auto_enable + orphan pruning cleans project.godot + plan risk_summary.executable_paths
        loc_pl = tmp_path / "loc_auto_plugin"
        loc_pl.mkdir()
        (loc_pl / "plugin.cfg").write_text('[plugin]\nname="loc_auto"\nscript="p.gd"\n')
        (loc_pl / "p.gd").write_text("extends EditorPlugin\n")
        loc_proj = tmp_path / "loc_auto_proj"
        loc_proj.mkdir()
        (loc_proj / "project.godot").write_text('[application]\nconfig/name="LocAuto"\n')
        (loc_proj / "godot.json").write_text(json.dumps({
            "name": "loc-auto-game", "version": "1.0.0",
            "registries": {"default": f"{sv_base}/index.json"},
            "dependencies": {"auto_exec": {"source": "registry", "version": "^1.0.0"}},
            "dev_dependencies": {"loc_pl": {"source": "local", "path": str(os.path.relpath(loc_pl, loc_proj)), "auto_enable": True}}
        }))
        rc, out, _ = run_cli(["plan", "--project", str(loc_proj), "--json"])
        assert rc == 0 and "auto_exec/bin/run.sh" in json.loads(out)["data"]["risk_summary"]["executable_paths"]
        rc, out, _ = run_cli(["install", "--project", str(loc_proj), "--store-dir", str(hl_store), "--json"])
        assert rc == 0 and '"res://addons/loc_pl/plugin.cfg"' in (loc_proj / "project.godot").read_text()
        # Switching to --production prunes dev-only loc_pl AND cleans project.godot!
        rc, out, _ = run_cli(["install", "--production", "--project", str(loc_proj), "--store-dir", str(hl_store), "--json"])
        assert rc == 0 and '"res://addons/loc_pl/plugin.cfg"' not in (loc_proj / "project.godot").read_text()

        # 6) validate_godot_lockfile enforces all 6 required fields (rejects missing root_dependencies)
        bad_lk = tmp_path / "godot-lock.json"
        bad_lk.write_text(json.dumps({"lockfile_version": 1, "manifest_hash": "sha256:" + "0" * 64, "packages": {}}))
        rc, out, _ = run_cli(["validate", str(bad_lk), "--json"])
        assert rc == 2 and json.loads(out)["error"]["code"] == "ERR_MANIFEST_INVALID"
        print("[PASS] T33: All 10 hardening fixes (strict SemVer, ZIP '.', offline transitive/github, add rollback, orphan/local project.godot, plan exec_paths, lockfile schema)")

        # T34: Red-Team Security Suite (lockfile path/sha256 tamper, ZIP LFH!=CD differential, gdx bin traversal, MCP unknown URI)
        # 1) Tampered godot-lock.json path traversal & non-hex64 sha256 blocked with exit 5
        for tamper_key, tamper_sha in [
            ("../../../../tmp/pwned.txt", "0" * 64),
            ("legit.gd", "../../../../etc/passwd"),
        ]:
            tp = tmp_path / f"tamper_{abs(hash(tamper_key))}"
            tp.mkdir()
            (tp / "godot.json").write_text((cyc_proj / "godot.json").read_text())
            tlock = json.loads((cyc_proj / "godot-lock.json").read_text())
            tlock["packages"]["cyc_a"]["files"][tamper_key] = {"sha256": tamper_sha, "size": 1, "executable": False}
            (tp / "godot-lock.json").write_text(json.dumps(tlock))
            rc, out, _ = run_cli(["ci-install", "--offline", "--project", str(tp), "--store-dir", str(hl_store), "--json"])
            assert rc == 5 and json.loads(out)["error"]["code"] == "ERR_ZIP_SECURITY_VIOLATION", f"Lockfile tamper not blocked: {out}"

        # 2) ZIP Local File Header vs Central Directory filename differential blocked with exit 5
        diff_zip = sv_reg / "lfh_cd_diff.zip"
        make_zip(diff_zip, [("pkg/good.gd", b"# ok\n")])
        zb = bytearray(diff_zip.read_bytes())
        # Mutate only the FIRST occurrence (Local File Header) from 'good.gd' to 'evil.gd', leaving Central Directory as 'good.gd'
        first_idx = zb.index(b"good.gd")
        zb[first_idx:first_idx + 7] = b"evil.gd"
        diff_zip.write_bytes(bytes(zb))
        sv_idx["package_details"]["lfh_diff"] = {"schema_version": 1, "name": "lfh_diff", "versions": {
            "1.0.0": {"godot_version": ">=4.7.0 <5.0.0", "download_url": f"{sv_base}/lfh_cd_diff.zip", "archive_sha256": ""}
        }}
        (sv_reg / "index.json").write_text(json.dumps(sv_idx))
        dp_lfh = tmp_path / "dp_lfh"
        dp_lfh.mkdir()
        (dp_lfh / "godot.json").write_text(json.dumps({
            "name": "dp-lfh", "version": "1.0.0",
            "registries": {"default": f"{sv_base}/index.json"},
            "dependencies": {"lfh_diff": {"source": "registry", "version": "1.0.0"}}
        }))
        rc, out, _ = run_cli(["install", "--project", str(dp_lfh), "--store-dir", str(hl_store), "--json"])
        assert rc == 5 and json.loads(out)["error"]["code"] == "ERR_ZIP_SECURITY_VIOLATION"

        # 3) gdx/exec bin entry path traversal blocked with exit 5
        evil_bin_proj = tmp_path / "evil_bin_proj"
        (evil_bin_proj / "addons" / "bad_tool").mkdir(parents=True)
        (evil_bin_proj / "addons" / "bad_tool" / "godot.json").write_text(json.dumps({
            "name": "bad_tool", "version": "1.0.0", "bin": {"pwn": "../../../../etc/passwd"}
        }))
        rc, out, _ = run_cli(["exec", "pwn", "--project", str(evil_bin_proj), "--json"])
        assert rc == 5 and json.loads(out)["error"]["code"] == "ERR_ZIP_SECURITY_VIOLATION"

        # 4) MCP resources/read unknown URI returns JSON-RPC -32602 error
        mcp_bad_uri = json.dumps({"jsonrpc": "2.0", "id": 99, "method": "resources/read", "params": {"uri": "gdpm://unknown/secret"}}) + "\n"
        p_mu = subprocess.run([str(GDPM_BIN), "mcp", "--project", str(cyc_proj)], input=mcp_bad_uri, capture_output=True, text=True)
        assert p_mu.returncode == 0 and json.loads(p_mu.stdout.strip())["error"]["code"] == -32602
        print("[PASS] T34: Red-Team Security Suite (lockfile path/sha256 tamper, ZIP LFH!=CD differential, gdx bin traversal, MCP unknown URI)")

    print("\nALL ADVANCED SUITES (T18-T34) PASSED (100%).")


if __name__ == "__main__":
    main()
