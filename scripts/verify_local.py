#!/usr/bin/env python3
import argparse
import ast
import importlib.machinery
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
SDK_PATH = "/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk"
sys.path.insert(0, str(REPO / "scripts"))
import _audit_common  # noqa: E402
import build_pages_site  # noqa: E402
import check_agent_environment  # noqa: E402
import check_docs_engineering  # noqa: E402
import check_github_hygiene  # noqa: E402
import generate_docs  # noqa: E402
import sync_embedded_schemas  # noqa: E402
import sync_i18n_docs  # noqa: E402


def run(cmd, env=None, label=""):
    print(f"\n==> {label or ' '.join(cmd)}")
    p = subprocess.run(cmd, cwd=REPO, env=env)
    if p.returncode != 0:
        sys.exit(p.returncode)


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def _audit_without_pyyaml() -> None:
    prev_yaml_mod = sys.modules.get("yaml", False)
    sys.modules["yaml"] = None
    try:
        hygiene_noyaml = check_github_hygiene.audit_repository(REPO)
        require(not hygiene_noyaml, "Git/GitHub hygiene violations without PyYAML:\n" + "\n".join(hygiene_noyaml))
        agent_env_noyaml = check_agent_environment.audit_repository(REPO)
        require(not agent_env_noyaml, "Multi-agent environment violations without PyYAML:\n" + "\n".join(agent_env_noyaml))
    finally:
        if prev_yaml_mod is False:
            sys.modules.pop("yaml", None)
        else:
            sys.modules["yaml"] = prev_yaml_mod


def _audit_worker_wasm_ownership_and_registry(worker_text: str) -> list[str]:
    issues: list[str] = []
    assign_pat = re.compile(r"\b(\w+)\s*=\s*[^;\n]*_gdpm_wasm_exec(?:_with_config)?\s*\(")
    for match in assign_pat.finditer(worker_text):
        var_name = match.group(1)
        if re.search(rf"_gdpm_wasm_free\s*\(\s*{re.escape(var_name)}\s*\)", worker_text):
            issues.append(
                f"web/playground/worker.js: forbidden _gdpm_wasm_free({var_name}) double-free on static WASM result buffer"
            )
    pd_start = worker_text.find("package_details:")
    if pd_start == -1:
        issues.append("web/playground/worker.js: missing package_details block")
    else:
        pd_end = worker_text.find("writeTextFile(", pd_start)
        pd_block = worker_text[pd_start:pd_end] if pd_end != -1 else worker_text[pd_start:]
        if re.search(r"dependencies\s*:\s*\{[^}]*source\s*:", pd_block, re.DOTALL):
            issues.append(
                "web/playground/worker.js: package_details dependencies must use SemVer strings, not object form"
            )
    return issues


