#!/usr/bin/env python3
"""Hardening regression suites T85-T93."""
import concurrent.futures
import http.server
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
BUILD_DIR = Path(os.environ.get("GDPM_BUILD_DIR", str(REPO / "build")))
GDPM_BIN = BUILD_DIR / ("gdpm.exe" if sys.platform == "win32" else "gdpm")
SKIP_FFI = os.environ.get("GDPM_SKIP_FFI") == "1"

sys.path.insert(0, str(REPO / "scripts"))
sys.path.insert(0, str(REPO / "bindings" / "python"))

import build_pages_site  # noqa: E402
from gdpm import GdpmClient as PyGdpmClient  # noqa: E402
from pages import markdown as pages_markdown  # noqa: E402


def run_cli(args, cwd=None, env=None, timeout=30):
    proc = subprocess.run(
        [str(GDPM_BIN)] + args,
        cwd=cwd,
        env=env,
        stdin=subprocess.DEVNULL,
        capture_output=True,
        text=True,
        timeout=timeout,
    )
    return proc.returncode, proc.stdout, proc.stderr


def make_zip(path: Path, entries, compression=zipfile.ZIP_STORED, comment=b""):
    with zipfile.ZipFile(path, "w", compression=compression) as zf:
        for name, content, mode in entries:
            info = zipfile.ZipInfo(name)
            info.external_attr = mode << 16
            info.compress_type = compression
            zf.writestr(info, content)
        zf.comment = comment


class ReusableThreadingHTTPServer(http.server.ThreadingHTTPServer):
    allow_reuse_address = True
    daemon_threads = True


def start_handler_server(host: str, handler_cls):
    server = ReusableThreadingHTTPServer((host, 0), handler_cls)
    port = server.server_address[1]
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    return server, port


def test_t85_path_traversal_supply_chain_and_redaction():
    with tempfile.TemporaryDirectory(prefix="gdpm_t85_") as tmp:
        tmp_path = Path(tmp)
        store_dir = tmp_path / "store"

        bad_root = tmp_path / "bad_install_root.json"
        bad_root.write_text(json.dumps({"name": "bad-root", "version": "1.0.0", "install_root": "res:///tmp/pwn"}))
        rc, out, _ = run_cli(["validate", str(bad_root), "--json"])
        assert rc == 2 and json.loads(out)["error"]["code"] == "ERR_MANIFEST_INVALID", out

        bad_sv = tmp_path / "bad_semver_slash.json"
        bad_sv.write_text(json.dumps({"name": "bad-sv", "version": "1.0.0-a/b"}))
        rc, out, _ = run_cli(["validate", str(bad_sv), "--json"])
        assert rc == 2 and json.loads(out)["error"]["code"] == "ERR_MANIFEST_INVALID", out

        reg_dir = tmp_path / "reg"
        reg_dir.mkdir()
        make_zip(
            reg_dir / "top-1.0.0.zip",
            [("top-1.0.0/godot.json", b'{"name":"top","version":"1.0.0"}', 0o100644)],
        )

        class T85Handler(http.server.SimpleHTTPRequestHandler):
            def __init__(self, *args, **kwargs):
                super().__init__(*args, directory=str(reg_dir), **kwargs)

            def do_GET(self):
                if self.path.startswith("/api/asset/999"):
                    payload = json.dumps({
                        "asset_id": "999",
                        "version_string": "1.0.0",
                        "download_url": "file:///etc/passwd",
                    }).encode("utf-8")
                    self.send_response(200)
                    self.send_header("Content-Type", "application/json")
                    self.send_header("Content-Length", str(len(payload)))
                    self.end_headers()
                    self.wfile.write(payload)
                    return
                if self.path.startswith("/gh-api/repos/owner/repo/releases"):
                    payload = json.dumps([
                        {
                            "tag_name": "v1.0.0",
                            "draft": False,
                            "assets": [
                                {"name": "evil.zip", "browser_download_url": "file:///tmp/evil.zip"}
                            ],
                        }
                    ]).encode("utf-8")
                    self.send_response(200)
                    self.send_header("Content-Type", "application/json")
                    self.send_header("Content-Length", str(len(payload)))
                    self.end_headers()
                    self.wfile.write(payload)
                    return
                super().do_GET()

            def log_message(self, format, *args):
                pass

        server, port = start_handler_server("127.0.0.1", T85Handler)
        try:
            base_url = f"http://127.0.0.1:{port}"
            (reg_dir / "index.json").write_text(json.dumps({
                "index_version": 1,
                "name": "t85-reg",
                "layout": "inline",
                "packages": {"top": {"latest": "1.0.0"}},
                "package_details": {
                    "top": {
                        "schema_version": 1,
                        "name": "top",
                        "versions": {
                            "1.0.0": {
                                "godot_version": ">=4.7.0 <5.0.0",
                                "download_url": f"{base_url}/top-1.0.0.zip",
                                "archive_sha256": "",
                                "dependencies": {"../../evil": "^1.0.0"},
                            }
                        },
                    }
                },
            }))

            trans_proj = tmp_path / "trans_proj"
            trans_proj.mkdir()
            (trans_proj / "godot.json").write_text(json.dumps({
                "name": "trans-proj",
                "version": "1.0.0",
                "registries": {"default": f"{base_url}/index.json"},
                "dependencies": {"top": {"source": "registry", "version": "^1.0.0"}},
            }))
            rc, out, _ = run_cli(["install", "--project", str(trans_proj), "--store-dir", str(store_dir), "--json"])
            assert rc != 0 and json.loads(out)["error"]["code"] in ("ERR_SCHEMA_INVALID", "ERR_ZIP_SECURITY_VIOLATION", "ERR_MANIFEST_INVALID"), out

            al_proj = tmp_path / "al_proj"
            al_proj.mkdir()
            (al_proj / ".gdpmrc").write_text(
                f'[mirrors]\nhttps://godotengine.org/asset-library/api/="{base_url}/api/"\n'
            )
            (al_proj / "godot.json").write_text(json.dumps({
                "name": "al-proj",
                "version": "1.0.0",
                "dependencies": {"evil_al": {"source": "assetlib", "asset_id": "999", "version": "1.0.0"}},
            }))
            rc, out, _ = run_cli(["install", "--project", str(al_proj), "--store-dir", str(store_dir), "--json"])
            assert rc == 5 and json.loads(out)["error"]["code"] == "ERR_ZIP_SECURITY_VIOLATION", out

            gh_proj = tmp_path / "gh_proj"
            gh_proj.mkdir()
            (gh_proj / ".gdpmrc").write_text(
                f'[mirrors]\nhttps://api.github.com/="{base_url}/gh-api/"\n'
            )
            (gh_proj / "godot.json").write_text(json.dumps({
                "name": "gh-proj",
                "version": "1.0.0",
                "dependencies": {"evil_gh": {"source": "github", "repo": "owner/repo", "version": "1.0.0"}},
            }))
            rc, out, _ = run_cli(["install", "--project", str(gh_proj), "--store-dir", str(store_dir), "--json"])
            assert rc == 5 and json.loads(out)["error"]["code"] == "ERR_ZIP_SECURITY_VIOLATION", out
        finally:
            server.shutdown()
            server.server_close()

        pack_src = tmp_path / "pack_src"
        pack_src.mkdir()
        (pack_src / "godot.json").write_text(json.dumps({"name": "pack_clean", "version": "1.0.0"}))
        (pack_src / "main.gd").write_text("extends Node\n")
        (pack_src / ".gdpmrc").write_text("[auth]\ngithub_token=ghp_dummy_token_for_test\n")
        (pack_src / ".env").write_text("SECRET=should_not_ship\n")
        outside = tmp_path / "outside_secret.txt"
        outside.write_text("outside")
        symlink_created = False
        try:
            os.symlink(outside, pack_src / "secret_link.txt")
            symlink_created = True
        except OSError:
            pass
        pack_out = tmp_path / "pack_out"
        pack_out.mkdir()
        rc, out, _ = run_cli(["pack", "--project", str(pack_src), "--out", str(pack_out), "--json"])
        assert rc == 0, out
        archive_path = Path(json.loads(out)["data"]["archive"])
        with zipfile.ZipFile(archive_path, "r") as zf:
            names = zf.namelist()
        assert not any(name.endswith(".gdpmrc") for name in names), names
        assert not any(name.endswith(".env") for name in names), names
        if symlink_created:
            assert not any("secret_link.txt" in name for name in names), names

        secret_markers = [
            "p@ss_secret_99",
            "apikey_secret_111",
            "proxy_secret_222",
            "xapi_secret_333",
            "json_secret_444",
        ]
        probe_arg = (
            "/no/such/path/Authorization: ApiKey apikey_secret_111 "
            "Proxy-Authorization: Bearer proxy_secret_222 "
            "X-Api-Key: xapi_secret_333 "
            "http://alice:p@ss_secret_99@127.0.0.1:1/index.json "
            "{\"token\":\"json_secret_444\"}"
        )
        rc, out, err = run_cli(["validate", probe_arg, "--json"])
        assert rc != 0
        combined = out + err
        for marker in secret_markers:
            assert marker not in combined, f"Secret leaked in validate output: {marker} -> {combined}"

        red_proj = tmp_path / "red_proj"
        red_proj.mkdir()
        (red_proj / "godot.json").write_text(json.dumps({
            "name": "red-proj",
            "version": "1.0.0",
            "registries": {"default": "http://alice:p@ss_secret_99@127.0.0.1:1/index.json"},
            "dependencies": {"missing_pkg": {"source": "registry", "version": "^1.0.0"}},
        }))
        rc, out, err = run_cli(["install", "--project", str(red_proj), "--store-dir", str(store_dir), "--json"])
        assert rc != 0
        assert "p@ss_secret_99" not in (out + err), out + err
        parsed_err = json.loads(out)
        assert "remediation" in parsed_err["error"]
        assert "p@ss_secret_99" not in json.dumps(parsed_err["error"]["remediation"])

        pem_hdr = "-----BEGIN " + "PRIVATE KEY-----"
        pem_arg = f"/no/such/{pem_hdr}body"
        rc, out, err = run_cli(["validate", pem_arg, "--json"])
        assert rc != 0 and pem_hdr not in (out + err), out + err

        big_noise = tmp_path / "big_noise.json"
        big_noise.write_text('{"name":"big-noise","version":"1.0.0","x_metadata":{"noise":"' + ("a" * 100000) + '"}}')
        rc, out, _ = run_cli(["validate", str(big_noise), "--json"], timeout=10)
        assert rc == 0, f"Large string validate failed or stalled: rc={rc} out={out}"
        noise_len = 20000 if os.name == "nt" else 50000
        rc, out, _ = run_cli(["validate", "/no/such/Authorization: " + ("A" * noise_len), "--json"], timeout=10)
        assert rc != 0 and json.loads(out)["ok"] is False, f"Large redaction path failed: rc={rc}"

        bad_sharded = tmp_path / "bad_sharded.json"
        bad_sharded.write_text(json.dumps({"index_version": 1, "name": "s", "layout": "sharded", "packages": {}}))
        rc, out, _ = run_cli(["validate", "--schema", "registry-index", str(bad_sharded), "--json"])
        parsed_sharded = json.loads(out)
        assert rc == 2 and parsed_sharded["error"]["code"] in ("ERR_MANIFEST_INVALID", "ERR_SCHEMA_INVALID"), out
        assert any("packages_path_template" in v.get("pointer", "") for v in parsed_sharded["error"]["context"].get("violations", [])), out

        bad_plan = tmp_path / "bad_plan.json"
        bad_plan.write_text(json.dumps({
            "plan_hash": "sha256:" + "0" * 64,
            "operations": [],
            "unexpected_field": True,
        }))
        rc, out, _ = run_cli(["validate", "--schema", "mcp-plan", str(bad_plan), "--json"])
        parsed_plan = json.loads(out)
        assert rc == 2 and parsed_plan["error"]["code"] in ("ERR_MANIFEST_INVALID", "ERR_SCHEMA_INVALID"), out
        assert any("unexpected_field" in v.get("pointer", "") for v in parsed_plan["error"]["context"].get("violations", [])), out

        bad_link = tmp_path / "bad_link.json"
        bad_link.write_text(json.dumps({
            "name": "bad-link",
            "version": "1.0.0",
            "dependencies": {"dep": {"source": "local", "path": "./dep", "link": "yes"}},
        }))
        rc, out, _ = run_cli(["validate", str(bad_link), "--json"])
        assert rc != 0 and json.loads(out)["error"]["code"] == "ERR_MANIFEST_INVALID", out

    print("[PASS] T85: Path traversal, remote file:// block, pack exclusions & secret redaction")


