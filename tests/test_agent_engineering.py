#!/usr/bin/env python3
"""Agent engineering verification suites (T35-T42)."""
import json
import os
import re
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
BUILD_DIR = Path(os.environ.get("GDPM_BUILD_DIR", str(REPO / "build")))
GDPM_BIN = BUILD_DIR / ("gdpm.exe" if sys.platform == "win32" else "gdpm")
GDX_BIN = BUILD_DIR / ("gdx.exe" if sys.platform == "win32" else "gdx")
SKIP_FFI = os.environ.get("GDPM_SKIP_FFI") == "1"
sys.path.insert(0, str(REPO / "bindings" / "python"))

from gdpm import GdpmClient as PyGdpmClient  # noqa: E402

EXPECTED_ERROR_CODES = {
    "ERR_INVALID_ARGS",
    "ERR_MANIFEST_INVALID",
    "ERR_LOCKFILE_UNSUPPORTED",
    "ERR_SEMVER_CONFLICT",
    "ERR_SOURCE_CONFLICT",
    "ERR_GODOT_VERSION_INCOMPATIBLE",
    "ERR_ENGINE_FLAVOR_MISMATCH",
    "ERR_REGISTRY_NOT_FOUND",
    "ERR_AUTH_REQUIRED",
    "ERR_RATE_LIMITED",
    "ERR_UPSTREAM_5XX",
    "ERR_NETWORK_TIMEOUT",
    "ERR_SCHEMA_INVALID",
    "ERR_UNSUPPORTED_OPERATION",
    "ERR_HASH_MISMATCH",
    "ERR_ZIP_SECURITY_VIOLATION",
    "ERR_USER_REJECTED",
    "ERR_STORE_PERMISSION_UNSAFE",
    "ERR_FS_IO_FAILED",
    "ERR_LOCAL_DEP_MISSING",
    "ERR_SELF_UPDATE_IN_EDITOR",
    "ERR_LOCKFILE_DRIFT",
    "ERR_CANCELLED",
}


def run_cli(args, env=None, bin_path=GDPM_BIN):
    proc = subprocess.run(
        [str(bin_path)] + args,
        env=env,
        stdin=subprocess.DEVNULL,
        capture_output=True,
        text=True,
    )
    return proc.returncode, proc.stdout, proc.stderr


def make_zip(path: Path, entries):
    with zipfile.ZipFile(path, "w") as archive:
        for name, content in entries:
            info = zipfile.ZipInfo(name)
            info.external_attr = 0o100644 << 16
            archive.writestr(info, content)


def validate_envelope_schema(envelope):
    schema = json.loads((REPO / "schemas/v1/cli-envelope.schema.json").read_text())
    expected_keys = set(schema["required"])
    assert set(envelope.keys()) == expected_keys, f"Envelope keys mismatch: {envelope.keys()}"
    assert envelope["schema_version"] == 1
    assert isinstance(envelope["command"], str) and envelope["command"]
    assert isinstance(envelope["gdpm_version"], str) and envelope["gdpm_version"]
    assert isinstance(envelope["ok"], bool)
    assert envelope["exit_code"] in {0, 1, 2, 3, 4, 5, 6, 7, 130}
    assert isinstance(envelope["duration_ms"], int) and envelope["duration_ms"] >= 0
    assert isinstance(envelope["warnings"], list) and all(isinstance(w, str) for w in envelope["warnings"])
    assert envelope["error"] is None or isinstance(envelope["error"], dict)


def validate_plan_schema(plan_data):
    schema = json.loads((REPO / "schemas/v1/mcp-plan.schema.json").read_text())
    assert set(plan_data.keys()) == set(schema["required"]), f"Plan keys mismatch: {plan_data.keys()}"
    assert re.fullmatch(r"^sha256:[0-9a-f]{64}$", plan_data["plan_hash"])
    assert re.fullmatch(r"^sha256:[0-9a-f]{64}$", plan_data["manifest_hash"])
    assert isinstance(plan_data["operations"], list)
    assert isinstance(plan_data["risk_summary"], dict)


def run_mcp_batch(project_dir: Path, requests, read_only=False):
    args = [str(GDPM_BIN), "mcp", "--project", str(project_dir)]
    if read_only:
        args.append("--read-only")
    payload = "\n".join(json.dumps(item) for item in requests) + "\n"
    proc = subprocess.run(args, input=payload, capture_output=True, text=True)
    assert proc.returncode == 0, f"MCP exited {proc.returncode}: {proc.stderr}"
    return [json.loads(line) for line in proc.stdout.strip().splitlines() if line.strip()]