def _audit_cross_platform_and_structural_contracts() -> None:
    self_tree = ast.parse(Path(__file__).read_text(encoding="utf-8"), filename=__file__)
    guarded_funcs = {
        "static_audit",
        "_audit_without_pyyaml",
        "_audit_worker_wasm_ownership_and_registry",
        "_audit_cross_platform_and_structural_contracts",
    }
    found_funcs = set()
    for node in ast.walk(self_tree):
        if isinstance(node, ast.FunctionDef) and node.name in guarded_funcs:
            found_funcs.add(node.name)
            for inner in ast.walk(node):
                require(not isinstance(inner, ast.Assert), f"Bare assert forbidden in {node.name} (line {getattr(inner, 'lineno', '?')})")
    require(found_funcs == guarded_funcs, f"Missing audited functions in verify_local.py: {guarded_funcs - found_funcs}")

    cmake_txt = (REPO / "core_cpp/CMakeLists.txt").read_text(encoding="utf-8")
    m_msvc = re.search(r"if\(MSVC\)(.*?)else\(\)", cmake_txt, re.DOTALL)
    require(bool(m_msvc), "Missing if(MSVC) block in core_cpp/CMakeLists.txt")
    msvc_block = m_msvc.group(1) if m_msvc else ""
    for flag in ("/W4", "/WX", "/utf-8", "_CRT_SECURE_NO_WARNINGS", "NOMINMAX", "WIN32_LEAN_AND_MEAN"):
        require(flag in msvc_block, f"Missing MSVC strict build token '{flag}' in core_cpp/CMakeLists.txt")

    py_init_txt = (REPO / "bindings/python/gdpm/__init__.py").read_text(encoding="utf-8")
    require("os.add_dll_directory" in py_init_txt, "Missing os.add_dll_directory in bindings/python/gdpm/__init__.py")

    go_cgo_txt = (REPO / "bindings/go/gdpm_cgo.go").read_text(encoding="utf-8")
    require("func containsNul(" in go_cgo_txt and "containsNul(payload)" in go_cgo_txt, "Missing pre-marshal containsNul guard in bindings/go/gdpm_cgo.go")

    wasm_script_txt = (REPO / "scripts/build_wasm.py").read_text(encoding="utf-8")
    for token in ("_format_bind_mount", "--mount", "em++.bat"):
        require(token in wasm_script_txt, f"Missing '{token}' in scripts/build_wasm.py")
    require('f"{repo_root}:/work"' not in wasm_script_txt, "Forbidden -v colon-unsafe host mount in scripts/build_wasm.py")

    csproj_txt = (REPO / "bindings/csharp/Gdpm.Bindings.csproj").read_text(encoding="utf-8")
    require(
        "<DefaultItemExcludes>$(DefaultItemExcludes);obj/**;bin/**</DefaultItemExcludes>" in csproj_txt,
        "Missing out-of-tree DefaultItemExcludes guard in bindings/csharp/Gdpm.Bindings.csproj",
    )

    godot_df_txt = (REPO / "docker/godot-ci.Dockerfile").read_text(encoding="utf-8")
    for token in ("ARG GDPM_SLIM_IMAGE=", "ARG TARGETARCH", "ARG GODOT_SHA256=", "USER 10001:10001", "WORKDIR /workspace"):
        require(token in godot_df_txt, f"Missing '{token}' in docker/godot-ci.Dockerfile")

    hook_file = REPO / ".githooks/pre-commit"
    loader = importlib.machinery.SourceFileLoader("gdpm_pre_commit_audit", str(hook_file))
    spec = importlib.util.spec_from_loader("gdpm_pre_commit_audit", loader)
    require(spec is not None, "Could not load .githooks/pre-commit spec")
    pre_commit = importlib.util.module_from_spec(spec)
    loader.exec_module(pre_commit)
    require(
        pre_commit.FALLBACK_PERSONAL_PATH_PATTERN.pattern == _audit_common.PERSONAL_PATH_PATTERN.pattern,
        "PERSONAL_PATH_PATTERN mismatch between scripts/_audit_common.py and .githooks/pre-commit",
    )
    require(
        pre_commit.FALLBACK_SECRET_PATTERN.pattern == _audit_common.SECRET_PATTERN.pattern,
        "SECRET_PATTERN mismatch between scripts/_audit_common.py and .githooks/pre-commit",
    )
    require(
        pre_commit.FALLBACK_ALLOWED_DUMMY.pattern == _audit_common.ALLOWED_DUMMY_TOKENS.pattern,
        "ALLOWED_DUMMY_TOKENS mismatch between scripts/_audit_common.py and .githooks/pre-commit",
    )
    require(
        pre_commit.FALLBACK_CONFLICT_MARKER_PATTERN.pattern == _audit_common.CONFLICT_MARKER_PATTERN.pattern,
        "CONFLICT_MARKER_PATTERN mismatch between scripts/_audit_common.py and .githooks/pre-commit",
    )
    require("web_user" in _audit_common.PERSONAL_PATH_PATTERN.pattern, "Missing web_user exemption in PERSONAL_PATH_PATTERN")

    bin_pat = re.compile(r"""BUILD_DIR\s*/\s*["'](?:gdpm|gdx)["']""")
    mjs_pat = re.compile(r"""index\.mjs["']\)\.as_posix\(\)""")
    for test_file in sorted((REPO / "tests").glob("*.py")):
        t_txt = test_file.read_text(encoding="utf-8")
        require(not bin_pat.search(t_txt), f"Hardcoded non-Windows binary path in {test_file.relative_to(REPO)}")
        require(not mjs_pat.search(t_txt), f"Non-URI Node ESM import (.as_posix()) in {test_file.relative_to(REPO)}")

    hardening_txt = (REPO / "tests/test_hardening.py").read_text(encoding="utf-8")
    require("T90_UNIT_OK" in hardening_txt and "SCRIPT ERROR" in hardening_txt, "Missing Godot -s parse-error sentinel check in tests/test_hardening.py")

    cmd_exec_txt = (REPO / "core_cpp/src/cmd_exec.cpp").read_text(encoding="utf-8")
    require("CreateProcessW" in cmd_exec_txt, "Missing Win32 CreateProcessW spawn support in core_cpp/src/cmd_exec.cpp")

    release_wf_txt = (REPO / ".github/workflows/release.yml").read_text(encoding="utf-8")
    for token in ("windows-x86_64", "latest=false", "pattern: gdpm-dist-*", "*.zip"):
        require(token in release_wf_txt, f"Missing '{token}' in .github/workflows/release.yml")

    worker_txt = (REPO / "web/playground/worker.js").read_text(encoding="utf-8")
    worker_issues = _audit_worker_wasm_ownership_and_registry(worker_txt)
    require(not worker_issues, "\n".join(worker_issues))

    node_bin = shutil.which("node")
    if node_bin:
        for js_rel in (
            "web/playground/worker.js",
            "web/playground/playground.js",
            "web/playground/opfs-vfs.js",
            "web/site/site.js",
        ):
            js_path = REPO / js_rel
            if js_path.is_file():
                chk = subprocess.run([node_bin, "--check", str(js_path)], capture_output=True, text=True, timeout=15)
                require(chk.returncode == 0, f"node --check failed for {js_rel}:\n{chk.stderr or chk.stdout}")

    canonical_reg_url = "https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json"
    for consumer_rel in (
        "core_cpp/src/engine_internal.hpp",
        "addons/gdpm/cli.gd",
        "web/playground/worker.js",
        "scripts/check_live_registry.py",
    ):
        c_txt = (REPO / consumer_rel).read_text(encoding="utf-8")
        require(canonical_reg_url in c_txt, f"Missing canonical community registry URL in {consumer_rel}")

    smoke_wf_txt = (REPO / ".github/workflows/registry-smoke.yml").read_text(encoding="utf-8")
    for token in (
        "actions/checkout@",
        "timeout-minutes:",
        "contents: read",
        "scripts/verify_local.py --build-only",
        "scripts/check_live_registry.py --gdpm-bin build/gdpm",
    ):
        require(token in smoke_wf_txt, f"Missing '{token}' in .github/workflows/registry-smoke.yml")

    live_smoke_path = REPO / "scripts/check_live_registry.py"
    live_smoke_tree = ast.parse(live_smoke_path.read_text(encoding="utf-8"), filename=str(live_smoke_path))
    for node in ast.walk(live_smoke_tree):
        require(
            not isinstance(node, ast.Assert),
            f"Bare assert forbidden in scripts/check_live_registry.py (line {getattr(node, 'lineno', '?')})",
        )

    sync_i18n_path = REPO / "scripts/sync_i18n_docs.py"
    sync_i18n_tree = ast.parse(sync_i18n_path.read_text(encoding="utf-8"), filename=str(sync_i18n_path))
    for node in ast.walk(sync_i18n_tree):
        require(
            not isinstance(node, ast.Assert),
            f"Bare assert forbidden in scripts/sync_i18n_docs.py (line {getattr(node, 'lineno', '?')})",
        )

    hook_txt = hook_file.read_text(encoding="utf-8")
    require("sync_i18n_docs" in hook_txt, "Missing sync_i18n_docs check in .githooks/pre-commit")
    utf8_targets = [
        p.relative_to(REPO).as_posix()
        for p in sorted((REPO / "scripts").glob("*.py"))
        if p.name != "gdpm_mcp_launcher.py" and "def main(" in p.read_text(encoding="utf-8")
    ]
    utf8_targets.append(".githooks/pre-commit")
    for utf8_rel in utf8_targets:
        utf8_txt = (REPO / utf8_rel).read_text(encoding="utf-8")
        require("configure_utf8_stdio" in utf8_txt, f"Missing configure_utf8_stdio in {utf8_rel}")

    shared_cli_flags = (
        "--tag",
        "--source",
        "--compatible",
        "--no-default-registry",
        "--host-godot-version",
        "--host-engine-flavor",
        "--fields",
        "--limit",
        "--cursor",
        "--dry-run",
        "--offline",
        "--exact",
    )
    for cli_rel in (
        "core_cpp/targets/cli_native/main.cpp",
        "addons/gdpm/cli.gd",
        "web/playground/playground.js",
    ):
        cli_txt = (REPO / cli_rel).read_text(encoding="utf-8")
        for flag in shared_cli_flags:
            require(f'"{flag}"' in cli_txt, f"CLI flag parity missing '{flag}' in {cli_rel}")

    version_issues = _audit_version_ssot(REPO)
    require(not version_issues, "\n".join(version_issues))