def test_t86_zip_bomb_and_strict_parsers():
    with tempfile.TemporaryDirectory(prefix="gdpm_t86_") as tmp:
        tmp_path = Path(tmp)
        store_dir = tmp_path / "store"
        reg_dir = tmp_path / "reg"
        reg_dir.mkdir()

        bomb_zip = reg_dir / "bomb.zip"
        make_zip(
            bomb_zip,
            [("pkg/zeroes.bin", b"\x00" * 1_000_000, 0o100644)],
            compression=zipfile.ZIP_DEFLATED,
        )
        assert bomb_zip.stat().st_size < 10_000

        fake_eocd_comment = b"noise" + b"PK\x05\x06" + b"\x00" * 18
        comment_zip = reg_dir / "comment.zip"
        make_zip(
            comment_zip,
            [("pkg/ok.gd", b"extends Node\n", 0o100644)],
            comment=fake_eocd_comment,
        )

        class T86Handler(http.server.SimpleHTTPRequestHandler):
            def __init__(self, *args, **kwargs):
                super().__init__(*args, directory=str(reg_dir), **kwargs)

            def log_message(self, format, *args):
                pass

        server, port = start_handler_server("127.0.0.1", T86Handler)
        try:
            base_url = f"http://127.0.0.1:{port}"
            (reg_dir / "index.json").write_text(json.dumps({
                "index_version": 1,
                "name": "t86-reg",
                "layout": "inline",
                "packages": {"bomb": {"latest": "1.0.0"}, "cmtz": {"latest": "1.0.0"}},
                "package_details": {
                    "bomb": {
                        "schema_version": 1,
                        "name": "bomb",
                        "versions": {"1.0.0": {"godot_version": ">=4.7.0 <5.0.0", "download_url": f"{base_url}/bomb.zip", "archive_sha256": ""}},
                    },
                    "cmtz": {
                        "schema_version": 1,
                        "name": "cmtz",
                        "versions": {"1.0.0": {"godot_version": ">=4.7.0 <5.0.0", "download_url": f"{base_url}/comment.zip", "archive_sha256": ""}},
                    },
                },
            }))

            bomb_proj = tmp_path / "bomb_proj"
            bomb_proj.mkdir()
            (bomb_proj / "godot.json").write_text(json.dumps({
                "name": "bomb-proj",
                "version": "1.0.0",
                "registries": {"default": f"{base_url}/index.json"},
                "dependencies": {"bomb": {"source": "registry", "version": "1.0.0"}},
            }))
            rc, out, _ = run_cli(["install", "--project", str(bomb_proj), "--store-dir", str(store_dir), "--json"])
            assert rc == 5 and json.loads(out)["error"]["code"] == "ERR_ZIP_SECURITY_VIOLATION", out

            cmt_proj = tmp_path / "cmt_proj"
            cmt_proj.mkdir()
            (cmt_proj / "godot.json").write_text(json.dumps({
                "name": "cmt-proj",
                "version": "1.0.0",
                "registries": {"default": f"{base_url}/index.json"},
                "dependencies": {"cmtz": {"source": "registry", "version": "1.0.0"}},
            }))
            rc, out, _ = run_cli(["install", "--project", str(cmt_proj), "--store-dir", str(store_dir), "--json"])
            assert rc in (0, 5), out
            if rc == 5:
                assert json.loads(out)["error"]["code"] == "ERR_ZIP_SECURITY_VIOLATION", out
        finally:
            server.shutdown()
            server.server_close()

        for label, raw in (
            ("bad_hex_escape", '{"name":"x","version":"\\u12zz"}'),
            ("raw_ctrl_char", '{"name":"x\x01y","version":"1.0.0"}'),
            ("leading_zero_num", '{"name":"x","version":"1.0.0","n":01}'),
        ):
            bad_json = tmp_path / f"{label}.json"
            bad_json.write_bytes(raw.encode("latin-1"))
            rc, out, _ = run_cli(["validate", str(bad_json), "--json"])
            assert rc == 2, f"{label}: rc={rc} out={out}"

        for bad_ver in ("01.0.0", "1.02.0"):
            sv_file = tmp_path / f"sv_{bad_ver}.json"
            sv_file.write_text(json.dumps({"name": "sv", "version": bad_ver}))
            rc, out, _ = run_cli(["validate", str(sv_file), "--json"])
            assert rc == 2 and json.loads(out)["error"]["code"] == "ERR_MANIFEST_INVALID", f"{bad_ver}: {out}"

        overflow_file = tmp_path / "sv_overflow.json"
        overflow_file.write_text(json.dumps({
            "name": "sv-overflow",
            "version": "1.0.0",
            "godot_version": "^9223372036854775807.0.0",
        }))
        rc, out, _ = run_cli(["validate", str(overflow_file), "--json"])
        assert rc == 2, f"Expected overflow SemVer range rejected: rc={rc} out={out}"

        split_op_file = tmp_path / "sv_split_op.json"
        split_op_file.write_text(json.dumps({
            "name": "sv-split",
            "version": "1.0.0",
            "godot_version": ">= 4.7.0",
        }))
        rc, out, _ = run_cli(["validate", str(split_op_file), "--json"])
        assert rc == 0, f"Expected split operator '>= 4.7.0' accepted: rc={rc} out={out}"

        rc, out, _ = run_cli(["list", "--project"])
        assert rc == 2, f"Missing flag value should exit 2: rc={rc} out={out}"
        rc, out, _ = run_cli(["list", "--definitely-unknown-flag", "--json"])
        assert rc == 2 and json.loads(out)["error"]["code"] == "ERR_INVALID_ARGS", out
        rc, out, _ = run_cli(["list", "--fields", "", "--json"])
        assert rc == 2 and json.loads(out)["error"]["code"] == "ERR_INVALID_ARGS", out
        rc, out, _ = run_cli(["list", "-z", "--json"])
        assert rc == 2 and json.loads(out)["error"]["code"] == "ERR_INVALID_ARGS", out

        valid_flag_eq = tmp_path / "flag_eq"
        valid_flag_eq.mkdir()
        (valid_flag_eq / "godot.json").write_text(json.dumps({"name": "flag-eq", "version": "1.0.0"}))
        rc, out, _ = run_cli(["list", f"--project={valid_flag_eq}", "--json"])
        assert rc == 0, out
        rc, out, _ = run_cli(["validate", f"--project={valid_flag_eq}", "--json", "--", str(valid_flag_eq / "godot.json")])
        assert rc == 0, out

        dup_json = tmp_path / "dup.json"
        dup_json.write_text('{"name":"a","version":"1.0.0"} trailing')
        rc, out, _ = run_cli(["validate", str(dup_json), "--json"])
        assert rc == 2, out

        deep_json = tmp_path / "deep.json"
        deep_json.write_text("[" * 200 + "0" + "]" * 200)
        rc, out, _ = run_cli(["validate", str(deep_json), "--json"])
        assert rc == 2, out

    print("[PASS] T86: ZIP bomb ratio, fake EOCD comment, strict JSON/SemVer & CLI flag errors")