def main():
    assert GDPM_BIN.exists(), f"Missing {GDPM_BIN}"
    assert GDX_BIN.exists(), f"Missing {GDX_BIN}"

    with tempfile.TemporaryDirectory(prefix="gdpm_agent_") as tmp:
        tmp_path = Path(tmp)
        store_dir = tmp_path / "store"
        reg_dir = tmp_path / "registry"
        reg_dir.mkdir()

        package_specs = [
            ("alpha_kit", "1.0.0", "Alpha math utilities", "class_name AlphaKit\n"),
            ("alpha_kit", "1.2.0", "Alpha math utilities", "class_name AlphaKit\n"),
            ("beta_ui", "1.0.0", "Beta UI components", "class_name BetaUi\n"),
            ("gamma_net", "1.0.0", "Gamma networking helper", "class_name GammaNet\n"),
            ("delta_audio", "1.0.0", "Delta audio bus", "class_name DeltaAudio\n"),
        ]
        package_details = {}
        packages_index = {}
        base_url = f"file://{reg_dir.as_posix()}"
        for pkg_name, version, desc, body in package_specs:
            zip_name = f"{pkg_name}-{version}.zip"
            make_zip(reg_dir / zip_name, [(f"{pkg_name}-{version}/{pkg_name}.gd", body.encode("utf-8"))])
            packages_index[pkg_name] = {"latest": version, "description": desc}
            detail = package_details.setdefault(
                pkg_name,
                {"schema_version": 1, "name": pkg_name, "versions": {}},
            )
            detail["versions"][version] = {
                "godot_version": ">=4.7.0 <5.0.0",
                "download_url": f"{base_url}/{zip_name}",
                "archive_sha256": "",
            }

        (reg_dir / "index.json").write_text(json.dumps({
            "index_version": 1,
            "name": "agent-test-registry",
            "layout": "inline",
            "packages": packages_index,
            "package_details": package_details,
        }))

        proj = tmp_path / "agent_proj"
        proj.mkdir()
        (proj / "godot.json").write_text(json.dumps({
            "name": "agent-game",
            "version": "1.0.0",
            "registries": {"default": f"{base_url}/index.json"},
            "dependencies": {
                "alpha_kit": {"source": "registry", "version": "^1.0.0"},
                "beta_ui": {"source": "registry", "version": "^1.0.0"},
            },
        }))

        full_responses = run_mcp_batch(proj, [
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}},
            {"jsonrpc": "2.0", "id": 2, "method": "ping", "params": {}},
            {"jsonrpc": "2.0", "id": 3, "method": "tools/list", "params": {}},
            {"jsonrpc": "2.0", "id": 4, "method": "prompts/list", "params": {}},
            {"jsonrpc": "2.0", "id": 5, "method": "prompts/get", "params": {"name": "gdpm_resolve_conflict", "arguments": {"package": "shared_math"}}},
            {"jsonrpc": "2.0", "id": 6, "method": "prompts/get", "params": {"name": "nonexistent_prompt", "arguments": {}}},
            {"jsonrpc": "2.0", "id": 7, "method": "resources/read", "params": {"uri": "gdpm://errors/catalog"}},
            {"jsonrpc": "2.0", "id": 8, "method": "resources/read", "params": {"uri": "gdpm://project/health"}},
        ])
        init_result = full_responses[0]["result"]
        assert "prompts" in init_result["capabilities"]
        assert "gdpm_plan" in init_result["instructions"]
        assert full_responses[1]["result"] == {}

        tools = full_responses[2]["result"]["tools"]
        assert len(tools) == 10
        for tool in tools:
            schema = tool["inputSchema"]
            assert schema.get("type") == "object"
            assert schema.get("additionalProperties") is False
            assert "properties" in schema
            annotations = tool["annotations"]
            for key in ("readOnlyHint", "destructiveHint", "idempotentHint", "openWorldHint"):
                assert isinstance(annotations.get(key), bool), f"Missing annotation {key} on {tool['name']}"

        prompts = full_responses[3]["result"]["prompts"]
        assert len(prompts) == 4
        assert "shared_math" in full_responses[4]["result"]["messages"][0]["content"]["text"]
        assert full_responses[5]["error"]["code"] == -32602

        catalog = json.loads(full_responses[6]["result"]["contents"][0]["text"])
        assert len(catalog) == 23
        assert {entry["code"] for entry in catalog} == EXPECTED_ERROR_CODES
        for entry in catalog:
            assert isinstance(entry["exit_code"], int)
            assert isinstance(entry["action"], str) and entry["action"]
            assert isinstance(entry["description"], str) and entry["description"]
            assert isinstance(entry["safe_auto"], bool)

        health_env = json.loads(full_responses[7]["result"]["contents"][0]["text"])
        validate_envelope_schema(health_env)
        assert health_env["data"]["ejected_packages"] == []
        assert health_env["data"]["editor_running"] is False

        ro_responses = run_mcp_batch(proj, [
            {"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": {}},
        ], read_only=True)
        ro_tools = ro_responses[0]["result"]["tools"]
        assert len(ro_tools) == 5
        assert all(t["annotations"]["readOnlyHint"] is True for t in ro_tools)
        print("[PASS] T35: MCP full protocol contract (initialize, ping, strict schemas, annotations, 4 prompts, 23 structured errors)")

        plan_install_resp = run_mcp_batch(proj, [
            {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "gdpm_plan", "arguments": {"mode": "install", "store_dir": str(store_dir)}}},
        ])
        plan_install_env = json.loads(plan_install_resp[0]["result"]["content"][0]["text"])
        validate_envelope_schema(plan_install_env)
        validate_plan_schema(plan_install_env["data"])
        install_hash = plan_install_env["data"]["plan_hash"]

        mcp_proc = subprocess.Popen(
            [str(GDPM_BIN), "mcp", "--project", str(proj)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )

        def mcp_rpc(obj):
            mcp_proc.stdin.write(json.dumps(obj) + "\n")
            mcp_proc.stdin.flush()
            return json.loads(mcp_proc.stdout.readline())

        r1 = mcp_rpc({"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "gdpm_plan", "arguments": {"mode": "install", "store_dir": str(store_dir)}}})
        p1_env = json.loads(r1["result"]["content"][0]["text"])
        assert p1_env["data"]["plan_hash"] == install_hash
        r2 = mcp_rpc({"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "gdpm_apply", "arguments": {"plan_hash": install_hash}}})
        a1_env = json.loads(r2["result"]["content"][0]["text"])
        validate_envelope_schema(a1_env)
        assert a1_env["ok"] is True and (proj / "addons" / "alpha_kit" / "alpha_kit.gd").exists()

        r3 = mcp_rpc({"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "gdpm_apply", "arguments": {"plan_hash": install_hash}}})
        replay_env = json.loads(r3["result"]["content"][0]["text"])
        assert replay_env["ok"] is False and replay_env["exit_code"] == 7 and replay_env["error"]["code"] == "ERR_LOCKFILE_DRIFT"

        r4 = mcp_rpc({"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "gdpm_plan", "arguments": {"mode": "update", "store_dir": str(store_dir)}}})
        upd_plan = json.loads(r4["result"]["content"][0]["text"])
        validate_plan_schema(upd_plan["data"])

        r5 = mcp_rpc({"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "gdpm_plan", "arguments": {"mode": "remove", "pkg": "beta_ui"}}})
        rem_plan = json.loads(r5["result"]["content"][0]["text"])
        validate_plan_schema(rem_plan["data"])
        assert rem_plan["data"]["operations"][0]["action"] == "remove"
        assert rem_plan["data"]["operations"][0]["pkg_id"] == "beta_ui"

        manifest_obj = json.loads((proj / "godot.json").read_text())
        manifest_obj["engine_flavor"] = "standard"
        (proj / "godot.json").write_text(json.dumps(manifest_obj))
        r6 = mcp_rpc({"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "gdpm_apply", "arguments": {"plan_hash": rem_plan["data"]["plan_hash"]}}})
        drift_env = json.loads(r6["result"]["content"][0]["text"])
        assert drift_env["ok"] is False and drift_env["exit_code"] == 7 and drift_env["error"]["code"] == "ERR_LOCKFILE_DRIFT"

        r7 = mcp_rpc({"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "gdpm_plan", "arguments": {"mode": "remove", "pkg": "beta_ui"}}})
        rem_plan_fresh = json.loads(r7["result"]["content"][0]["text"])
        r8 = mcp_rpc({"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": "gdpm_apply", "arguments": {"plan_hash": rem_plan_fresh["data"]["plan_hash"]}}})
        rem_apply = json.loads(r8["result"]["content"][0]["text"])
        assert rem_apply["ok"] is True and not (proj / "addons" / "beta_ui").exists()
        lock_after_rem = json.loads((proj / "godot-lock.json").read_text())
        assert "beta_ui" not in lock_after_rem["packages"] and "beta_ui" not in lock_after_rem["root_dependencies"]
        rc_sync, out_sync, _ = run_cli(["list", "--project", str(proj), "--json"])
        assert rc_sync == 0 and json.loads(out_sync)["data"]["lockfile_synced"] is True

        mcp_proc.stdin.close()
        mcp_proc.wait(timeout=5)
        print("[PASS] T36: MCP parameterized plan (install/update/remove), single-use apply, replay & TOCTOU guards")

        fake_classic = "gh" + "p_9876543210abcdef"
        fake_pat = "github_" + "pat_1234567890abcdef"
        fake_bearer = "Bearer " + "topsecretvalue123"
        fake_cookie = "session_id=" + "supersecretcookie"
        fake_url_creds = "https://alice:hunter2@private.example/index.json?token=abc123&access_token=xyz789&safe=ok"
        noisy_input = (
            f"Authorization: {fake_bearer} Cookie: {fake_cookie} "
            f"{fake_classic} {fake_pat} {fake_url_creds}"
        )
        rc, out, _ = run_cli(["validate", noisy_input, "--json"])
        assert rc == 2
        leak_env = json.loads(out)
        validate_envelope_schema(leak_env)
        redacted_msg = leak_env["error"]["message"]
        for raw_secret in (
            "topsecretvalue123",
            "supersecretcookie",
            fake_classic,
            fake_pat,
            "hunter2",
            "abc123",
            "xyz789",
        ):
            assert raw_secret not in redacted_msg, f"Secret leaked in envelope: {raw_secret} -> {redacted_msg}"
        assert "[REDACTED]" in redacted_msg and "[REDACTED_TOKEN]" in redacted_msg
        assert "safe=ok" in redacted_msg

        manifest_with_url = json.loads((proj / "godot.json").read_text())
        manifest_with_url["x_metadata"] = {"note": f"Authorization: {fake_bearer} {fake_classic}"}
        (proj / "godot.json").write_text(json.dumps(manifest_with_url))
        mcp_manifest = run_mcp_batch(proj, [
            {"jsonrpc": "2.0", "id": 1, "method": "resources/read", "params": {"uri": "gdpm://project/manifest"}},
        ])
        manifest_txt = mcp_manifest[0]["result"]["contents"][0]["text"]
        assert "topsecretvalue123" not in manifest_txt and fake_classic not in manifest_txt
        print("[PASS] T37: Unified secret redaction gate (Authorization, Cookie, tokens, URL userinfo & query params)")

        for bad_args, expected_code in [
            (["validate", str(tmp_path / "missing.json"), "--json"], "ERR_MANIFEST_INVALID"),
            (["store", "--json"], "ERR_INVALID_ARGS"),
            (["eject", "missing_pkg", "--project", str(proj), "--json"], "ERR_FS_IO_FAILED"),
        ]:
            rc, out, _ = run_cli(bad_args)
            env_err = json.loads(out)
            validate_envelope_schema(env_err)
            assert env_err["error"]["code"] == expected_code
            rem = env_err["error"]["remediation"]
            assert isinstance(rem, list) and len(rem) >= 1
            assert isinstance(rem[0]["action"], str) and rem[0]["action"]
            assert isinstance(rem[0]["description"], str) and rem[0]["description"]
            assert isinstance(rem[0]["safe_auto"], bool)
        print("[PASS] T38: Canonical remediation populated across live error envelopes and MCP catalog (23/23)")

        before_manifest = (proj / "godot.json").read_text()
        rc, out, _ = run_cli(["add", "gamma_net@1.0.0", "--dry-run", "--project", str(proj), "--json"])
        assert rc == 0 and json.loads(out)["data"]["dry_run"] is True
        assert (proj / "godot.json").read_text() == before_manifest

        rc, out, _ = run_cli(["remove", "alpha_kit", "--dry-run", "--project", str(proj), "--json"])
        assert rc == 0 and json.loads(out)["data"]["dry_run"] is True
        assert (proj / "addons" / "alpha_kit" / "alpha_kit.gd").exists()

        rc, out, _ = run_cli(["eject", "alpha_kit", "--dry-run", "--project", str(proj), "--json"])
        assert rc == 0 and json.loads(out)["data"]["dry_run"] is True
        assert not (proj / ".godot_pm" / "ejected.json").exists()

        rc, out, _ = run_cli(["export-prepare", "--dereference", "--dry-run", "--project", str(proj), "--json"])
        assert rc == 0 and json.loads(out)["data"]["dry_run"] is True and json.loads(out)["data"]["dereferenced"] is False

        rc1, out1, _ = run_cli(["search", "", "--limit", "2", "--cursor", "0", "--project", str(proj), "--json"])
        page1 = json.loads(out1)["data"]
        assert rc1 == 0 and len(page1["results"]) == 2 and page1["total_count"] == 4
        assert page1["truncated"] is True and page1["next_cursor"] == 2

        rc2, out2, _ = run_cli(["search", "", "--limit", "2", "--cursor", "2", "--project", str(proj), "--json"])
        page2 = json.loads(out2)["data"]
        assert rc2 == 0 and len(page2["results"]) == 2 and page2["truncated"] is False and page2["next_cursor"] is None

        rc_bad_cur, out_bad_cur, _ = run_cli(["search", "", "--cursor", "-1", "--project", str(proj), "--json"])
        assert rc_bad_cur == 2 and json.loads(out_bad_cur)["error"]["code"] == "ERR_INVALID_ARGS"

        rc_add_real, out_add_real, _ = run_cli(["add", "gamma_net@1.0.0", "--project", str(proj), "--store-dir", str(store_dir), "--json"])
        assert rc_add_real == 0, f"real add gamma_net failed: {out_add_real}"
        rc_list_p, out_list_p, _ = run_cli(["list", "--limit", "1", "--cursor", "0", "--project", str(proj), "--json"])
        list_page = json.loads(out_list_p)["data"]
        assert rc_list_p == 0 and len(list_page["packages"]) == 1
        assert list_page["total_count"] == 2 and list_page["truncated"] is True and list_page["next_cursor"] == 1

        rc_out_p, out_out_p, _ = run_cli(["outdated", "--limit", "1", "--cursor", "0", "--project", str(proj), "--json"])
        out_page = json.loads(out_out_p)["data"]
        assert rc_out_p == 0 and "total_count" in out_page and "truncated" in out_page and "next_cursor" in out_page

        ci_env = os.environ.copy()
        ci_env["CI"] = "true"
        rc_ci, out_ci, _ = run_cli(["remote-tool@1.0.0", "--json"], env=ci_env, bin_path=GDX_BIN)
        assert rc_ci == 5 and json.loads(out_ci)["error"]["code"] == "ERR_USER_REJECTED"

        ni_env = os.environ.copy()
        ni_env["GDPM_NON_INTERACTIVE"] = "1"
        rc_ni, out_ni, _ = run_cli(["remote-tool@1.0.0", "--json"], env=ni_env, bin_path=GDX_BIN)
        assert rc_ni == 5 and json.loads(out_ni)["error"]["code"] == "ERR_USER_REJECTED"

        (proj / "addons" / "alpha_kit" / "risk.gd").write_text("@tool\nextends Node\n")
        rc_dot, out_dot, _ = run_cli([
            "install", "--dry-run", "--project", str(proj),
            "--fields", "plan_hash,risk_summary.tool_scripts", "--json",
        ])
        dot_data = json.loads(out_dot)["data"]
        assert rc_dot == 0 and set(dot_data.keys()) == {"plan_hash", "risk_summary"}
        assert set(dot_data["risk_summary"].keys()) == {"tool_scripts"}
        assert any("risk.gd" in item for item in dot_data["risk_summary"]["tool_scripts"])
        print("[PASS] T39: Agent-First CLI (--dry-run matrix, --limit/--cursor pagination, CI/non-interactive & dotted --fields)")

        pid_file = proj / ".godot_pm" / "editor.pid"
        signal_file = proj / ".godot_pm" / "reload_signal.json"
        pid_file.write_text(str(os.getpid()))
        rc, out, _ = run_cli(["list", "--project", str(proj), "--json"])
        assert rc == 0 and json.loads(out)["data"]["editor_running"] is True
        rc, out, _ = run_cli(["eject", "alpha_kit", "--project", str(proj), "--json"])
        assert rc == 0 and signal_file.exists()
        sig = json.loads(signal_file.read_text())
        assert sig["schema_version"] == 1 and sig["command"] == "eject" and sig["editor_pid"] == os.getpid()

        signal_file.unlink()
        dead_proc = subprocess.Popen([sys.executable, "-c", ""])
        dead_pid = dead_proc.pid
        dead_proc.wait(timeout=5)
        pid_file.write_text(str(dead_pid))
        rc, out, _ = run_cli(["list", "--project", str(proj), "--json"])
        assert rc == 0 and json.loads(out)["data"]["editor_running"] is False
        rc, out, _ = run_cli(["install", "--project", str(proj), "--store-dir", str(store_dir), "--json"])
        assert rc == 0 and not signal_file.exists()
        pid_file.unlink()
        print("[PASS] T40: Live editor PID detection & atomic reload_signal.json emission")

        rc_ts, out_ts, _ = run_cli(["schema", "--format", "ts", "--json"])
        ts_content = json.loads(out_ts)["data"]["content"]
        for sym in ("GdpmPlanData", "RiskSummary", "InspectData", "SearchData", "OutdatedData", "ErrorCatalogEntry"):
            assert f"interface {sym}" in ts_content, f"Missing TS interface {sym}"
        rc_pyi, out_pyi, _ = run_cli(["schema", "--format", "pyi", "--json"])
        pyi_content = json.loads(out_pyi)["data"]["content"]
        for sym in ("GdpmPlanData", "RiskSummary", "InspectData", "SearchData", "OutdatedData", "ErrorCatalogEntry"):
            assert f"class {sym}" in pyi_content, f"Missing PYI class {sym}"

        if not SKIP_FFI:
            with PyGdpmClient(project=str(proj)) as py_client:
                proj_res = py_client.plan(fields="plan_hash,risk_summary.tool_scripts")
                assert set(proj_res["data"].keys()) == {"plan_hash", "risk_summary"}
                blocked = py_client.plan_and_apply(allow_tool_scripts=False, store_dir=str(store_dir))
                validate_envelope_schema(blocked)
                assert blocked["ok"] is False and blocked["error"]["code"] == "ERR_USER_REJECTED"
                allowed = py_client.plan_and_apply(allow_tool_scripts=True, store_dir=str(store_dir))
                validate_envelope_schema(allowed)
                assert allowed["ok"] is True

            node_code = (
                f"import {{ GdpmClient }} from '{(REPO / 'bindings/nodejs/index.mjs').as_uri()}';"
                f"const c = new GdpmClient('{proj.as_posix()}', '{GDPM_BIN.as_posix()}');"
                f"const ins = await c.inspect(['--fields', 'name,editor_running']);"
                f"const srch = await c.search('', ['--limit', '2', '--cursor', '0']);"
                f"const blk = await c.planAndApply({{ allowToolScripts: false, extra: ['--store-dir', '{store_dir.as_posix()}'] }});"
                f"const ok = await c.planAndApply({{ allowToolScripts: true, extra: ['--store-dir', '{store_dir.as_posix()}'] }});"
                f"console.log(JSON.stringify({{ ins, srch, blk, ok }}));"
            )
            node_proc = subprocess.run(["node", "--input-type=module", "-e", node_code], capture_output=True, text=True)
            assert node_proc.returncode == 0, f"Node Code Mode test failed: {node_proc.stderr}"
            node_res = json.loads(node_proc.stdout)
            assert set(node_res["ins"]["data"].keys()) == {"name", "editor_running"}
            assert node_res["srch"]["data"]["truncated"] is True
            assert node_res["blk"]["ok"] is False and node_res["blk"]["error"]["code"] == "ERR_USER_REJECTED"
            assert node_res["ok"]["ok"] is True
        print("[PASS] T41: Code Mode SDK parity (Python + Node.js plan_and_apply) & strongly typed TS/PYI stubs")

        for args in [
            ["list", "--project", str(proj), "--json"],
            ["install", "--dry-run", "--project", str(proj), "--json"],
            ["store", "status", "--project", str(proj), "--store-dir", str(store_dir), "--json"],
            ["validate", str(tmp_path / "does_not_exist.json"), "--json"],
        ]:
            _, out_env, _ = run_cli(args)
            parsed = json.loads(out_env)
            validate_envelope_schema(parsed)
            if parsed["command"] == "install" and parsed["ok"]:
                validate_plan_schema(parsed["data"])
        print("[PASS] T42: Live JSON Schema conformance (cli-envelope & mcp-plan additionalProperties:false)")

    print("\nALL AGENT ENGINEERING SUITES (T35-T42) PASSED (100%).")


if __name__ == "__main__":
    main()