def _audit_version_ssot(repo_root: Path) -> list[str]:
    issues: list[str] = []
    engine_hpp_path = repo_root / "core_cpp/src/engine.hpp"
    if not engine_hpp_path.is_file():
        return ["Missing core_cpp/src/engine.hpp"]
    engine_hpp_txt = engine_hpp_path.read_text(encoding="utf-8")
    ver_match = re.search(r'kGdpmVersion\s*=\s*"([^"]+)"', engine_hpp_txt)
    if not ver_match:
        return ["Missing kGdpmVersion in core_cpp/src/engine.hpp"]
    expected_ver = ver_match.group(1)
    version_surfaces = (
        ("core_cpp/CMakeLists.txt", f"project(gdpm_core VERSION {expected_ver} LANGUAGES CXX)"),
        ("core_cpp/src/http_client.hpp", f'CURLOPT_USERAGENT, "gdpm/{expected_ver}"'),
        ("addons/gdpm/cli.gd", f'"gdpm_version": "{expected_ver}"'),
        ("addons/gdpm/cli.gd", f'print("gdpm {expected_ver} (Pure GDScript Fallback CLI)")'),
        ("addons/gdpm/core/gdpm_result.gd", f'"gdpm_version": "{expected_ver}"'),
        ("addons/gdpm/godot.json", f'"version": "{expected_ver}"'),
        ("addons/gdpm/plugin.cfg", f'version="{expected_ver}"'),
        ("bindings/go/gdpm_cgo.go", f'"gdpm_version":"{expected_ver}"'),
        ("bindings/go/gdpm_wazero.go", f'return "{expected_ver}-wazero-stub"'),
        ("bindings/nodejs/package.json", f'"version": "{expected_ver}"'),
        ("bindings/python/pyproject.toml", f'version = "{expected_ver}"'),
        ("bindings/rust/Cargo.toml", f'version = "{expected_ver}"'),
        ("tests/test_wasm_runtime.mjs", f'assert.equal(coreVersion, "{expected_ver}");'),
    )
    for ver_rel, needle in version_surfaces:
        ver_path = repo_root / ver_rel
        if not ver_path.is_file():
            issues.append(f"Version SSOT missing file {ver_rel}")
            continue
        if needle not in ver_path.read_text(encoding="utf-8"):
            issues.append(f"Version SSOT drift in {ver_rel}: expected {needle!r}")
    panel_path = repo_root / "addons/gdpm/ui/gdpm_panel.gd"
    if not panel_path.is_file():
        issues.append("Version SSOT missing file addons/gdpm/ui/gdpm_panel.gd")
    else:
        panel_versions = re.findall(r'"gdpm ([^"| ]+) \|', panel_path.read_text(encoding="utf-8"))
        if len(panel_versions) < 4 or not all(v == expected_ver for v in panel_versions):
            issues.append(f"Version SSOT drift in addons/gdpm/ui/gdpm_panel.gd: {panel_versions} vs {expected_ver}")
    for changelog_rel in ("CHANGELOG.md", "docs/zh-CN/CHANGELOG.md"):
        cl_path = repo_root / changelog_rel
        if cl_path.is_file():
            cl_txt = cl_path.read_text(encoding="utf-8")
            if f"## [{expected_ver}]" not in cl_txt:
                issues.append(f"Version SSOT drift in {changelog_rel}: missing '## [{expected_ver}]'")
    wasm_manifest_path = repo_root / "build/wasm/manifest.json"
    if wasm_manifest_path.is_file():
        try:
            wasm_manifest = json.loads(wasm_manifest_path.read_text(encoding="utf-8"))
            wasm_ver = wasm_manifest.get("core_version")
        except (OSError, json.JSONDecodeError) as error:
            issues.append(f"Invalid build/wasm/manifest.json: {error}")
        else:
            if wasm_ver != expected_ver:
                issues.append(
                    f"Stale local build/wasm/manifest.json: core_version={wasm_ver!r}, expected {expected_ver!r} "
                    "(rebuild with: python3 scripts/build_wasm.py --backend docker --out build/wasm)"
                )
    return issues