def test_t87_concurrency_pipe_deadlock_and_eject():
    with tempfile.TemporaryDirectory(prefix="gdpm_t87_") as tmp:
        tmp_path = Path(tmp)
        store_dir = tmp_path / "store"
        proj = tmp_path / "proj"
        tool_dir = proj / "addons" / "noisy_tool"
        tool_dir.mkdir(parents=True)
        (proj / "godot.json").write_text(json.dumps({"name": "t87-proj", "version": "1.0.0"}))
        (tool_dir / "godot.json").write_text(json.dumps({
            "name": "noisy_tool",
            "version": "1.0.0",
            "bin": {"noisy": "bin/noisy.gd"},
        }))
        (tool_dir / "bin").mkdir()
        (tool_dir / "bin" / "noisy.gd").write_text("extends SceneTree\n")

        if os.name != "nt":
            fake_godot = tmp_path / "fake_godot.py"
            fake_godot.write_text(
                "#!/usr/bin/env python3\n"
                "import sys, threading\n"
                "chunk = b'A' * 16384\n"
                "def emit(stream):\n"
                "    for _ in range(12):\n"
                "        stream.write(chunk)\n"
                "        stream.flush()\n"
                "t1 = threading.Thread(target=emit, args=(sys.stdout.buffer,))\n"
                "t2 = threading.Thread(target=emit, args=(sys.stderr.buffer,))\n"
                "t1.start(); t2.start(); t1.join(); t2.join()\n"
            )
            os.chmod(fake_godot, 0o755)
            rc, out, err = run_cli(
                ["exec", "noisy", "--run", "--godot-bin", str(fake_godot), "--project", str(proj), "--json"],
                timeout=15,
            )
            assert rc == 0, out + err
            data = json.loads(out)["data"]
            assert data["executed"] is True and data["tool_exit_code"] == 0
            assert len(data["tool_stdout"]) == 12 * 16384
            assert len(data["tool_stderr"]) == 12 * 16384

        reg_dir = tmp_path / "reg"
        reg_dir.mkdir()
        exec_zip = reg_dir / "exec_pkg-1.0.0.zip"
        make_zip(
            exec_zip,
            [
                ("exec_pkg-1.0.0/godot.json", b'{"name":"exec_pkg","version":"1.0.0","executable_paths":["bin/run.sh"]}', 0o100644),
                ("exec_pkg-1.0.0/bin/run.sh", b"#!/bin/sh\necho ok\n", 0o100755),
            ],
        )

        class T87Handler(http.server.SimpleHTTPRequestHandler):
            def __init__(self, *args, **kwargs):
                super().__init__(*args, directory=str(reg_dir), **kwargs)

            def log_message(self, format, *args):
                pass

        server, port = start_handler_server("127.0.0.1", T87Handler)
        try:
            base_url = f"http://127.0.0.1:{port}"
            (reg_dir / "index.json").write_text(json.dumps({
                "index_version": 1,
                "name": "t87-reg",
                "layout": "inline",
                "packages": {"exec_pkg": {"latest": "1.0.0"}},
                "package_details": {
                    "exec_pkg": {
                        "schema_version": 1,
                        "name": "exec_pkg",
                        "versions": {
                            "1.0.0": {
                                "godot_version": ">=4.7.0 <5.0.0",
                                "download_url": f"{base_url}/exec_pkg-1.0.0.zip",
                                "archive_sha256": "",
                                "executable_paths": ["bin/run.sh"],
                            }
                        },
                    }
                },
            }))

            race_proj = tmp_path / "race_proj"
            race_proj.mkdir()
            (race_proj / "godot.json").write_text(json.dumps({
                "name": "race-proj",
                "version": "1.0.0",
                "registries": {"default": f"{base_url}/index.json"},
                "dependencies": {"exec_pkg": {"source": "registry", "version": "1.0.0"}},
            }))
            with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
                f1 = pool.submit(run_cli, ["install", "--project", str(race_proj), "--store-dir", str(store_dir), "--json"])
                f2 = pool.submit(run_cli, ["install", "--project", str(race_proj), "--store-dir", str(store_dir), "--json"])
                r1 = f1.result()
                r2 = f2.result()
            assert r1[0] == 0 and r2[0] == 0, f"Concurrent install failed: {r1} / {r2}"

            if os.name != "nt":
                run_sh = race_proj / "addons" / "exec_pkg" / "bin" / "run.sh"
                rc, out, _ = run_cli(["eject", "exec_pkg", "--project", str(race_proj), "--json"])
                assert rc == 0, out
                assert (run_sh.stat().st_mode & 0o111) != 0, f"eject dropped +x bit: {oct(run_sh.stat().st_mode)}"
        finally:
            server.shutdown()
            server.server_close()

        if os.name != "nt":
            ext_kit = tmp_path / "rel_kit"
            ext_kit.mkdir()
            (ext_kit / "hello.txt").write_text("rel_ok")
            exp_proj = tmp_path / "exp_proj"
            (exp_proj / "addons").mkdir(parents=True)
            rel_target = os.path.relpath(ext_kit, exp_proj / "addons")
            os.symlink(rel_target, exp_proj / "addons" / "rel_kit")
            (exp_proj / "godot.json").write_text(json.dumps({
                "name": "exp-proj",
                "version": "1.0.0",
                "dependencies": {"rel_kit": {"source": "local", "path": os.path.relpath(ext_kit, exp_proj), "link": True}},
            }))
            rc, out, _ = run_cli(["export-prepare", "--dereference", "--project", str(exp_proj), "--json"])
            assert rc == 0, out
            assert not (exp_proj / "addons" / "rel_kit").is_symlink()
            assert (exp_proj / "addons" / "rel_kit" / "hello.txt").read_text() == "rel_ok"

        if not SKIP_FFI:
            with PyGdpmClient(project=str(proj), config={"host_engine_flavor": "standard"}) as client:
                r_std = client.exec("list", host_engine_flavor="mono")
                r_after = client.exec("list")
                assert r_std["ok"] is True and r_after["ok"] is True
                assert r_after["data"]["host_engine_flavor"] == "standard", r_after

        miss_proj = tmp_path / "miss_exec"
        miss_proj.mkdir()
        (miss_proj / "godot.json").write_text(json.dumps({"name": "miss-exec", "version": "1.0.0"}))
        rc, out, _ = run_cli(["exec", "no_such_tool", "--run", "--project", str(miss_proj), "--json"])
        assert rc != 0 and json.loads(out)["ok"] is False, out

        rc, out, _ = run_cli(["override", "demo_pkg", "not-a-semver!!!", "--project", str(miss_proj), "--json"])
        assert rc == 2 and json.loads(out)["error"]["code"] == "ERR_INVALID_ARGS", out

        plan_proj = tmp_path / "plan_proj"
        plan_proj.mkdir()
        (plan_proj / "godot.json").write_text(json.dumps({"name": "plan-proj", "version": "1.0.0"}))
        for plan_cmd in (
            ["plan", "--project", str(plan_proj), "--store-dir", str(store_dir), "--json"],
            ["install", "--dry-run", "--project", str(plan_proj), "--store-dir", str(store_dir), "--json"],
        ):
            rc, out, _ = run_cli(plan_cmd)
            assert rc == 0, out
            assert not (plan_proj / "addons" / ".gdignore").exists(), f"{plan_cmd[0]} must not write .gdignore"

        fast_proj = tmp_path / "fast_proj"
        fast_proj.mkdir()
        (fast_proj / "godot.json").write_text(json.dumps({"name": "fast-proj", "version": "1.0.0"}))
        (fast_proj / "godot-lock.json").write_text(json.dumps({
            "lockfile_version": 1,
            "gdpm_version": "0.1.0",
            "godot_version_constraint": ">=4.7.0 <5.0.0",
            "manifest_hash": "sha256:" + "0" * 64,
            "root_dependencies": {},
            "packages": {
                "ghost_pkg": {
                    "version": "1.0.0",
                    "source": "registry",
                    "files": {"a.gd": {"sha256": "ab" + "0" * 62, "size": 7}},
                }
            },
        }))
        fast_store = tmp_path / "fast_store"
        (fast_store / "files").mkdir(parents=True)
        rc, out, _ = run_cli(["store", "verify", "--fast", "--project", str(fast_proj), "--store-dir", str(fast_store), "--json"])
        assert rc != 0 and json.loads(out)["error"]["code"] == "ERR_HASH_MISMATCH", out

    print("[PASS] T87: Pipe deadlock, concurrent install, eject +x, relative dereference & non-sticky flavor")


