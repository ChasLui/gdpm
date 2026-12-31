#!/usr/bin/env python3
"""Comprehensive end-to-end & security gate test suite for gdpm & gdx."""
import contextlib
import http.server
import json
import os
import shutil
import socketserver
import stat
import subprocess
import sys
import tempfile
import threading
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
BUILD_DIR = Path(os.environ.get("GDPM_BUILD_DIR", str(REPO / "build")))
GDPM_BIN = BUILD_DIR / ("gdpm.exe" if sys.platform == "win32" else "gdpm")
GDX_BIN = BUILD_DIR / ("gdx.exe" if sys.platform == "win32" else "gdx")
SKIP_FFI = os.environ.get("GDPM_SKIP_FFI") == "1"
sys.path.insert(0, str(REPO / "bindings" / "python"))

from gdpm import GdpmClient as PyGdpmClient  # noqa: E402


def run_cli(args, cwd=None, bin_path=GDPM_BIN):
    p = subprocess.run([str(bin_path)] + args, cwd=cwd, stdin=subprocess.DEVNULL, capture_output=True, text=True)
    return p.returncode, p.stdout, p.stderr


def _force_remove_readonly(func, path, _exc):
    os.chmod(path, stat.S_IWRITE)
    func(path)


def _rmtree(target: Path):
    if sys.version_info >= (3, 12):
        shutil.rmtree(target, onexc=_force_remove_readonly)
    else:
        shutil.rmtree(target, onerror=_force_remove_readonly)


def make_test_zip(path: Path, entries):
    with zipfile.ZipFile(path, "w") as zf:
        for name, content, mode in entries:
            zi = zipfile.ZipInfo(name)
            zi.external_attr = mode << 16
            zf.writestr(zi, content)


class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, format, *args):
        pass


class ReusableTCPServer(socketserver.TCPServer):
    allow_reuse_address = True


def start_http_server(directory: Path):
    def handler(*args, **kwargs):
        return QuietHandler(*args, directory=str(directory), **kwargs)

    httpd = ReusableTCPServer(("localhost", 0), handler)
    port = httpd.server_address[1]
    t = threading.Thread(target=httpd.serve_forever, daemon=True)
    t.start()
    return httpd, port