def static_audit():
    print("==> Static audit (Schemas, GDScript res:// paths, C ABI bindings parity)")
    schemas = sorted((REPO / "schemas/v1").glob("*.schema.json"))
    require(len(schemas) == 7, f"Expected 7 schemas, found {len(schemas)}")
    for s in schemas:
        d = json.loads(s.read_text(encoding="utf-8"))
        require("$schema" in d and "$id" in d, f"Invalid schema header in {s}")

    gd_files = sorted((REPO / "addons/gdpm").rglob("*.gd"))
    require(len(gd_files) >= 16, f"Expected >= 16 GDScript files, found {len(gd_files)}")
    seen_classes = {}
    for f in gd_files:
        txt = f.read_text(encoding="utf-8")
        for m in re.finditer(r"class_name\s+(\w+)", txt):
            cn = m.group(1)
            if cn in seen_classes:
                raise AssertionError(f"Duplicate class_name {cn}: {seen_classes[cn]} vs {f}")
            seen_classes[cn] = str(f)
        for m in re.finditer(r'"(res://[^"]+)"', txt):
            rel = m.group(1).replace("res://", "")
            if rel.startswith("addons/gdpm/"):
                require((REPO / rel).exists(), f"Broken res:// path {m.group(1)} in {f}")

    hdr = (REPO / "core_cpp/include/gdpm_c_api.h").read_text(encoding="utf-8")
    c_funcs = set(re.findall(r"GDPM_API\s+[\w\s\*]+?\s+(gdpm_\w+)\s*\(", hdr))
    require(len(c_funcs) == 7, f"Expected 7 C ABI exports, found {len(c_funcs)}")
    for rel in ["bindings/csharp/GdpmClient.cs", "bindings/rust/src/lib.rs", "bindings/go/gdpm_cgo.go"]:
        txt = (REPO / rel).read_text(encoding="utf-8")
        for req_sym in ["gdpm_ctx_create", "gdpm_exec_command", "gdpm_result_free", "gdpm_ctx_destroy"]:
            require(req_sym in txt, f"Missing {req_sym} in {rel}")

    gdext_cfg = (REPO / "addons/gdpm/gdpm.gdextension").read_text(encoding="utf-8")
    m_sym = re.search(r'entry_symbol\s*=\s*"([^"]+)"', gdext_cfg)
    require(
        bool(m_sym) and m_sym.group(1) in (REPO / "core_cpp/targets/gdextension/gdpm_gdextension.cpp").read_text(encoding="utf-8"),
        "GDExtension entry_symbol mismatch",
    )

    err_codes = [str(entry["code"]) for entry in generate_docs.parse_error_catalog(REPO)]
    require(len(err_codes) == 23, f"Expected 23 ERR_* codes in catalog, found {len(err_codes)}")
    cpp_txt = "\n".join(p.read_text(encoding="utf-8") for p in (REPO / "core_cpp").rglob("*") if p.suffix in {".cpp", ".hpp", ".h"})
    missing_errs = [c for c in err_codes if len(re.findall(rf'"{c}"', cpp_txt)) < 2]
    require(not missing_errs, f"ERR_* codes not emitted in C++ core: {missing_errs}")
    non_as_txt = "\n".join(
        p.read_text(encoding="utf-8")
        for p in (REPO / "core_cpp").rglob("*")
        if p.suffix in {".cpp", ".hpp", ".h"} and p.name != "agent_support.hpp"
    )
    missing_non_as = [c for c in err_codes if f'"{c}"' not in non_as_txt]
    require(not missing_non_as, f"ERR_* codes only in agent_support.hpp: {missing_non_as}")

    agent_support_txt = (REPO / "core_cpp/src/agent_support.hpp").read_text(encoding="utf-8")
    remediation_doc_txt = (REPO / "skills/gdpm/references/error-remediation.md").read_text(encoding="utf-8")
    gdpm_result_txt = (REPO / "addons/gdpm/core/gdpm_result.gd").read_text(encoding="utf-8")
    missing_catalog = [c for c in err_codes if f'"{c}"' not in agent_support_txt]
    missing_skill_doc = [c for c in err_codes if f"`{c}`" not in remediation_doc_txt]
    missing_gd_err = [c for c in err_codes if f'"{c}"' not in gdpm_result_txt]
    require(not missing_catalog, f"ERR_* codes missing from agent_support.hpp: {missing_catalog}")
    require(not missing_skill_doc, f"ERR_* codes missing from error-remediation.md: {missing_skill_doc}")
    require(not missing_gd_err, f"ERR_* codes missing from addons/gdpm/core/gdpm_result.gd: {missing_gd_err}")

    schema_drift = sync_embedded_schemas.check_up_to_date(REPO)
    require(not schema_drift, "Embedded schema drift:\n" + "\n".join(schema_drift))

    raw_schema_checks = (REPO / "core_cpp/src/embedded_schemas.hpp").read_text(encoding="utf-8")
    for schema_path in schemas:
        raw_schema = schema_path.read_text(encoding="utf-8")
        require(raw_schema in raw_schema_checks, f"Embedded schema drift for {schema_path.name}")

    binding_checks = {
        "bindings/python/gdpm/__init__.py": ["validate_many", "dlx", "exec_tool", "progress_cb"],
        "bindings/nodejs/index.mjs": ["validateMany", "dlx", "execTool"],
        "bindings/csharp/GdpmClient.cs": ["Init", "Add", "Remove", "Update", "Outdated", "Search", "Override", "Eject", "ExportPrepare", "StoreVerify", "StorePrune", "Pack", "Schema", "Dlx", "ExecTool"],
        "bindings/rust/src/lib.rs": ["pub fn init", "pub fn add", "pub fn remove", "pub fn update", "pub fn outdated", "pub fn search", "pub fn override_pkg", "pub fn eject", "pub fn export_prepare", "pub fn store_verify", "pub fn store_prune", "pub fn pack", "pub fn schema", "pub fn dlx", "pub fn exec_tool"],
        "bindings/go/gdpm_cgo.go": ["func (c *Client) Init", "func (c *Client) Schema", "func (c *Client) StoreVerify", "func (c *Client) StorePrune", "func (c *Client) Pack", "func (c *Client) Dlx", "func (c *Client) ExecTool"],
        "bindings/go/gdpm_wazero.go": ["func (c *Client) Init", "func (c *Client) Schema", "func (c *Client) StoreVerify", "func (c *Client) StorePrune", "func (c *Client) Pack", "func (c *Client) Dlx", "func (c *Client) ExecTool"],
    }
    for rel_bind, symbols in binding_checks.items():
        btxt = (REPO / rel_bind).read_text(encoding="utf-8")
        for sym in symbols:
            require(sym in btxt, f"Missing helper '{sym}' in {rel_bind}")

    for required_doc in [
        "AGENTS.md",
        "CLAUDE.md",
        "skills/gdpm/SKILL.md",
        "skills/gdpm/references/cli-json-schema.md",
        "skills/gdpm/references/error-remediation.md",
        "skills/gdpm/references/codemode-recipes.md",
        "bindings/rust/build.rs",
        "bindings/go/gdpm_test.go",
        "docker/slim.Dockerfile",
        "docker/godot-ci.Dockerfile",
    ]:
        require((REPO / required_doc).exists(), f"Missing required project file: {required_doc}")
    for df_rel in ("docker/slim.Dockerfile", "docker/godot-ci.Dockerfile"):
        df_txt = (REPO / df_rel).read_text(encoding="utf-8")
        require("USER 10001:10001" in df_txt, f"Missing non-root USER in {df_rel}")
    require("AS builder" in (REPO / "docker/slim.Dockerfile").read_text(encoding="utf-8"), "Missing builder stage in slim.Dockerfile")
    skill_lines = (REPO / "skills/gdpm/SKILL.md").read_text(encoding="utf-8").splitlines()
    require(bool(skill_lines) and skill_lines[0].strip() == "---", "skills/gdpm/SKILL.md missing YAML frontmatter")
    require(len(skill_lines) <= 200, f"skills/gdpm/SKILL.md exceeds 200 lines ({len(skill_lines)})")

    tracked_out = subprocess.check_output(
        ["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard"],
        cwd=REPO,
    )
    for raw_entry in tracked_out.split(b"\x00"):
        if not raw_entry:
            continue
        rel_file = raw_entry.decode("utf-8", errors="surrogateescape")
        file_path = REPO / rel_file
        if not file_path.is_file():
            continue
        raw_bytes = file_path.read_bytes()
        require(b"\x00" not in raw_bytes[:4096], f"Unexpected binary tracked file: {rel_file}")
        text_content = raw_bytes.decode("utf-8", errors="replace")
        privacy_issues = _audit_common.scan_text_privacy(text_content, rel_file, allow_dummy_tokens=True)
        require(not privacy_issues, "Privacy/secret scan failed:\n" + "\n".join(privacy_issues))

    hygiene_violations = check_github_hygiene.audit_repository(REPO)
    require(not hygiene_violations, "Git/GitHub hygiene violations:\n" + "\n".join(hygiene_violations))

    doc_drift = generate_docs.check_up_to_date(REPO)
    require(not doc_drift, "Generated documentation drift:\n" + "\n".join(doc_drift))

    i18n_violations = sync_i18n_docs.audit_repository(REPO)
    require(not i18n_violations, "Bilingual documentation parity violations:\n" + "\n".join(i18n_violations))

    doc_violations = check_docs_engineering.audit_repository(REPO, gdpm_bin=None, run_mermaid_cli=False)
    require(not doc_violations, "Markdown documentation engineering violations:\n" + "\n".join(doc_violations))

    agent_env_violations = check_agent_environment.audit_repository(REPO)
    require(not agent_env_violations, "Multi-agent environment violations:\n" + "\n".join(agent_env_violations))

    _audit_without_pyyaml()
    _audit_cross_platform_and_structural_contracts()

    with tempfile.TemporaryDirectory(prefix="gdpm_pages_static_") as tmp_pages_dir:
        pages_out = Path(tmp_pages_dir) / "site"
        build_pages_site.build_site(REPO, pages_out, build_pages_site.DEFAULT_BASE_URL)
        pages_violations = build_pages_site.verify_built_site(pages_out, REPO)
        require(not pages_violations, "GitHub Pages site violations:\n" + "\n".join(pages_violations))

    pair_count = len(sync_i18n_docs.discover_bilingual_pairs(REPO))
    print(
        f"[PASS] Static audit: {len(schemas)} schemas, {len(gd_files)} GDScript files, "
        f"{len(c_funcs)} C ABI symbols, 23/23 ERR_* parity (core/catalog/skill), {pair_count} bilingual doc pairs, Agent env (8 harnesses), Docs SSOT, GitHub Pages, Git/GitHub hygiene & privacy clean"
    )