def test_t88_live_http_security_and_status_mapping():
    with tempfile.TemporaryDirectory(prefix="gdpm_t88_") as tmp:
        tmp_path = Path(tmp)
        store_dir = tmp_path / "store"
        recorded_b_headers = []
        recorded_a_headers = []
        port_b_holder = {"port": 0}

        class TargetBHandler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                recorded_b_headers.append({k.lower(): v for k, v in self.headers.items()})
                body = json.dumps({
                    "index_version": 1,
                    "name": "target-b",
                    "layout": "inline",
                    "packages": {},
                    "package_details": {},
                }).encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, format, *args):
                pass

        class OriginAHandler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                if self.path == "/redirect-cross/index.json":
                    recorded_a_headers.append({k.lower(): v for k, v in self.headers.items()})
                    self.send_response(302)
                    self.send_header("Location", f"http://localhost:{port_b_holder['port']}/index.json")
                    self.end_headers()
                    return
                if self.path == "/redirect-file/index.json":
                    self.send_response(302)
                    self.send_header("Location", "file:///etc/passwd")
                    self.end_headers()
                    return
                if self.path.startswith("/loop/"):
                    hop = int(self.path.split("/")[2])
                    self.send_response(302)
                    self.send_header("Location", f"/loop/{hop + 1}/index.json")
                    self.end_headers()
                    return
                if self.path == "/s401/index.json":
                    self.send_response(401)
                    self.end_headers()
                    return
                if self.path == "/s429/index.json":
                    self.send_response(429)
                    self.send_header("Retry-After", "0")
                    self.end_headers()
                    return
                if self.path == "/s503/index.json":
                    self.send_response(503)
                    self.end_headers()
                    return
                self.send_response(404)
                self.end_headers()

            def log_message(self, format, *args):
                pass

        srv_b, port_b = start_handler_server("127.0.0.1", TargetBHandler)
        port_b_holder["port"] = port_b
        srv_a, port_a = start_handler_server("127.0.0.1", OriginAHandler)
        try:
            env = os.environ.copy()
            env["GDPM_RETRY_BASE_MS"] = "0"
            base_a = f"http://127.0.0.1:{port_a}"

            cross_proj = tmp_path / "cross_proj"
            cross_proj.mkdir()
            (cross_proj / ".gdpmrc").write_text('[registry "default"]\ntoken = "super-secret-t88"\n')
            (cross_proj / "godot.json").write_text(json.dumps({
                "name": "cross-proj",
                "version": "1.0.0",
                "registries": {"default": f"{base_a}/redirect-cross/index.json"},
                "dependencies": {"nope": {"source": "registry", "version": "1.0.0"}},
            }))
            rc, out, _ = run_cli(["search", "nope", "--project", str(cross_proj), "--json"], env=env)
            assert rc == 0, out
            assert recorded_a_headers and "authorization" in recorded_a_headers[0], recorded_a_headers
            assert recorded_b_headers, "Expected cross-host redirect to hit server B"
            for hdr_name in ("authorization", "proxy-authorization", "cookie"):
                assert hdr_name not in recorded_b_headers[0], f"{hdr_name} leaked across hosts: {recorded_b_headers[0]}"

            def check_case(name, reg_url, expected_code, expected_substr=""):
                proj = tmp_path / name
                proj.mkdir()
                (proj / "godot.json").write_text(json.dumps({
                    "name": name,
                    "version": "1.0.0",
                    "registries": {"default": reg_url},
                    "dependencies": {"pkg": {"source": "registry", "version": "1.0.0"}},
                }))
                rc_c, out_c, _ = run_cli(["install", "--project", str(proj), "--store-dir", str(store_dir), "--json"], env=env)
                parsed = json.loads(out_c)
                assert rc_c != 0 and parsed["error"]["code"] == expected_code, f"{name}: rc={rc_c} out={out_c}"
                if expected_substr:
                    assert expected_substr in parsed["error"]["message"].lower(), f"{name}: {parsed}"

            check_case("redir_file", f"{base_a}/redirect-file/index.json", "ERR_NETWORK_TIMEOUT", "forbidden scheme")
            check_case("redir_loop", f"{base_a}/loop/0/index.json", "ERR_NETWORK_TIMEOUT", "redirect")
            check_case("http_401", f"{base_a}/s401/index.json", "ERR_AUTH_REQUIRED")
            check_case("http_429", f"{base_a}/s429/index.json", "ERR_RATE_LIMITED")
            check_case("http_503", f"{base_a}/s503/index.json", "ERR_UPSTREAM_5XX")
        finally:
            srv_a.shutdown()
            srv_a.server_close()
            srv_b.shutdown()
            srv_b.server_close()

    print("[PASS] T88: Cross-host redirect header stripping, forbidden scheme, loop cap & 401/429/503 mapping")


def test_t89_multi_runtime_sdk_safety():
    if SKIP_FFI:
        print("[SKIP] T89: Multi-runtime FFI/SDK safety skipped under ASan host")
        return

    with tempfile.TemporaryDirectory(prefix="gdpm_t89_") as tmp:
        tmp_path = Path(tmp)
        proj = tmp_path / "proj"
        proj.mkdir()
        (proj / "godot.json").write_text(json.dumps({"name": "t89-proj", "version": "1.0.0"}))

        client = PyGdpmClient(project=str(proj))
        client.close()
        raised = False
        try:
            client.exec("list")
        except RuntimeError:
            raised = True
        assert raised, "Expected closed Python GdpmClient to raise RuntimeError"

        with PyGdpmClient(project=str(proj)) as active_client:
            res_upd = active_client.plan_and_apply(mode="update")
            assert isinstance(res_upd, dict) and "ok" in res_upd

        fake_crash_bin = tmp_path / "crash_bin.py"
        fake_crash_bin.write_text("#!/usr/bin/env python3\nimport sys\nsys.stdout.write('NOT_JSON_CRASH')\nsys.exit(1)\n")
        if os.name != "nt":
            os.chmod(fake_crash_bin, 0o755)

        node_script = (
            f"import assert from 'node:assert/strict';\n"
            f"import {{ GdpmClient }} from '{(REPO / 'bindings/nodejs/index.mjs').as_uri()}';\n"
            f"const c = new GdpmClient('{proj.as_posix()}', '{GDPM_BIN.as_posix()}');\n"
            f"const dlxRes = await c.dlx('missing-tool', ['--', '--flag-a']);\n"
            f"assert.equal(dlxRes.ok, false);\n"
            f"const ovRes = await c.override('demo_pkg', undefined);\n"
            f"assert.equal(typeof ovRes.ok, 'boolean');\n"
            f"let ovFlagBlocked = false;\n"
            f"try {{ await c.override('demo_pkg', '--remove'); }} catch (e) {{ ovFlagBlocked = true; }}\n"
            f"assert.equal(ovFlagBlocked, true, 'override must reject leading-dash version arg');\n"
            f"const bad = new GdpmClient('{proj.as_posix()}', '{fake_crash_bin.as_posix()}');\n"
            f"let threw = false;\n"
            f"try {{ await bad.list(); }} catch (e) {{ threw = true; }}\n"
            f"assert.equal(threw, true, 'Non-JSON crash must reject');\n"
        )
        np = subprocess.run(["node", "--input-type=module", "-e", node_script], capture_output=True, text=True, timeout=30)
        assert np.returncode == 0, f"Node SDK safety failed:\n{np.stdout}\n{np.stderr}"

        win_cgo_cc = shutil.which("gcc") or shutil.which("clang")
        if shutil.which("go") and (sys.platform != "win32" or bool(win_cgo_cc)):
            go_env = os.environ.copy()
            go_env["CGO_ENABLED"] = "1"
            if sys.platform == "win32":
                go_env["CGO_LDFLAGS"] = f"-L{BUILD_DIR.as_posix()} -lgdpm_core"
                go_env["PATH"] = f"{BUILD_DIR}{os.pathsep}{go_env.get('PATH', '')}"
                if win_cgo_cc:
                    go_env["CC"] = win_cgo_cc
                go_env.pop("CXX", None)
            else:
                go_env["CGO_LDFLAGS"] = f"-L{BUILD_DIR} -lgdpm_core -Wl,-rpath,{BUILD_DIR}"
            go_env["GDPM_BUILD_DIR"] = str(BUILD_DIR)
            gp = subprocess.run(
                ["go", "test", "-race", "-v", "./..."],
                cwd=REPO / "bindings" / "go",
                env=go_env,
                capture_output=True,
                text=True,
                timeout=120,
            )
            assert gp.returncode == 0, f"Go -race failed:\n{gp.stdout}\n{gp.stderr}"

    print("[PASS] T89: Python closed-client/plan_and_apply, Node dlx/override/crash & Go -race")


