#!/usr/bin/env python3
import argparse
import json
import os
import re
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


def run(cmd, env=None, label=""):
    print(f"\n==> {label or ' '.join(cmd)}")
    p = subprocess.run(cmd, cwd=REPO, env=env)
    if p.returncode != 0:
        sys.exit(p.returncode)


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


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

    doc_violations = check_docs_engineering.audit_repository(REPO, gdpm_bin=None, run_mermaid_cli=False)
    require(not doc_violations, "Markdown documentation engineering violations:\n" + "\n".join(doc_violations))

    agent_env_violations = check_agent_environment.audit_repository(REPO)
    require(not agent_env_violations, "Multi-agent environment violations:\n" + "\n".join(agent_env_violations))

    with tempfile.TemporaryDirectory(prefix="gdpm_pages_static_") as tmp_pages_dir:
        pages_out = Path(tmp_pages_dir) / "site"
        build_pages_site.build_site(REPO, pages_out, build_pages_site.DEFAULT_BASE_URL)
        pages_violations = build_pages_site.verify_built_site(pages_out, REPO)
        require(not pages_violations, "GitHub Pages site violations:\n" + "\n".join(pages_violations))

    print(
        f"[PASS] Static audit: {len(schemas)} schemas, {len(gd_files)} GDScript files, "
        f"{len(c_funcs)} C ABI symbols, 23/23 ERR_* parity (core/catalog/skill), Agent env (8 harnesses), Docs SSOT, GitHub Pages, Git/GitHub hygiene & privacy clean"
    )


def parse_arguments():
    parser = argparse.ArgumentParser(description="gdpm local verification gate.")
    parser.add_argument("--static-only", action="store_true", help="Run only static audit and Git/GitHub hygiene checks.")
    parser.add_argument("--build-only", action="store_true", help="Configure and build Release targets only (skip static audit, tests, and ASan).")
    parser.add_argument("--skip-asan", action="store_true", help="Skip the ASan+UBSan build and test pass.")
    return parser.parse_args()


def main():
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
    run([sys.executable, "tests/test_hardening.py"], env=clean_env, label="Run Release T85-T92")

    if arguments.skip_asan:
        print("\nRELEASE VERIFICATION GATES PASSED (Static + Release T1-T92).")
        return

    if os.name == "nt":
        print("\n[INFO] Skipping GCC/Clang ASan+UBSan pass on Windows.")
        print("\nRELEASE VERIFICATION GATES PASSED (Static + Release T1-T92).")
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
        run([sys.executable, "tests/test_hardening.py"], env=asan_env, label="Run ASan+UBSan T85-T92")

    print("\nALL LOCAL VERIFICATION GATES PASSED (Static + Release T1-T92 + ASan/UBSan T1-T92).")


if __name__ == "__main__":
    main()