def parse_arguments():
    parser = argparse.ArgumentParser(description="gdpm local verification gate.")
    parser.add_argument("--static-only", action="store_true", help="Run only static audit and Git/GitHub hygiene checks.")
    parser.add_argument("--build-only", action="store_true", help="Configure and build Release targets only (skip static audit, tests, and ASan).")
    parser.add_argument("--skip-asan", action="store_true", help="Skip the ASan+UBSan build and test pass.")
    return parser.parse_args()


def main():
    _audit_common.configure_utf8_stdio()
    arguments = parse_arguments()
    clean_env = os.environ.copy()
    clean_env.pop("CMAKE_CXX_COMPILER_LAUNCHER", None)
    clean_env.pop("CMAKE_C_COMPILER_LAUNCHER", None)

    if not arguments.build_only:
        static_audit()
        if arguments.static_only:
            print("\nSTATIC VERIFICATION GATE PASSED.")
            return

    cmake_base = ["cmake", "-S", "core_cpp", "-G", "Ninja"]
    if sys.platform == "darwin":
        sdk_path = ""
        try:
            probed = subprocess.check_output(["xcrun", "--show-sdk-path"], text=True, timeout=10).strip()
            if probed and Path(probed).exists():
                sdk_path = probed
        except (FileNotFoundError, subprocess.CalledProcessError, subprocess.TimeoutExpired):
            sdk_path = ""
        if not sdk_path and Path(SDK_PATH).exists():
            sdk_path = SDK_PATH
        if sdk_path:
            cmake_base += [f"-DCMAKE_OSX_SYSROOT={sdk_path}"]

    run(cmake_base + ["-B", "build", "-DCMAKE_BUILD_TYPE=Release"], env=clean_env, label="Configure Release build")
    run(["cmake", "--build", "build"], env=clean_env, label="Build Release targets (-Werror)")
    if arguments.build_only:
        print("\nRELEASE BUILD SUCCEEDED (build/gdpm, build/gdx, libgdpm_core).")
        return
    run([sys.executable, "tests/run_all_tests.py"], env=clean_env, label="Run Release T1-T17")
    run([sys.executable, "tests/test_advanced.py"], env=clean_env, label="Run Release T18-T34")
    run([sys.executable, "tests/test_agent_engineering.py"], env=clean_env, label="Run Release T35-T42")
    run([sys.executable, "tests/test_roadmap_fullstack.py"], env=clean_env, label="Run Release T43-T50")
    run([sys.executable, "tests/test_completeness.py"], env=clean_env, label="Run Release T51-T60")
    run([sys.executable, "tests/test_git_github_engineering.py"], env=clean_env, label="Run Release T61-T65")
    run([sys.executable, "tests/test_docs_engineering.py"], env=clean_env, label="Run Release T66-T70")
    run([sys.executable, "tests/test_agent_environment.py"], env=clean_env, label="Run Release T71-T78")
    run([sys.executable, "tests/test_github_pages.py"], env=clean_env, label="Run Release T79-T84")
    run([sys.executable, "tests/test_hardening.py"], env=clean_env, label="Run Release T85-T93")

    if arguments.skip_asan:
        print("\nRELEASE VERIFICATION GATES PASSED (Static + Release T1-T93).")
        return

    if os.name == "nt":
        print("\n[INFO] Skipping GCC/Clang ASan+UBSan pass on Windows.")
        print("\nRELEASE VERIFICATION GATES PASSED (Static + Release T1-T93).")
        return

    with tempfile.TemporaryDirectory(prefix="gdpm_asan_") as tmp_asan:
        asan_dir = Path(tmp_asan)
        asan_flags = "-fsanitize=address,undefined -fno-omit-frame-pointer"
        run(
            cmake_base + [
                "-B", str(asan_dir),
                "-DCMAKE_BUILD_TYPE=Debug",
                f"-DCMAKE_CXX_FLAGS={asan_flags}",
                f"-DCMAKE_EXE_LINKER_FLAGS={asan_flags}",
                f"-DCMAKE_SHARED_LINKER_FLAGS={asan_flags}",
            ],
            env=clean_env,
            label="Configure ASan+UBSan build",
        )
        run(["cmake", "--build", str(asan_dir)], env=clean_env, label="Build ASan+UBSan targets (-Werror)")

        asan_env = clean_env.copy()
        asan_env["GDPM_BUILD_DIR"] = str(asan_dir)
        asan_env["GDPM_SKIP_FFI"] = "1"
        asan_env["ASAN_OPTIONS"] = "detect_leaks=0:halt_on_error=1"
        asan_env["UBSAN_OPTIONS"] = "print_stacktrace=1:halt_on_error=1"
        run([sys.executable, "tests/run_all_tests.py"], env=asan_env, label="Run ASan+UBSan T1-T17 (CLI/MCP)")
        run([sys.executable, "tests/test_advanced.py"], env=asan_env, label="Run ASan+UBSan T18-T34")
        run([sys.executable, "tests/test_agent_engineering.py"], env=asan_env, label="Run ASan+UBSan T35-T42")
        run([sys.executable, "tests/test_roadmap_fullstack.py"], env=asan_env, label="Run ASan+UBSan T43-T50")
        run([sys.executable, "tests/test_completeness.py"], env=asan_env, label="Run ASan+UBSan T51-T60")
        run([sys.executable, "tests/test_git_github_engineering.py"], env=asan_env, label="Run ASan+UBSan T61-T65")
        run([sys.executable, "tests/test_docs_engineering.py"], env=asan_env, label="Run ASan+UBSan T66-T70")
        run([sys.executable, "tests/test_agent_environment.py"], env=asan_env, label="Run ASan+UBSan T71-T78")
        run([sys.executable, "tests/test_github_pages.py"], env=asan_env, label="Run ASan+UBSan T79-T84")
        run([sys.executable, "tests/test_hardening.py"], env=asan_env, label="Run ASan+UBSan T85-T93")

    print("\nALL LOCAL VERIFICATION GATES PASSED (Static + Release T1-T93 + ASan/UBSan T1-T93).")


if __name__ == "__main__":
    main()