def test_t90_gdscript_fallback_hardening():
    godot_bin = shutil.which("godot")
    if not godot_bin:
        print("[SKIP] T90: godot binary not found on PATH")
        return

    with tempfile.TemporaryDirectory(prefix="gdpm_t90_") as tmp:
        tmp_path = Path(tmp)
        proj = tmp_path / "godot_proj"
        proj.mkdir()
        (proj / "project.godot").write_text('config_version=5\n[application]\nconfig/name="T90"\n')
        shutil.copytree(REPO / "addons" / "gdpm", proj / "addons" / "gdpm")

        harness = tmp_path / "t90_unit.gd"
        harness.write_text(
            "extends SceneTree\n\n"
            "const CasStoreScript := preload(\"res://addons/gdpm/core/cas_store.gd\")\n"
            "const InstallerScript := preload(\"res://addons/gdpm/core/installer.gd\")\n"
            "const LinkerScript := preload(\"res://addons/gdpm/core/linker.gd\")\n"
            "const SemverScript := preload(\"res://addons/gdpm/core/semver.gd\")\n\n"
            "func _init() -> void:\n"
            "\tvar ok := _run_all()\n"
            "\tif ok:\n"
            "\t\tprint(\"T90_UNIT_OK\")\n"
            "\tquit(0 if ok else 1)\n\n"
            "func _fail(msg: String) -> bool:\n"
            "\tprinterr(\"T90 FAIL: \" + msg)\n"
            "\treturn false\n\n"
            "func _run_all() -> bool:\n"
            "\tvar root := ProjectSettings.globalize_path(\"res://\").rstrip(\"/\")\n"
            "\tvar empty_file := root + \"/empty.bin\"\n"
            "\tvar ef := FileAccess.open(empty_file, FileAccess.WRITE)\n"
            "\tef.close()\n"
            "\tvar empty_expected := \"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855\"\n"
            "\tvar empty_bytes_sha: String = CasStoreScript.sha256_bytes(PackedByteArray())\n"
            "\tif empty_bytes_sha != empty_expected:\n"
            "\t\treturn _fail(\"0-byte sha256_bytes mismatch: \" + empty_bytes_sha)\n"
            "\tvar empty_file_sha: String = InstallerScript._sha256_file(empty_file)\n"
            "\tif empty_file_sha != empty_expected:\n"
            "\t\treturn _fail(\"0-byte _sha256_file mismatch: \" + empty_file_sha)\n"
            "\tif SemverScript.satisfies(\"1.2.0-alpha.1\", \"^1.0.0\"):\n"
            "\t\treturn _fail(\"SemVer ^1.0.0 must reject prerelease 1.2.0-alpha.1\")\n"
            "\tvar dang_link := root + \"/dangling_link\"\n"
            "\tif OS.get_name() == \"Windows\":\n"
            "\t\tvar dang_target := root + \"/dangling_target\"\n"
            "\t\tDirAccess.make_dir_recursive_absolute(dang_target)\n"
            "\t\tvar mk_res := LinkerScript.create_dir_link(dang_link, dang_target)\n"
            "\t\tif not mk_res.ok:\n"
            "\t\t\treturn _fail(\"create_dir_link failed on Windows: \" + str(mk_res.message))\n"
            "\t\tDirAccess.remove_absolute(dang_target)\n"
            "\telse:\n"
            "\t\tOS.execute(\"ln\", [\"-s\", root + \"/does_not_exist\", dang_link])\n"
            "\tif not LinkerScript.is_link_path(dang_link + \"/\"):\n"
            "\t\treturn _fail(\"is_link_path failed on dangling symlink with trailing slash\")\n"
            "\tvar rm_dang := LinkerScript.safe_remove_path(dang_link)\n"
            "\tif not rm_dang.ok:\n"
            "\t\treturn _fail(\"safe_remove_path failed on dangling link: \" + str(rm_dang.message))\n"
            "\treturn true\n"
        )
        proc = subprocess.run(
            [godot_bin, "--headless", "--path", str(proj), "-s", str(harness)],
            stdin=subprocess.DEVNULL,
            capture_output=True,
            text=True,
            timeout=60,
        )
        assert proc.returncode == 0, f"T90 unit harness failed:\n{proc.stdout}\n{proc.stderr}"
        assert "T90_UNIT_OK" in proc.stdout, f"T90 unit harness missed sentinel:\n{proc.stdout}\n{proc.stderr}"
        assert "SCRIPT ERROR" not in proc.stderr, f"T90 unit harness script error:\n{proc.stderr}"
        assert "Failed to load script" not in proc.stderr, f"T90 unit harness load error:\n{proc.stderr}"

        gd_store = tmp_path / "t90_store"
        local_dep = proj / "local_src"
        local_dep.mkdir()
        (local_dep / "mod.gd").write_text("extends Node\n", encoding="utf-8")
        (local_dep / ".hidden").write_text("dotfile", encoding="utf-8")
        (proj / "godot.json").write_text(json.dumps({
            "name": "t90",
            "version": "1.0.0",
            "dependencies": {"loc_copy": {"source": "local", "path": "local_src", "link": False}},
        }), encoding="utf-8")

        def run_gd(user_args):
            cli_proc = subprocess.run(
                [godot_bin, "--headless", "--path", str(proj), "--script", "res://addons/gdpm/cli.gd", "--"] + user_args,
                stdin=subprocess.DEVNULL,
                capture_output=True,
                text=True,
                timeout=60,
            )
            assert "SCRIPT ERROR" not in cli_proc.stderr, f"T90 CLI script error:\n{cli_proc.stderr}"
            assert "Failed to load script" not in cli_proc.stderr, f"T90 CLI load error:\n{cli_proc.stderr}"
            json_line = next(line for line in reversed(cli_proc.stdout.splitlines()) if line.strip().startswith("{"))
            return cli_proc.returncode, json.loads(json_line)

        rc_rem, rem_res = run_gd(["remove", "../../evil", "--json"])
        assert rc_rem != 0 and rem_res["ok"] is False, f"remove ../../evil must be rejected: {rem_res}"
        rc_inst, inst_res = run_gd(["install", "--store-dir", str(gd_store), "--json"])
        assert rc_inst == 0 and inst_res["ok"] is True, f"initial local install failed: {inst_res}"
        assert (proj / "addons" / "loc_copy" / ".hidden").exists(), "hidden dotfile not copied"
        rc_ci, ci_res = run_gd(["ci-install", "--offline", "--store-dir", str(gd_store), "--json"])
        assert rc_ci == 0 and ci_res["ok"] is True, f"offline ci-install failed: {ci_res}"
        assert (proj / "addons" / "loc_copy" / "mod.gd").exists(), "offline ci-install dropped non-linked local dep"
        rc_ej, ej_res = run_gd(["eject", "loc_copy", "--json"])
        assert rc_ej == 0 and ej_res["ok"] is True, f"eject failed: {ej_res}"
        assert (proj / ".godot_pm" / "ejected.json").exists(), "ejected.json missing after eject"
        (proj / "addons" / "loc_copy" / "mod.gd").write_text("# edited\n", encoding="utf-8")
        rc_inst2, inst2_res = run_gd(["install", "--store-dir", str(gd_store), "--json"])
        assert rc_inst2 == 0 and inst2_res["ok"] is True, f"post-eject install failed: {inst2_res}"
        assert (proj / "addons" / "loc_copy" / "mod.gd").read_text(encoding="utf-8") == "# edited\n", "install overwrote ejected package"

    print("[PASS] T90: Pure GDScript fallback hardening on live Godot")


def test_t91_pages_and_playground_hardening():
    with tempfile.TemporaryDirectory(prefix="gdpm_t91_") as tmp:
        tmp_path = Path(tmp)
        out_dir = tmp_path / "site"
        build_pages_site.build_site(REPO, out_dir, "https://chaslui.github.io/gdpm")
        html_files = sorted(out_dir.rglob("*.html"))
        assert html_files, "Expected generated HTML pages"
        for html_file in html_files:
            raw = html_file.read_bytes()
            assert b"\x00" not in raw, f"NUL byte leaked in {html_file}"

        rendered_xss, _title, _toc, _summary = pages_markdown.convert_markdown_to_html(
            "[click](javascript:alert(1)) [data](data:text/html,evil)",
            REPO / "README.md",
            "index.html",
            REPO,
            {},
        )
        assert "javascript:" not in rendered_xss.lower(), rendered_xss
        assert "data:text/html" not in rendered_xss.lower(), rendered_xss

        rendered_nul, _t2, _toc2, _s2 = pages_markdown.convert_markdown_to_html(
            "[ok](https://example.com/?a=1\x00&b=2) ![GDPMTOKEN0](https://example.com/a.png)",
            REPO / "README.md",
            "index.html",
            REPO,
            {},
        )
        assert "\x00" not in rendered_nul, rendered_nul

        cli_schema_html = (out_dir / "skills" / "gdpm" / "references" / "cli-json-schema.html").read_text(encoding="utf-8")
        assert "<tbody></tbody>" not in cli_schema_html.replace("\n", "").replace(" ", ""), "Empty <tbody> in cli-json-schema.html"

        xss_dir = tmp_path / "xss_site"
        shutil.copytree(out_dir, xss_dir)
        idx_file = xss_dir / "index.html"
        idx_file.write_text(
            idx_file.read_text(encoding="utf-8") + "\n<img src=x onerror=alert(1)>\n",
            encoding="utf-8",
        )
        xss_errs = build_pages_site.verify_built_site(xss_dir, REPO)
        assert any("onerror" in item.lower() or "event" in item.lower() or "handler" in item.lower() for item in xss_errs), xss_errs

        script_dir = tmp_path / "script_site"
        shutil.copytree(out_dir, script_dir)
        s_idx = script_dir / "index.html"
        s_idx.write_text(
            s_idx.read_text(encoding="utf-8") + "\n<script>alert(1)</script>\n",
            encoding="utf-8",
        )
        script_errs = build_pages_site.verify_built_site(script_dir, REPO)
        assert any("script" in item.lower() for item in script_errs), script_errs

        schemas_html = (out_dir / "schemas" / "index.html").read_text(encoding="utf-8")
        assert "--schema lock" in schemas_html, "Missing --schema lock alias in schemas/index.html"

        not_found_html = (out_dir / "404.html").read_text(encoding="utf-8")
        assert "/gdpm/" in not_found_html, "404.html missing base_path_prefix"

        lock_file = tmp_path / "godot-lock.json"
        lock_file.write_text(json.dumps({
            "lockfile_version": 1,
            "gdpm_version": "0.1.0",
            "godot_version_constraint": ">=4.7.0 <5.0.0",
            "manifest_hash": "sha256:" + "0" * 64,
            "root_dependencies": {},
            "packages": {},
        }))
        for alias in ("godot-lock", "lock"):
            rc, out, _ = run_cli(["validate", str(lock_file), "--schema", alias, "--json"])
            assert rc == 0, f"validate --schema {alias} failed: {out}"

        worker_js = (REPO / "web" / "playground" / "worker.js").as_posix()
        node_script = (
            "import assert from 'node:assert/strict';\n"
            "import fs from 'node:fs';\n"
            "import vm from 'node:vm';\n"
            f"const code = fs.readFileSync('{worker_js}', 'utf8');\n"
            "const sent = [];\n"
            "const sandbox = {\n"
            "  self: { postMessage: (m) => sent.push(m), onmessage: null },\n"
            "  console,\n"
            "  TextDecoder,\n"
            "  TextEncoder,\n"
            "  Uint8Array,\n"
            "  Promise,\n"
            "  performance,\n"
            "  importScripts: () => {},\n"
            "};\n"
            "vm.runInNewContext(code, sandbox);\n"
            "assert.equal(sandbox.normalizeWorkspacePath('/workspace/../etc/passwd'), '');\n"
            "assert.equal(sandbox.normalizeWorkspacePath('/workspace/foo\\\\bar'), '');\n"
            "assert.equal(sandbox.normalizeReadablePath('/store/../etc/passwd'), '');\n"
            "assert.equal(sandbox.normalizeReadablePath('/workspace/godot.json'), '/workspace/godot.json');\n"
        )
        np = subprocess.run(["node", "--input-type=module", "-e", node_script], capture_output=True, text=True, timeout=15)
        assert np.returncode == 0, f"worker.js path traversal check failed:\n{np.stdout}\n{np.stderr}"

    print("[PASS] T91: Pages NUL/XSS/alias/404 checks & Playground worker.js traversal guard")