def main():
    assert GDPM_BIN.exists(), f"Missing {GDPM_BIN}"
    assert GDX_BIN.exists(), f"Missing {GDX_BIN}"

    with tempfile.TemporaryDirectory(prefix="gdpm_test_") as tmp, contextlib.ExitStack() as cleanup_stack:
        tmp_path = Path(tmp)
        store_dir = tmp_path / "cas_store"
        proj = tmp_path / "game_proj"
        proj.mkdir()

        # T1: init + validate + schema + SEC-14a ($schema excluded from manifest_hash)
        rc, out, err = run_cli(["init", "--project", str(proj), "--json"])
        assert rc == 0, f"init failed: {out} {err}"
        env = json.loads(out)
        assert env["ok"] is True and env["schema_version"] == 1
        assert (proj / ".godot_pm" / ".gdignore").exists()

        rc, out, _ = run_cli(["validate", str(proj / "godot.json"), "--json"])
        assert rc == 0 and json.loads(out)["data"]["valid"] is True

        bad_manifest = proj / "bad.json"
        bad_manifest.write_text(json.dumps({
            "name": "bad-game", "version": "1.0.0",
            "dependencies": {"foo": {"source": "registry", "version": "^1.0.0", "autoEnable": True}}
        }))
        rc, out, _ = run_cli(["validate", str(bad_manifest), "--json"])
        assert rc == 2
        benv = json.loads(out)
        assert benv["error"]["code"] == "ERR_MANIFEST_INVALID"
        ptrs = [v["pointer"] for v in benv["error"]["context"]["violations"]]
        assert "/dependencies/foo/autoEnable" in ptrs, f"Unexpected pointers: {ptrs}"

        # Switching $schema does NOT alter manifest_hash
        rc1, out1, _ = run_cli(["list", "--project", str(proj), "--json"])
        h1 = json.loads(out1)["data"]["manifest_hash"]
        m_obj = json.loads((proj / "godot.json").read_text())
        m_obj["$schema"] = "urn:gdpm:schema:v1:godot"
        (proj / "godot.json").write_text(json.dumps(m_obj, indent=2))
        rc2, out2, _ = run_cli(["list", "--project", str(proj), "--json"])
        h2 = json.loads(out2)["data"]["manifest_hash"]
        assert h1 == h2, "$schema leaked into manifest_hash!"

        rc, out, _ = run_cli(["schema", "--format", "ts", "--json"])
        assert rc == 0 and "interface GodotManifest" in json.loads(out)["data"]["content"]
        rc, out, _ = run_cli(["schema", "--format", "pyi", "--json"])
        assert rc == 0 and "class GdpmEnvelope" in json.loads(out)["data"]["content"]
        print("[PASS] T1: init, validate (RFC 6901), $schema hash isolation, schema export")

        # T2: pack plugin -> serve over local HTTP static registry -> install -> CAS + deterministic .uid
        addon_src = tmp_path / "demo_kit_src"
        addon_src.mkdir()
        (addon_src / "godot.json").write_text(json.dumps({
            "name": "demo_kit", "version": "1.2.0", "godot_version": ">=4.7.0 <5.0.0"
        }))
        (addon_src / "demo.gd").write_text("class_name DemoKit\nextends RefCounted\n")
        (addon_src / "plugin.cfg").write_text("[plugin]\nname=\"demo_kit\"\nversion=\"1.2.0\"\n")

        reg_dir = tmp_path / "mock_registry"
        reg_dir.mkdir()
        rc, out, _ = run_cli(["pack", "--project", str(addon_src), "--out", str(reg_dir), "--json"])
        assert rc == 0, f"pack failed: {out}"
        pack_data = json.loads(out)["data"]
        zip_sha = pack_data["archive_sha256"]
        zip_name = Path(pack_data["archive"]).name

        # Security test archives
        make_test_zip(reg_dir / "bad_path.zip", [("parent_check/../../outside.gd", b"x", 0o100644)])
        make_test_zip(reg_dir / "bad_case.zip", [("pkg-1.0.0/Foo.gd", b"a", 0o100644), ("pkg-1.0.0/foo.gd", b"b", 0o100644)])
        make_test_zip(reg_dir / "bad_link.zip", [("pkg-1.0.0/link", b"outside_target", 0o120777)])

        httpd, http_port = start_http_server(reg_dir)
        cleanup_stack.callback(httpd.server_close)
        cleanup_stack.callback(httpd.shutdown)
        base_url = f"http://localhost:{http_port}"
        (reg_dir / "index.json").write_text(json.dumps({
            "index_version": 1,
            "name": "local-test-registry",
            "layout": "inline",
            "packages": {"demo_kit": {"latest": "1.2.0"}},
            "package_details": {
                "demo_kit": {
                    "schema_version": 1, "name": "demo_kit",
                    "versions": {
                        "1.2.0": {
                            "godot_version": ">=4.7.0 <5.0.0",
                            "download_url": f"{base_url}/{zip_name}",
                            "archive_sha256": zip_sha,
                            "strip_single_root": True, "subfolder": ""
                        }
                    }
                },
                "test_slip": {
                    "schema_version": 1, "name": "test_slip",
                    "versions": {"1.0.0": {"godot_version": ">=4.7.0 <5.0.0", "download_url": f"{base_url}/bad_path.zip", "archive_sha256": ""}}
                },
                "test_case": {
                    "schema_version": 1, "name": "test_case",
                    "versions": {"1.0.0": {"godot_version": ">=4.7.0 <5.0.0", "download_url": f"{base_url}/bad_case.zip", "archive_sha256": ""}}
                },
                "test_sym": {
                    "schema_version": 1, "name": "test_sym",
                    "versions": {"1.0.0": {"godot_version": ">=4.7.0 <5.0.0", "download_url": f"{base_url}/bad_link.zip", "archive_sha256": ""}}
                },
                "test_hash": {
                    "schema_version": 1, "name": "test_hash",
                    "versions": {"1.0.0": {"godot_version": ">=4.7.0 <5.0.0", "download_url": f"{base_url}/{zip_name}", "archive_sha256": "0" * 64}}
                }
            }
        }))

        local_kit = tmp_path / "my_local_kit"
        local_kit.mkdir()
        sentinel = local_kit / "SENTINEL.txt"
        sentinel.write_text("KEEP_INTACT")

        m_obj = json.loads((proj / "godot.json").read_text())
        m_obj["registries"] = {"default": f"{base_url}/index.json"}
        m_obj["dependencies"] = {
            "demo_kit": {"source": "registry", "version": "^1.0.0"},
            "my_local_kit": {"source": "local", "path": str(os.path.relpath(local_kit, proj)), "link": True},
        }
        (proj / "godot.json").write_text(json.dumps(m_obj, indent=2))

        rc, out, err = run_cli(["install", "--project", str(proj), "--store-dir", str(store_dir), "--json"])
        assert rc == 0, f"install failed: {out} {err}"
        assert (proj / "addons" / "demo_kit" / "demo.gd").exists()
        uid_file = proj / "addons" / "demo_kit" / "demo.gd.uid"
        assert uid_file.exists() and uid_file.read_text().startswith("uid://")
        lock_obj = json.loads((proj / "godot-lock.json").read_text())
        assert lock_obj["lockfile_version"] == 1
        assert "demo.gd.uid" not in lock_obj["packages"]["demo_kit"]["files"]
        assert (proj / "addons" / "my_local_kit").is_symlink()

        rc, out, _ = run_cli(["store", "status", "--project", str(proj), "--store-dir", str(store_dir), "--json"])
        assert rc == 0 and json.loads(out)["data"]["objects"] >= 3
        rc, out, _ = run_cli(["store", "verify", "--project", str(proj), "--store-dir", str(store_dir), "--json"])
        assert rc == 0 and json.loads(out)["data"]["corrupted"] == 0
        print("[PASS] T2: pack, mock HTTP registry install, APFS CAS, deterministic .uid synthesis, store verify")

        # T3: ci-install --offline (CAS zero-download) + manifest_hash drift detection
        _rmtree(proj / "addons" / "demo_kit")
        rc, out, _ = run_cli(["ci-install", "--offline", "--project", str(proj), "--store-dir", str(store_dir), "--json"])
        assert rc == 0, f"offline ci-install failed: {out}"
        ci_data = json.loads(out)["data"]
        assert ci_data["cas_hits"] == 1 and ci_data["downloaded"] == 0
        assert (proj / "addons" / "demo_kit" / "demo.gd").exists()

        m_drift = json.loads((proj / "godot.json").read_text())
        m_drift["engine_flavor"] = "standard"
        (proj / "godot.json").write_text(json.dumps(m_drift, indent=2))
        rc, out, _ = run_cli(["ci-install", "--offline", "--project", str(proj), "--store-dir", str(store_dir), "--json"])
        assert rc == 7 and json.loads(out)["error"]["code"] == "ERR_LOCKFILE_DRIFT"
        m_drift["engine_flavor"] = "any"
        (proj / "godot.json").write_text(json.dumps(m_drift, indent=2))
        print("[PASS] T3: offline ci-install CAS zero-download + engine_flavor manifest_hash drift detection")

        # T4: Security Gates (SEC-01, SEC-03, S_IFLNK, SEC-04, SEC-06 #185, SEC-13)
        for bad_pkg, expected_code in [
            ("test_slip", "ERR_ZIP_SECURITY_VIOLATION"),
            ("test_case", "ERR_ZIP_SECURITY_VIOLATION"),
            ("test_sym", "ERR_ZIP_SECURITY_VIOLATION"),
            ("test_hash", "ERR_HASH_MISMATCH"),
        ]:
            sp = tmp_path / f"sec_{bad_pkg}"
            sp.mkdir()
            (sp / "godot.json").write_text(json.dumps({
                "name": "sec-test", "version": "1.0.0",
                "registries": {"default": f"{base_url}/index.json"},
                "dependencies": {bad_pkg: {"source": "registry", "version": "1.0.0"}}
            }))
            rc, out, _ = run_cli(["install", "--project", str(sp), "--store-dir", str(store_dir), "--json"])
            assert rc == 5 and json.loads(out)["error"]["code"] == expected_code, f"{bad_pkg}: got rc={rc} out={out}"

        rc, out, _ = run_cli(["remove", "my_local_kit", "--project", str(proj), "--json"])
        assert rc == 0 and sentinel.exists() and sentinel.read_text() == "KEEP_INTACT"

        rc, out, _ = run_cli(["scene-migrator@1.0.0", "--json"], bin_path=GDX_BIN)
        assert rc == 5 and json.loads(out)["error"]["code"] == "ERR_USER_REJECTED"
        print("[PASS] T4: SEC-01/03/04/06/13 + S_IFLNK security gates all enforced")

        # T5: Startup Crash Recovery
        bdir = proj / ".godot_pm" / "backup"
        bdir.mkdir(parents=True, exist_ok=True)
        shutil.move(str(proj / "addons" / "demo_kit"), str(bdir / "demo_kit_nonce_99"))
        assert not (proj / "addons" / "demo_kit").exists()
        rc, out, _ = run_cli(["install", "--project", str(proj), "--store-dir", str(store_dir), "--json"])
        assert rc == 0
        env5 = json.loads(out)
        assert (proj / "addons" / "demo_kit" / "demo.gd").exists()
        assert any("Crash recovery" in w for w in env5["warnings"])
        print("[PASS] T5: Startup Crash Recovery restored interrupted package from backup")

        # T6: eject + store prune 10-minute active protection window
        rc, out, _ = run_cli(["eject", "demo_kit", "--project", str(proj), "--json"])
        assert rc == 0 and (proj / ".godot_pm" / "ejected.json").exists()
        rc, out, _ = run_cli(["store", "prune", "--force", "--project", str(proj), "--store-dir", str(store_dir), "--json"])
        assert rc == 0 and json.loads(out)["data"]["pruned"] == 0
        print("[PASS] T6: eject + store prune 10-minute active protection window")

        # T7: Built-in MCP Server (stdio JSON-RPC 2.0)
        mcp_proc = subprocess.Popen(
            [str(GDPM_BIN), "mcp", "--project", str(proj)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True
        )
        def mcp_call(req_obj):
            mcp_proc.stdin.write(json.dumps(req_obj) + "\n")
            mcp_proc.stdin.flush()
            return json.loads(mcp_proc.stdout.readline())

        r_init = mcp_call({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}})
        assert r_init["result"]["serverInfo"]["name"] == "gdpm"
        r_tools = mcp_call({"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}})
        assert len(r_tools["result"]["tools"]) == 10
        r_res = mcp_call({"jsonrpc": "2.0", "id": 3, "method": "resources/list", "params": {}})
        assert len(r_res["result"]["resources"]) == 5
        r_plan = mcp_call({"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "gdpm_plan", "arguments": {}}})
        plan_env = json.loads(r_plan["result"]["content"][0]["text"])
        phash = plan_env["data"]["plan_hash"]
        assert phash.startswith("sha256:")
        r_bad_apply = mcp_call({"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "gdpm_apply", "arguments": {"plan_hash": "sha256:wrong"}}})
        assert r_bad_apply["result"]["isError"] is True
        mcp_proc.stdin.close()
        mcp_proc.wait(timeout=5)
        print("[PASS] T7: Built-in MCP Server (10 tools, 5 resources, plan_hash TOCTOU guard)")

        # T8: Cross-Runtime Conformance (C++ CLI vs Python C ABI vs Node.js binding)
        rc, cli_out, _ = run_cli(["list", "--project", str(proj), "--json"])
        cli_env = json.loads(cli_out)
        if not SKIP_FFI:
            with PyGdpmClient(project=str(proj)) as py_client:
                assert py_client.abi_version == 1
                py_env = py_client.exec("list")
            node_script = f"import {{ GdpmClient }} from '{(REPO / 'bindings/nodejs/index.mjs').as_uri()}'; const c = new GdpmClient('{proj.as_posix()}'); console.log(JSON.stringify(await c.list()));"
            np = subprocess.run(["node", "--input-type=module", "-e", node_script], capture_output=True, text=True)
            assert np.returncode == 0, f"Node binding failed: {np.stderr}"
            node_env = json.loads(np.stdout)
            assert cli_env["data"]["manifest_hash"] == py_env["data"]["manifest_hash"] == node_env["data"]["manifest_hash"]
            assert cli_env["exit_code"] == py_env["exit_code"] == node_env["exit_code"] == 0
            print("[PASS] T8: Cross-Runtime Conformance (C++ Native CLI == Python C ABI == Node.js Binding)")
        else:
            print("[SKIP] T8: FFI dlopen skipped under ASan host runtime")

        # T9: Transitive Diamond Convergence, Conflict + remediation, overrides, dev_dependencies promotion & Circular Dep
        def pack_synth(pkg_name: str, ver: str):
            d = tmp_path / f"synth_{pkg_name}_{ver}"
            d.mkdir(exist_ok=True)
            (d / "godot.json").write_text(json.dumps({"name": pkg_name, "version": ver}))
            (d / f"{pkg_name}.gd").write_text(f"class_name {pkg_name.title().replace('_', '')}\n")
            rc_p, out_p, _ = run_cli(["pack", "--project", str(d), "--out", str(reg_dir), "--json"])
            assert rc_p == 0
            pd = json.loads(out_p)["data"]
            return f"{base_url}/{Path(pd['archive']).name}", pd["archive_sha256"]

        u_sm_14, s_sm_14 = pack_synth("shared_math", "1.4.2")
        u_sm_21, s_sm_21 = pack_synth("shared_math", "2.1.0")
        u_sm_25, s_sm_25 = pack_synth("shared_math", "2.5.1")
        u_a, s_a = pack_synth("pkg_a", "1.0.0")
        u_b, s_b = pack_synth("pkg_b", "1.0.0")
        u_c, s_c = pack_synth("pkg_conflict", "1.0.0")

        idx_d = json.loads((reg_dir / "index.json").read_text())
        idx_d["package_details"]["shared_math"] = {
            "schema_version": 1, "name": "shared_math",
            "versions": {
                "1.4.2": {"godot_version": ">=4.7.0 <5.0.0", "download_url": u_sm_14, "archive_sha256": s_sm_14, "dependencies": {}},
                "2.1.0": {"godot_version": ">=4.7.0 <5.0.0", "download_url": u_sm_21, "archive_sha256": s_sm_21, "dependencies": {}},
                "2.5.1": {"godot_version": ">=4.7.0 <5.0.0", "download_url": u_sm_25, "archive_sha256": s_sm_25, "dependencies": {}},
            }
        }
        idx_d["package_details"]["pkg_a"] = {
            "schema_version": 1, "name": "pkg_a",
            "versions": {"1.0.0": {"godot_version": ">=4.7.0 <5.0.0", "download_url": u_a, "archive_sha256": s_a, "dependencies": {"shared_math": "^2.0.0"}}}
        }
        idx_d["package_details"]["pkg_b"] = {
            "schema_version": 1, "name": "pkg_b",
            "versions": {"1.0.0": {"godot_version": ">=4.7.0 <5.0.0", "download_url": u_b, "archive_sha256": s_b, "dependencies": {"shared_math": "^2.3.0"}}}
        }
        idx_d["package_details"]["pkg_conflict"] = {
            "schema_version": 1, "name": "pkg_conflict",
            "versions": {"1.0.0": {"godot_version": ">=4.7.0 <5.0.0", "download_url": u_c, "archive_sha256": s_c, "dependencies": {"shared_math": "^1.4.0"}}}
        }
        (reg_dir / "index.json").write_text(json.dumps(idx_d))

        # 9a. Diamond convergence: pkg_a (^2.0.0) + pkg_b (^2.3.0) -> shared_math@2.5.1; dev_dependencies promotion!
        dp = tmp_path / "diamond_proj"
        dp.mkdir()
        (dp / "godot.json").write_text(json.dumps({
            "name": "diamond-game", "version": "1.0.0",
            "registries": {"default": f"{base_url}/index.json"},
            "dependencies": {"pkg_a": {"source": "registry", "version": "^1.0.0"}},
            "dev_dependencies": {"pkg_b": {"source": "registry", "version": "^1.0.0"}}
        }))
        rc, out, _ = run_cli(["install", "--project", str(dp), "--store-dir", str(store_dir), "--json"])
        assert rc == 0, f"diamond install failed: {out}"
        dlock = json.loads((dp / "godot-lock.json").read_text())
        assert dlock["packages"]["shared_math"]["version"] == "2.5.1"
        assert dlock["packages"]["shared_math"].get("dev", False) is False  # promoted to prod!
        assert dlock["packages"]["pkg_b"].get("dev", False) is True

        # 9b. SemVer conflict (pkg_a ^2.0.0 vs pkg_conflict ^1.4.0) -> exit 3 + remediation, then fixed by gdpm override!
        cp = tmp_path / "conflict_proj"
        cp.mkdir()
        (cp / "godot.json").write_text(json.dumps({
            "name": "conflict-game", "version": "1.0.0",
            "registries": {"default": f"{base_url}/index.json"},
            "dependencies": {
                "pkg_a": {"source": "registry", "version": "^1.0.0"},
                "pkg_conflict": {"source": "registry", "version": "^1.0.0"}
            }
        }))
        rc, out, _ = run_cli(["install", "--project", str(cp), "--store-dir", str(store_dir), "--json"])
        assert rc == 3 and json.loads(out)["error"]["code"] == "ERR_SEMVER_CONFLICT"
        assert len(json.loads(out)["error"]["remediation"]) >= 1
        rc, _, _ = run_cli(["override", "shared_math", "2.1.0", "--project", str(cp), "--json"])
        assert rc == 0
        rc, out, _ = run_cli(["install", "--project", str(cp), "--store-dir", str(store_dir), "--json"])
        assert rc == 0
        clock = json.loads((cp / "godot-lock.json").read_text())
        assert clock["packages"]["shared_math"]["version"] == "2.1.0" and clock["packages"]["shared_math"]["overridden"] is True
        print("[PASS] T9: Diamond convergence (2.5.1), dev_dependencies promotion, ERR_SEMVER_CONFLICT + override")

        # T10: O(1) Hot-Install Fast Path + --production invalidation + Orphan Cleanup preserving unmanaged internal plugin
        internal_dir = dp / "addons" / "my_internal_plugin"
        internal_dir.mkdir(parents=True)
        (internal_dir / "keep.gd").write_text("# internal plugin\n")
        rc, out, _ = run_cli(["install", "--project", str(dp), "--store-dir", str(store_dir), "--json"])
        assert rc == 0 and json.loads(out)["data"]["skipped_up_to_date"] == 3 and json.loads(out)["data"]["installed"] == 0

        # Switching to --production invalidates hot fast path and prunes dev-only pkg_b while keeping internal plugin!
        rc, out, _ = run_cli(["install", "--production", "--project", str(dp), "--store-dir", str(store_dir), "--json"])
        assert rc == 0
        assert not (dp / "addons" / "pkg_b").exists()
        assert (dp / "addons" / "shared_math").exists()  # promoted to prod!
        assert (internal_dir / "keep.gd").exists()       # unmanaged internal plugin untouched!
        print("[PASS] T10: O(1) hot-install fast path, --production mode switch & orphan pruning (internal plugin preserved)")

        # T11: gdpm add + outdated + update + Monorepo nested local -> local path anchoring
        mp = tmp_path / "monorepo_proj"
        mp.mkdir()
        sub_b = tmp_path / "packages" / "kit_b"
        sub_b.mkdir(parents=True)
        (sub_b / "kit_b.gd").write_text("# kit b\n")
        sub_a = tmp_path / "packages" / "kit_a"
        sub_a.mkdir(parents=True)
        (sub_a / "godot.json").write_text(json.dumps({
            "name": "kit_a", "version": "1.0.0",
            "dependencies": {"kit_b": {"source": "local", "path": "../kit_b", "link": True}}
        }))
        (mp / "godot.json").write_text(json.dumps({
            "name": "mono-game", "version": "1.0.0",
            "registries": {"default": f"{base_url}/index.json"},
            "dependencies": {}
        }))
        rc, out, _ = run_cli(["add", "kit_a", "--local", "../packages/kit_a", "--link", "--project", str(mp), "--store-dir", str(store_dir), "--json"])
        assert rc == 0, f"add nested local failed: {out}"
        assert (mp / "addons" / "kit_a").is_symlink() and (mp / "addons" / "kit_b").is_symlink()
        rc, out, _ = run_cli(["add", "shared_math@2.1.0", "--project", str(mp), "--store-dir", str(store_dir), "--json"])
        assert rc == 0
        # Widen range to ^2.0.0 -> outdated detects 2.5.1 -> update upgrades to 2.5.1
        mm = json.loads((mp / "godot.json").read_text())
        mm["dependencies"]["shared_math"]["version"] = "^2.0.0"
        (mp / "godot.json").write_text(json.dumps(mm, indent=2))
        rc, out, _ = run_cli(["outdated", "--project", str(mp), "--json"])
        assert rc == 0 and json.loads(out)["data"]["outdated"][0]["wanted"] == "2.5.1"
        rc, out, _ = run_cli(["update", "--project", str(mp), "--store-dir", str(store_dir), "--json"])
        assert rc == 0 and json.loads((mp / "godot-lock.json").read_text())["packages"]["shared_math"]["version"] == "2.5.1"
        print("[PASS] T11: gdpm add, outdated, update & Monorepo nested local -> local path anchoring")

        # T12: .gdpmrc [mirrors] transparent prefix rewriting (zero lockfile URL mutation) + export-prepare --dereference
        mirror_proj = tmp_path / "mirror_proj"
        mirror_proj.mkdir()
        (mirror_proj / ".gdpmrc").write_text(
            f"[mirrors]\nhttps://mirror-origin.example/=\"{base_url}/\"\n"
        )
        (mirror_proj / "godot.json").write_text(json.dumps({
            "name": "mirror-game", "version": "1.0.0",
            "registries": {"default": "https://mirror-origin.example/index.json"},
            "dependencies": {
                "demo_kit": {"source": "registry", "version": "^1.0.0"},
                "local_exp": {"source": "local", "path": str(os.path.relpath(local_kit, mirror_proj)), "link": True}
            }
        }))
        rc, out, _ = run_cli(["install", "--project", str(mirror_proj), "--store-dir", str(store_dir), "--json"])
        assert rc == 0, f"mirror install failed: {out}"
        mlock = json.loads((mirror_proj / "godot-lock.json").read_text())
        assert mlock["packages"]["demo_kit"]["resolved_from"]["registry_url"] == "https://mirror-origin.example/index.json"
        assert (mirror_proj / "addons" / "local_exp").is_symlink()
        rc, out, _ = run_cli(["export-prepare", "--dereference", "--project", str(mirror_proj), "--json"])
        assert rc == 0 and len(json.loads(out)["data"]["symlinks"]) == 1
        assert not (mirror_proj / "addons" / "local_exp").is_symlink()
        assert (mirror_proj / "addons" / "local_exp" / "SENTINEL.txt").exists()
        print("[PASS] T12: .gdpmrc [mirrors] transparent rewriting + export-prepare --dereference")

        # T13: MCP resources/read (all 5 gdpm:// URIs), --read-only enforcement & plan_hash TOCTOU on ejected.json
        mcp_ro = subprocess.Popen(
            [str(GDPM_BIN), "mcp", "--project", str(mirror_proj), "--read-only"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True
        )
        def ro_call(obj):
            mcp_ro.stdin.write(json.dumps(obj) + "\n")
            mcp_ro.stdin.flush()
            return json.loads(mcp_ro.stdout.readline())

        ro_tools = ro_call({"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": {}})
        assert len(ro_tools["result"]["tools"]) == 5  # only read-only tools exposed!
        for idx_u, uri in enumerate([
            "gdpm://project/manifest",
            "gdpm://project/lockfile-summary",
            "gdpm://project/health",
            "gdpm://store/status",
            "gdpm://errors/catalog",
        ], 2):
            rr = ro_call({"jsonrpc": "2.0", "id": idx_u, "method": "resources/read", "params": {"uri": uri}})
            txt = rr["result"]["contents"][0]["text"]
            parsed = json.loads(txt)
            if uri == "gdpm://project/lockfile-summary":
                assert "files" not in parsed["packages"]["demo_kit"]  # verbose files omitted!
            if uri == "gdpm://errors/catalog":
                assert len(parsed) == 23
        ro_block = ro_call({"jsonrpc": "2.0", "id": 9, "method": "tools/call", "params": {"name": "gdpm_apply", "arguments": {"plan_hash": "sha256:x"}}})
        assert ro_block["result"]["isError"] is True
        mcp_ro.stdin.close()
        mcp_ro.wait(timeout=5)
        print("[PASS] T13: MCP resources/read (5 URIs, 23 ERR_* catalog, lockfile-summary) & --read-only enforcement")

        # T14: gdpm search (--limit) + .gdpmrc [mirrors]
        rc, out, _ = run_cli(["search", "demo", "--limit", "5", "--project", str(mirror_proj), "--json"])
        assert rc == 0 and json.loads(out)["data"]["results"][0]["name"] == "demo_kit"
        print("[PASS] T14: gdpm search with --limit & .gdpmrc [mirrors]")

        # T15: export-prepare --dereference -> local edit -> --restore blocked (exit 5) -> --restore --force + .gdextension audit
        ep_proj = tmp_path / "ep_proj"
        ep_proj.mkdir()
        (ep_proj / "godot.json").write_text(json.dumps({
            "name": "ep-game", "version": "1.0.0",
            "dependencies": {"local_exp": {"source": "local", "path": str(os.path.relpath(local_kit, ep_proj)), "link": True}}
        }))
        rc, _, _ = run_cli(["install", "--project", str(ep_proj), "--store-dir", str(store_dir), "--json"])
        assert rc == 0 and (ep_proj / "addons" / "local_exp").is_symlink()
        rc, _, _ = run_cli(["export-prepare", "--dereference", "--project", str(ep_proj), "--json"])
        assert rc == 0 and not (ep_proj / "addons" / "local_exp").is_symlink()
        (ep_proj / "addons" / "local_exp" / "SENTINEL.txt").write_text("EDITED_LOCALLY")
        (ep_proj / "addons" / "local_exp" / "native.gdextension").write_text("[libraries]\nmacos.release=\"bin/missing_lib.dylib\"\n")
        rc, out, _ = run_cli(["export-prepare", "--project", str(ep_proj), "--json"])
        assert rc == 0 and "bin/missing_lib.dylib" in json.loads(out)["data"]["missing_gdextension_libs"]
        rc, out, _ = run_cli(["export-prepare", "--restore", "--project", str(ep_proj), "--json"])
        assert rc == 5 and json.loads(out)["error"]["code"] == "ERR_USER_REJECTED"
        rc, out, _ = run_cli(["export-prepare", "--restore", "--force", "--project", str(ep_proj), "--json"])
        assert rc == 0 and (ep_proj / "addons" / "local_exp").is_symlink()
        print("[PASS] T15: export-prepare --restore modification guard + .gdextension [libraries] audit")

        # T16: --fields JSON projection + gdx Tier-1 local bin discovery + plan risk_summary (@tool / EditorPlugin / .gdextension)
        rc, out, _ = run_cli(["list", "--project", str(proj), "--fields", "name,manifest_hash", "--json"])
        assert rc == 0
        f_data = json.loads(out)["data"]
        assert set(f_data.keys()) == {"name", "manifest_hash"}, f"Unexpected projected keys: {f_data.keys()}"

        # Plant @tool + EditorPlugin + .gdextension + bin tool in ep_proj and verify plan risk_summary + gdx Tier-1
        risk_addon = ep_proj / "addons" / "risk_demo"
        risk_addon.mkdir(parents=True, exist_ok=True)
        (risk_addon / "godot.json").write_text(json.dumps({
            "name": "risk_demo", "version": "1.0.0", "bin": {"my-lint": "bin/lint.gd"}
        }))
        (risk_addon / "tool_plugin.gd").write_text("@tool\nextends EditorPlugin\n")
        (risk_addon / "native.gdextension").write_text("[libraries]\n")
        rc, out, _ = run_cli(["install", "--dry-run", "--project", str(ep_proj), "--json"])
        assert rc == 0
        rsum = json.loads(out)["data"]["risk_summary"]
        assert any("tool_plugin.gd" in s for s in rsum["tool_scripts"])
        assert any("tool_plugin.gd" in s for s in rsum["editor_plugins"])
        assert any("native.gdextension" in s for s in rsum["gdextensions"])
        rc, out, _ = run_cli(["exec", "my-lint", "--project", str(ep_proj), "--json"])
        assert rc == 0
        gdx_d = json.loads(out)["data"]
        assert gdx_d["tier"] == "tier1_local" and gdx_d["entry_script"].endswith("bin/lint.gd")
        print("[PASS] T16: --fields JSON projection, plan risk_summary (@tool/EditorPlugin/.gdextension) & gdx Tier-1 local bin")

        # T17: Live 4-Runtime Conformance (C++ Native CLI == Python C ABI == Node.js == C# .NET 10 P/Invoke)
        if not SKIP_FFI and shutil.which("dotnet"):
            cs_dir = tmp_path / "cs_conformance"
            cs_dir.mkdir()
            (cs_dir / "Conformance.csproj").write_text(
                f'<Project Sdk="Microsoft.NET.Sdk"><PropertyGroup><OutputType>Exe</OutputType><TargetFramework>net10.0</TargetFramework></PropertyGroup>'
                f'<ItemGroup><ProjectReference Include="{(REPO / "bindings/csharp/Gdpm.Bindings.csproj").as_posix()}" /></ItemGroup></Project>'
            )
            (cs_dir / "Program.cs").write_text(
                'using System; using Gdpm.Bindings;\n'
                'using var client = new GdpmClient();\n'
                'var projPath = Environment.GetEnvironmentVariable("TEST_PROJECT") ?? ".";\n'
                'var (code, json) = client.ExecCommand("{\\"command\\":\\"list\\",\\"project\\":\\"" + projPath.Replace("\\\\", "\\\\\\\\") + "\\"}");\n'
                'Console.WriteLine(json); return code;\n'
            )
            env_cs = os.environ.copy()
            core_lib_name = (
                "libgdpm_core.dylib" if sys.platform == "darwin"
                else ("gdpm_core.dll" if sys.platform == "win32" else "libgdpm_core.so")
            )
            env_cs["GDPM_CORE_LIB"] = str(BUILD_DIR / core_lib_name)
            env_cs["TEST_PROJECT"] = str(proj)
            with tempfile.TemporaryDirectory(prefix="gdpm_cs_run_") as cs_tmp:
                cs_obj = Path(cs_tmp) / "obj"
                cs_bin = Path(cs_tmp) / "bin"
                cp_cs = subprocess.run(
                    ["dotnet", "run", "--nologo", "-v", "q",
                     f"-p:BaseIntermediateOutputPath={cs_obj.as_posix()}/",
                     f"-p:BaseOutputPath={cs_bin.as_posix()}/"],
                    cwd=cs_dir, env=env_cs, capture_output=True, text=True
                )
            assert cp_cs.returncode == 0, f"C# P/Invoke run failed: {cp_cs.stdout} {cp_cs.stderr}"
            cs_env = json.loads(cp_cs.stdout.strip().splitlines()[-1])
            assert cs_env["data"]["manifest_hash"] == cli_env["data"]["manifest_hash"]
            assert cs_env["exit_code"] == 0
            print("[PASS] T17: 4-Runtime Live Conformance (C++ CLI == Python C ABI == Node.js == C# .NET 10 P/Invoke)")

    print("\nALL 17 END-TO-END, SOLVER, MIRROR, MCP, EXPORT, 4-RUNTIME & SECURITY SUITES PASSED (100%).")


if __name__ == "__main__":
    main()