def test_t92_guard_hook_and_hygiene_hardening():
    hook_script = REPO / "scripts" / "agent_guard_hook.py"

    def run_hook(cmd_text: str) -> dict:
        payload = json.dumps({"tool_name": "Bash", "tool_input": {"command": cmd_text}})
        proc = subprocess.run(
            [sys.executable, str(hook_script), "--harness", "claude"],
            input=payload,
            capture_output=True,
            text=True,
            timeout=15,
        )
        assert proc.returncode == 0, f"Hook failed: {proc.stderr}"
        return json.loads(proc.stdout)

    def is_denied(res: dict) -> bool:
        return res.get("hookSpecificOutput", {}).get("permissionDecision") == "deny"

    pem_marker = "-----BEGIN " + "PRIVATE KEY-----"
    blocked_commands = [
        "GDPM_ALLOW_MAIN_PUSH=1 git push --force origin main",
        "git -C . push --force",
        "git push origin +main",
        "git reset HEAD --hard",
        "git clean -f -d",
        "git clean -f",
        "git branch -D -- main",
        "rm -r -f ./addons",
        "rm -r ./addons",
        'sh -c "git reset --hard"',
        'eval "rm -rf addons"',
        "echo $(git push --force origin feat)",
        f"cat <<'EOF'\n{pem_marker}\nEOF",
    ]
    for cmd_text in blocked_commands:
        res = run_hook(cmd_text)
        assert is_denied(res), f"Guard hook failed to block: {cmd_text} -> {res}"

    malformed_proc = subprocess.run(
        [sys.executable, str(hook_script), "--harness", "claude"],
        input="{broken",
        capture_output=True,
        text=True,
        timeout=15,
    )
    assert malformed_proc.returncode == 0 and is_denied(json.loads(malformed_proc.stdout)), malformed_proc.stdout

    allowed_res = run_hook('git commit -m "block git reset --hard"')
    assert not is_denied(allowed_res), f"Guard hook falsely blocked quoted commit message: {allowed_res}"

    import _audit_common  # noqa: E402
    import check_github_hygiene  # noqa: E402

    quoted_mac = '"/Users/' + 'alice"'
    escaped_win = '"C:\\\\Users\\\\' + 'alice\\\\proj"'
    masked_user = "/Users/" + "alice/x # <user>"
    for sample_line in (quoted_mac, escaped_win, masked_user):
        p_issues = _audit_common.scan_text_privacy(sample_line, "probe.txt")
        assert any("personal path" in item for item in p_issues), f"Missed privacy leak {sample_line!r}: {p_issues}"

    with tempfile.TemporaryDirectory(prefix="gdpm_t92_wf_") as wf_tmp:
        wf_root = Path(wf_tmp)
        wf_dir = wf_root / ".github" / "workflows"
        wf_dir.mkdir(parents=True)
        wf_file = wf_dir / "bad.yml"
        pin = "actions/github-script@3a2844b7e9c422d3c10d287c895573f7108da1b3 # v9.0.0"
        multi_expr = "${{\n  github.event.pull_request.title\n}}"
        wf_file.write_text(
            "name: bad\n"
            "on: [push, pull_request_target]\n"
            "permissions: write-all\n"
            "jobs:\n"
            "  a:\n"
            "    runs-on: ubuntu-latest\n"
            "    timeout-minutes: true\n"
            "    steps:\n"
            f"      - run: |\n          echo {multi_expr.replace(chr(10), chr(10) + '          ')}\n"
            f"      - uses: {pin}\n"
            "        with:\n"
            f"          script: |\n            console.log(`{multi_expr.replace(chr(10), chr(10) + '            ')}`)\n",
            encoding="utf-8",
        )
        wf_issues = check_github_hygiene.audit_workflow_file(wf_file, wf_root)
        assert any("pull_request_target" in x for x in wf_issues), wf_issues
        assert any("write-all" in x for x in wf_issues), wf_issues
        assert any("timeout-minutes" in x for x in wf_issues), wf_issues
        assert sum(1 for x in wf_issues if "untrusted expression interpolation" in x) >= 2, wf_issues

        prev_yaml_mod = sys.modules.get("yaml", False)
        sys.modules["yaml"] = None
        try:
            import check_agent_environment  # noqa: E402

            wf_issues_noyaml = check_github_hygiene.audit_workflow_file(wf_file, wf_root)
            assert any("pull_request_target" in x for x in wf_issues_noyaml), wf_issues_noyaml
            assert any("write-all" in x for x in wf_issues_noyaml), wf_issues_noyaml
            assert any("timeout-minutes" in x for x in wf_issues_noyaml), wf_issues_noyaml
            assert sum(1 for x in wf_issues_noyaml if "untrusted expression interpolation" in x) >= 2, wf_issues_noyaml
            repo_issues_noyaml = check_github_hygiene.audit_repository(REPO)
            assert not repo_issues_noyaml, repo_issues_noyaml
            agent_env_noyaml = check_agent_environment.audit_repository(REPO)
            assert not agent_env_noyaml, agent_env_noyaml
        finally:
            if prev_yaml_mod is False:
                sys.modules.pop("yaml", None)
            else:
                sys.modules["yaml"] = prev_yaml_mod

    assert _audit_common.scan_text_privacy('var home = "/home/web_user/work";', "gdpm.js") == []

    opt_env = os.environ.copy()
    opt_env["PYTHONOPTIMIZE"] = "1"
    opt_proc = subprocess.run(
        [sys.executable, str(REPO / "scripts" / "verify_local.py"), "--static-only"],
        cwd=REPO,
        env=opt_env,
        capture_output=True,
        text=True,
        timeout=60,
    )
    assert opt_proc.returncode == 0, f"PYTHONOPTIMIZE=1 static audit failed:\n{opt_proc.stdout}\n{opt_proc.stderr}"
    req_proc = subprocess.run(
        [sys.executable, "-O", "-c", "import sys; sys.path.insert(0,'scripts'); import verify_local; verify_local.require(False,'boom')"],
        cwd=REPO,
        capture_output=True,
        text=True,
        timeout=15,
    )
    assert req_proc.returncode != 0 and "boom" in req_proc.stderr, req_proc.stderr

    import importlib.machinery
    import importlib.util

    hook_file = REPO / ".githooks" / "pre-commit"
    loader = importlib.machinery.SourceFileLoader("gdpm_pre_commit", str(hook_file))
    spec = importlib.util.spec_from_loader("gdpm_pre_commit", loader)
    pre_commit = importlib.util.module_from_spec(spec)
    loader.exec_module(pre_commit)
    audit_common = pre_commit._load_audit_common(REPO)
    assert pre_commit.FALLBACK_PERSONAL_PATH_PATTERN.pattern == _audit_common.PERSONAL_PATH_PATTERN.pattern
    sample = b"ghp_dummy_token_for_test " + b"ghp_" + b"1234567890abcdef1234\n"
    issues = pre_commit.check_staged_content("sample.txt", sample, audit_common=audit_common)
    assert any("secret" in item.lower() for item in issues), f"pre-commit missed secret after dummy token: {issues}"

    sync_proc = subprocess.run(
        [sys.executable, str(REPO / "scripts" / "sync_embedded_schemas.py"), "--check"],
        capture_output=True,
        text=True,
        timeout=15,
    )
    assert sync_proc.returncode == 0, f"sync_embedded_schemas --check failed:\n{sync_proc.stdout}\n{sync_proc.stderr}"

    import verify_local  # noqa: E402

    live_worker = (REPO / "web" / "playground" / "worker.js").read_text(encoding="utf-8")
    assert verify_local._audit_worker_wasm_ownership_and_registry(live_worker) == []
    bad_df_worker = (
        "const resPtr = wasmModule._gdpm_wasm_exec_with_config(cfgPtr, reqPtr);\n"
        "wasmModule._gdpm_wasm_free(resPtr);\n"
        "const idx = { package_details: {} };\n"
        "writeTextFile('/registry/index.json', '{}');\n"
    )
    df_issues = verify_local._audit_worker_wasm_ownership_and_registry(bad_df_worker)
    assert any("double-free" in item for item in df_issues), df_issues
    bad_dep_worker = (
        'const idx = { package_details: { a: { versions: { "1.0.0": { '
        'dependencies: { b: { source: "registry", version: "^1.0.0" } } } } } } };\n'
        "writeTextFile('/registry/index.json', '{}');\n"
    )
    dep_issues = verify_local._audit_worker_wasm_ownership_and_registry(bad_dep_worker)
    assert any("package_details" in item and "dependencies" in item for item in dep_issues), dep_issues

    assert verify_local._audit_version_ssot(REPO) == []
    version_fixture_files = (
        "core_cpp/src/engine.hpp",
        "core_cpp/CMakeLists.txt",
        "core_cpp/src/http_client.hpp",
        "addons/gdpm/cli.gd",
        "addons/gdpm/core/gdpm_result.gd",
        "addons/gdpm/godot.json",
        "addons/gdpm/plugin.cfg",
        "addons/gdpm/ui/gdpm_panel.gd",
        "bindings/go/gdpm_cgo.go",
        "bindings/go/gdpm_wazero.go",
        "bindings/nodejs/package.json",
        "bindings/python/pyproject.toml",
        "bindings/rust/Cargo.toml",
        "tests/test_wasm_runtime.mjs",
        "CHANGELOG.md",
        "docs/zh-CN/CHANGELOG.md",
    )
    with tempfile.TemporaryDirectory(prefix="gdpm_t92_ver_") as ver_tmp:
        ver_root = Path(ver_tmp)
        for rel in version_fixture_files:
            dst = ver_root / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(REPO / rel, dst)
        assert verify_local._audit_version_ssot(ver_root) == []

        import re

        eng_txt = (ver_root / "core_cpp/src/engine.hpp").read_text(encoding="utf-8")
        ver_m = re.search(r'kGdpmVersion\s*=\s*"([^"]+)"', eng_txt)
        assert ver_m is not None
        live_ver = ver_m.group(1)

        ua_path = ver_root / "core_cpp/src/http_client.hpp"
        ua_orig = ua_path.read_text(encoding="utf-8")
        ua_path.write_text(ua_orig.replace(f"gdpm/{live_ver}", "gdpm/0.0.0", 1), encoding="utf-8")
        assert any("http_client.hpp" in item for item in verify_local._audit_version_ssot(ver_root))
        ua_path.write_text(ua_orig, encoding="utf-8")

        panel_path = ver_root / "addons/gdpm/ui/gdpm_panel.gd"
        panel_orig = panel_path.read_text(encoding="utf-8")
        panel_path.write_text(panel_orig.replace(f"gdpm {live_ver} | Ready", "gdpm 0.0.0 | Ready", 1), encoding="utf-8")
        assert any("gdpm_panel.gd" in item for item in verify_local._audit_version_ssot(ver_root))
        panel_path.write_text(panel_orig, encoding="utf-8")

        cl_path = ver_root / "CHANGELOG.md"
        cl_orig = cl_path.read_text(encoding="utf-8")
        cl_path.write_text(cl_orig.replace(f"## [{live_ver}]", "## [0.0.0]", 1), encoding="utf-8")
        assert any("CHANGELOG.md" in item for item in verify_local._audit_version_ssot(ver_root))
        cl_path.write_text(cl_orig, encoding="utf-8")

        wasm_manifest = ver_root / "build/wasm/manifest.json"
        wasm_manifest.parent.mkdir(parents=True, exist_ok=True)
        wasm_manifest.write_text(json.dumps({"core_version": "0.0.0"}), encoding="utf-8")
        wasm_issues = verify_local._audit_version_ssot(ver_root)
        assert any("build/wasm/manifest.json" in item and "0.0.0" in item for item in wasm_issues), wasm_issues

    ascii_env = os.environ.copy()
    ascii_env["PYTHONIOENCODING"] = "ascii:strict"
    ascii_env["PYTHONUTF8"] = "0"
    doc_proc = subprocess.run(
        [sys.executable, str(REPO / "scripts" / "doctor_agents.py"), "--portable", "--json"],
        cwd=REPO,
        env=ascii_env,
        capture_output=True,
        text=True,
        encoding="utf-8",
    )
    assert doc_proc.returncode == 0, f"T92 doctor_agents ASCII stdio failed: {doc_proc.stderr}"
    doc_report = json.loads(doc_proc.stdout)
    assert doc_report.get("ok") is True and isinstance(doc_report.get("harnesses"), dict), doc_report

    print("[PASS] T92: agent_guard_hook, pre-commit real-after-dummy secret & embedded schema sync")


def test_t93_community_registry_integration():
    import hashlib

    with tempfile.TemporaryDirectory(prefix="gdpm_t93_") as tmp:
        tmp_path = Path(tmp)
        store_dir = tmp_path / "store"
        reg_dir = tmp_path / "community_reg"
        reg_dir.mkdir()

        def zip_sha(path: Path) -> str:
            return hashlib.sha256(path.read_bytes()).hexdigest()

        beehave_293 = reg_dir / "beehave-2.9.3.zip"
        make_zip(
            beehave_293,
            [
                ("beehave-2.9.3/addons/beehave/plugin.cfg", b'[plugin]\nname="Beehave"\nversion="2.9.3"\n', 0o100644),
                ("beehave-2.9.3/addons/beehave/beehave.gd", b"extends Node\n", 0o100644),
            ],
        )
        beehave_294 = reg_dir / "beehave-2.9.4.zip"
        make_zip(
            beehave_294,
            [
                ("beehave-2.9.4/addons/beehave/plugin.cfg", b'[plugin]\nname="Beehave"\nversion="2.9.4"\n', 0o100644),
                ("beehave-2.9.4/addons/beehave/beehave.gd", b"extends Node\n", 0o100644),
            ],
        )
        limbo_090 = reg_dir / "limbo_console-0.9.0.zip"
        make_zip(
            limbo_090,
            [
                ("addons/limbo_console/plugin.cfg", b'[plugin]\nname="LimboConsole"\nversion="0.9.0"\n', 0o100644),
                ("addons/limbo_console/limbo.gd", b"extends Node\n", 0o100644),
            ],
        )
        world_brush_040 = reg_dir / "world_brush-0.4.0.zip"
        make_zip(
            world_brush_040,
            [
                ("world_brush-0.4.0/addons/world_brush/plugin.cfg", b'[plugin]\nname="WorldBrush"\nversion="0.4.0"\n', 0o100644),
            ],
        )
        bad_sub_100 = reg_dir / "bad_sub-1.0.0.zip"
        make_zip(
            bad_sub_100,
            [("bad_sub-1.0.0/wrong_dir/foo.gd", b"extends Node\n", 0o100644)],
        )

        reg_base = reg_dir.as_uri()
        reg_url = f"{reg_base}/index.json"
        beehave_store_url = "https://store.godotengine.org/asset/bitbrain/beehave/"
        limbo_store_url = "https://store.godotengine.org/asset/limbonaut/limbo_console/"
        index_doc = {
            "index_version": 1,
            "name": "gdpm-registry-mock",
            "layout": "inline",
            "packages": {
                "beehave": {
                    "latest": "2.9.3",
                    "description": "Behavior tree addon for Godot NPCs.",
                    "godot_versions": ">=4.2.0 <5.0.0",
                    "tags": ["ai", "gameplay"],
                    "bridge_source": "asset_store",
                },
                "limbo_console": {
                    "latest": "0.9.0",
                    "description": "In-game console overlay.",
                    "godot_versions": ">=4.3.0 <5.0.0",
                    "tags": ["debug", "editor"],
                    "bridge_source": "asset_store",
                },
                "world_brush": {
                    "latest": "0.4.0",
                    "description": "Terrain painting tool.",
                    "godot_versions": ">=4.7.1 <=4.8.0",
                    "tags": ["3d", "level-design"],
                    "bridge_source": "assetlib",
                },
                "bad_sub": {
                    "latest": "1.0.0",
                    "description": "Archive missing declared subfolder.",
                    "godot_versions": ">=4.0.0 <5.0.0",
                    "tags": ["broken"],
                    "bridge_source": "assetlib",
                },
            },
            "package_details": {
                "beehave": {
                    "schema_version": 1,
                    "name": "beehave",
                    "description": "Behavior tree addon for Godot NPCs.",
                    "latest": "2.9.3",
                    "store_url": beehave_store_url,
                    "bridge": {"type": "asset_store", "store_url": beehave_store_url},
                    "versions": {
                        "2.9.3": {
                            "download_url": f"{reg_base}/beehave-2.9.3.zip",
                            "archive_sha256": zip_sha(beehave_293),
                            "strip_single_root": True,
                            "subfolder": "addons/beehave",
                            "godot_version": ">=4.2.0 <5.0.0",
                        }
                    },
                },
                "limbo_console": {
                    "schema_version": 1,
                    "name": "limbo_console",
                    "description": "In-game console overlay.",
                    "latest": "0.9.0",
                    "store_url": limbo_store_url,
                    "bridge": {"type": "asset_store", "store_url": limbo_store_url},
                    "versions": {
                        "0.9.0": {
                            "download_url": f"{reg_base}/limbo_console-0.9.0.zip",
                            "archive_sha256": zip_sha(limbo_090),
                            "strip_single_root": False,
                            "subfolder": "addons/limbo_console",
                            "godot_version": ">=4.3.0 <5.0.0",
                        }
                    },
                },
                "world_brush": {
                    "schema_version": 1,
                    "name": "world_brush",
                    "description": "Terrain painting tool.",
                    "latest": "0.4.0",
                    "bridge": {"type": "assetlib", "asset_id": 1001},
                    "versions": {
                        "0.4.0": {
                            "download_url": f"{reg_base}/world_brush-0.4.0.zip",
                            "archive_sha256": zip_sha(world_brush_040),
                            "strip_single_root": True,
                            "subfolder": "addons/world_brush",
                            "godot_version": ">=4.7.1 <=4.8.0",
                        }
                    },
                },
                "bad_sub": {
                    "schema_version": 1,
                    "name": "bad_sub",
                    "description": "Archive missing declared subfolder.",
                    "latest": "1.0.0",
                    "bridge": {"type": "assetlib", "asset_id": 1002},
                    "versions": {
                        "1.0.0": {
                            "download_url": f"{reg_base}/bad_sub-1.0.0.zip",
                            "archive_sha256": zip_sha(bad_sub_100),
                            "strip_single_root": True,
                            "subfolder": "addons/missing",
                            "godot_version": ">=4.0.0 <5.0.0",
                        }
                    },
                },
            },
        }
        (reg_dir / "index.json").write_text(json.dumps(index_doc), encoding="utf-8")

        env = os.environ.copy()
        env["GDPM_DEFAULT_REGISTRY"] = reg_url

        init_def = tmp_path / "init_def"
        init_def.mkdir()
        rc, out, _ = run_cli(["init", "--project", str(init_def), "--json"], env=env)
        assert rc == 0, out
        assert json.loads((init_def / "godot.json").read_text())["registries"]["default"] == reg_url

        init_empty = tmp_path / "init_empty"
        init_empty.mkdir()
        rc, out, _ = run_cli(["init", "--no-default-registry", "--project", str(init_empty), "--json"], env=env)
        assert rc == 0, out
        assert json.loads((init_empty / "godot.json").read_text())["registries"] == {}

        standalone = tmp_path / "standalone_dir"
        standalone.mkdir()
        rc, out, _ = run_cli(["search", "debug", "--project", str(standalone), "--json"], env=env)
        assert rc == 0, out
        dbg_hits = json.loads(out)["data"]["results"]
        assert [item["name"] for item in dbg_hits] == ["limbo_console"], dbg_hits
        assert dbg_hits[0]["tags"] == ["debug", "editor"]
        assert dbg_hits[0]["bridge_source"] == "asset_store"
        assert dbg_hits[0]["godot_versions"] == ">=4.3.0 <5.0.0"

        rc, out, _ = run_cli(["search", "level-design", "--project", str(standalone), "--json"], env=env)
        assert rc == 0 and [item["name"] for item in json.loads(out)["data"]["results"]] == ["world_brush"]

        rc, out, _ = run_cli(["search", "", "--tag", "3d", "--project", str(standalone), "--json"], env=env)
        assert rc == 0 and [item["name"] for item in json.loads(out)["data"]["results"]] == ["world_brush"]

        rc, out, _ = run_cli(["search", "", "--source", "asset_store", "--project", str(standalone), "--json"], env=env)
        assert rc == 0 and sorted(item["name"] for item in json.loads(out)["data"]["results"]) == ["beehave", "limbo_console"]

        rc, out, _ = run_cli(["search", "", "--source", "assetlib", "--project", str(standalone), "--json"], env=env)
        assert rc == 0 and sorted(item["name"] for item in json.loads(out)["data"]["results"]) == ["bad_sub", "world_brush"]

        rc, out, _ = run_cli([
            "search", "", "--compatible", "--host-godot-version", "4.6.0",
            "--project", str(standalone), "--json",
        ], env=env)
        assert rc == 0
        compat_names = [item["name"] for item in json.loads(out)["data"]["results"]]
        assert "world_brush" not in compat_names and "beehave" in compat_names and "limbo_console" in compat_names

        rc, out_human, _ = run_cli(["search", "debug", "--project", str(standalone)], env=env)
        assert rc == 0 and "limbo_console@0.9.0" in out_human and "[asset_store]" in out_human and "tags:debug,editor" in out_human, out_human

        rc, out, _ = run_cli(["add", "beehave", "--project", str(init_def), "--store-dir", str(store_dir), "--json"], env=env)
        assert rc == 0, out
        m_after = json.loads((init_def / "godot.json").read_text())
        assert m_after["dependencies"]["beehave"]["version"] == "^2.9.3"
        assert (init_def / "addons" / "beehave" / "plugin.cfg").is_file()

        rc, out, _ = run_cli(["add", "limbo_console", "--exact", "--project", str(init_def), "--store-dir", str(store_dir), "--json"], env=env)
        assert rc == 0, out
        m_after = json.loads((init_def / "godot.json").read_text())
        assert m_after["dependencies"]["limbo_console"]["version"] == "0.9.0"
        assert (init_def / "addons" / "limbo_console" / "plugin.cfg").is_file()

        rc, out, _ = run_cli(["add", "asset_store:beehave", "--dry-run", "--project", str(init_def), "--json"], env=env)
        assert rc == 0, out
        add_as = json.loads(out)["data"]
        assert add_as["source"] == "asset_store" and add_as["version_range"] == "^2.9.3" and add_as["store_url"] == beehave_store_url

        as_proj = tmp_path / "as_proj"
        as_proj.mkdir()
        (as_proj / "godot.json").write_text(json.dumps({
            "name": "as-proj",
            "version": "0.1.0",
            "registries": {"default": reg_url},
            "dependencies": {
                "beehave": {"source": "asset_store", "store_url": beehave_store_url, "version": "^2.9.3"},
            },
        }))
        rc, out, _ = run_cli(["install", "--project", str(as_proj), "--store-dir", str(store_dir), "--json"], env=env)
        assert rc == 0, out
        index_doc["packages"]["beehave"]["latest"] = "2.9.4"
        index_doc["package_details"]["beehave"]["latest"] = "2.9.4"
        index_doc["package_details"]["beehave"]["versions"]["2.9.4"] = {
            "download_url": f"{reg_base}/beehave-2.9.4.zip",
            "archive_sha256": zip_sha(beehave_294),
            "strip_single_root": True,
            "subfolder": "addons/beehave",
            "godot_version": ">=4.2.0 <5.0.0",
        }
        (reg_dir / "index.json").write_text(json.dumps(index_doc), encoding="utf-8")
        rc, out, _ = run_cli(["outdated", "--project", str(as_proj), "--json"], env=env)
        assert rc == 0, out
        outdated_items = json.loads(out)["data"]["outdated"]
        assert outdated_items == [{"current": "2.9.3", "package": "beehave", "wanted": "2.9.4"}], outdated_items

        bad_proj = tmp_path / "bad_proj"
        bad_proj.mkdir()
        (bad_proj / "godot.json").write_text(json.dumps({
            "name": "bad-proj",
            "version": "0.1.0",
            "registries": {"default": reg_url},
            "dependencies": {"bad_sub": {"source": "registry", "version": "1.0.0"}},
        }))
        rc, out, _ = run_cli(["install", "--project", str(bad_proj), "--store-dir", str(store_dir), "--json"], env=env)
        assert rc == 4 and json.loads(out)["error"]["code"] == "ERR_SCHEMA_INVALID", out
        assert not (bad_proj / "addons" / "bad_sub").exists()

        mcp_reqs = [
            {"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": {}},
            {"jsonrpc": "2.0", "id": 2, "method": "resources/list", "params": {}},
            {"jsonrpc": "2.0", "id": 3, "method": "prompts/list", "params": {}},
            {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {
                "name": "gdpm_search",
                "arguments": {"tag": "3d", "bridge_source": "assetlib", "compatible_only": True},
            }},
        ]
        mcp_proc = subprocess.run(
            [str(GDPM_BIN), "mcp", "--project", str(standalone), "--read-only"],
            input="\n".join(json.dumps(r) for r in mcp_reqs) + "\n",
            env=env,
            capture_output=True,
            text=True,
            timeout=20,
        )
        assert mcp_proc.returncode == 0, mcp_proc.stderr
        mcp_resps = [json.loads(line) for line in mcp_proc.stdout.strip().splitlines() if line.strip()]
        assert len(mcp_resps[0]["result"]["tools"]) == 5
        assert len(mcp_resps[1]["result"]["resources"]) == 5
        assert len(mcp_resps[2]["result"]["prompts"]) == 4
        mcp_search_env = json.loads(mcp_resps[3]["result"]["content"][0]["text"])
        assert mcp_search_env["ok"] is True and [x["name"] for x in mcp_search_env["data"]["results"]] == ["world_brush"]

        mcp_full = subprocess.run(
            [str(GDPM_BIN), "mcp", "--project", str(standalone)],
            input=json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": {}}) + "\n",
            env=env,
            capture_output=True,
            text=True,
            timeout=20,
        )
        assert mcp_full.returncode == 0 and len(json.loads(mcp_full.stdout)["result"]["tools"]) == 10

        rc_ts, out_ts, _ = run_cli(["schema", "--format", "ts", "--json"], env=env)
        ts_txt = json.loads(out_ts)["data"]["content"]
        assert rc_ts == 0 and "bridge_source?: string;" in ts_txt and "godot_versions?: string;" in ts_txt
        rc_pyi, out_pyi, _ = run_cli(["schema", "--format", "pyi", "--json"], env=env)
        pyi_txt = json.loads(out_pyi)["data"]["content"]
        assert rc_pyi == 0 and "class SearchResultItem" in pyi_txt and "bridge_source: str" in pyi_txt

        godot_bin = shutil.which("godot")
        if godot_bin:
            gd_proj = tmp_path / "gd_reg_proj"
            shutil.copytree(REPO / "addons" / "gdpm", gd_proj / "addons" / "gdpm")
            (gd_proj / "project.godot").write_text('config_version=5\n[application]\nconfig/name="GdReg"\n')
            gd_store = tmp_path / "gd_reg_store"

            def run_gd(user_args):
                proc = subprocess.run(
                    [godot_bin, "--headless", "--path", str(gd_proj), "--script", "res://addons/gdpm/cli.gd", "--"] + user_args,
                    env=env,
                    stdin=subprocess.DEVNULL,
                    capture_output=True,
                    text=True,
                    timeout=30,
                )
                assert "SCRIPT ERROR" not in proc.stderr and "Parse Error" not in proc.stderr, proc.stderr
                jline = next(line for line in reversed(proc.stdout.splitlines()) if line.strip().startswith("{"))
                return proc.returncode, json.loads(jline)

            rc_gi, env_gi = run_gd(["init", "--json"])
            assert rc_gi == 0 and env_gi["ok"] is True
            assert json.loads((gd_proj / "godot.json").read_text())["registries"]["default"] == reg_url
            rc_gs, env_gs = run_gd(["search", "--tag", "debug", "--json"])
            assert rc_gs == 0 and [x["name"] for x in env_gs["data"]["results"]] == ["limbo_console"]
            rc_ga, env_ga = run_gd(["add", "beehave", "--store-dir", str(gd_store), "--json"])
            assert rc_ga == 0 and env_ga["ok"] is True
            assert json.loads((gd_proj / "godot.json").read_text())["dependencies"]["beehave"]["version"] == "^2.9.4"
            assert (gd_proj / "addons" / "beehave" / "plugin.cfg").is_file()
            rc_gb, env_gb = run_gd(["add", "bad_sub", "--store-dir", str(gd_store), "--json"])
            assert rc_gb == 4 and env_gb["error"]["code"] == "ERR_SCHEMA_INVALID"
            assert not (gd_proj / "addons" / "bad_sub").exists()

    print("[PASS] T93: Community registry defaults, tag/source/compat search, auto-version add, asset_store outdated & empty subfolder guard")


def main():
    assert GDPM_BIN.exists(), f"Missing {GDPM_BIN}"
    test_t85_path_traversal_supply_chain_and_redaction()
    test_t86_zip_bomb_and_strict_parsers()
    test_t87_concurrency_pipe_deadlock_and_eject()
    test_t88_live_http_security_and_status_mapping()
    test_t89_multi_runtime_sdk_safety()
    test_t90_gdscript_fallback_hardening()
    test_t91_pages_and_playground_hardening()
    test_t92_guard_hook_and_hygiene_hardening()
    test_t93_community_registry_integration()
    print("\nALL HARDENING SUITES (T85-T93) PASSED (100%).")


if __name__ == "__main__":
    main()
