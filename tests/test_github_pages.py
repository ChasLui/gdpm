#!/usr/bin/env python3
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "scripts"))
import build_pages_site  # noqa: E402
import check_github_hygiene  # noqa: E402
import generate_docs  # noqa: E402

BASE_URL = "https://chaslui.github.io/gdpm"


def test_t79_build_and_verify_pages_site():
    with tempfile.TemporaryDirectory(prefix="gdpm_t79_") as tmp:
        out_dir = Path(tmp) / "site"
        proc = subprocess.run(
            [
                sys.executable,
                str(REPO / "scripts" / "build_pages_site.py"),
                "--repo",
                str(REPO),
                "--out",
                str(out_dir),
                "--base-url",
                BASE_URL,
                "--verify",
            ],
            capture_output=True,
            text=True,
        )
        assert proc.returncode == 0, f"T79 build_pages_site failed:\n{proc.stderr}\n{proc.stdout}"

        for required_rel in (
            ".nojekyll",
            "index.html",
            "404.html",
            "robots.txt",
            "sitemap.xml",
            "llms.txt",
            "llms-zh.txt",
            "search-index.json",
            "api/ssot.json",
            "errors/index.html",
            "schemas/index.html",
            "playground/index.html",
            "playground/playground.css",
            "playground/playground.js",
            "playground/opfs-vfs.js",
            "playground/worker.js",
            "zh-CN/index.html",
            "zh-CN/playground/index.html",
            "zh-CN/errors/index.html",
            "zh-CN/schemas/index.html",
            "zh-CN/search-index.json",
            "docs/index.html",
            "docs/architecture.html",
            "zh-CN/docs/architecture.html",
            "zh-CN/overview.html",
            "skills/gdpm/index.html",
            "assets/site.css",
            "assets/site.js",
            "assets/favicon.svg",
        ):
            assert (out_dir / required_rel).is_file(), f"T79 missing output file: {required_rel}"

        repo_schemas = sorted((REPO / "schemas" / "v1").glob("*.schema.json"))
        assert len(repo_schemas) == 7
        for schema_path in repo_schemas:
            mirrored = out_dir / "schemas" / "v1" / schema_path.name
            assert mirrored.is_file() and mirrored.read_bytes() == schema_path.read_bytes(), (
                f"T79 mirrored schema mismatch: {schema_path.name}"
            )

        assert 'class="tok-' in (out_dir / "index.html").read_text(encoding="utf-8")
        schemas_html = (out_dir / "schemas" / "index.html").read_text(encoding="utf-8")
        assert 'class="tok-' in schemas_html
        assert schemas_html.count('<details class="schema-viewer">') == 7

        errors_html = (out_dir / "errors" / "index.html").read_text(encoding="utf-8")
        ssot = json.loads((out_dir / "api" / "ssot.json").read_text(encoding="utf-8"))
        for err_entry in ssot["error_codes"]:
            err_code = err_entry["code"]
            assert f'id="{err_code}"' in errors_html, f"T79 missing error permalink id={err_code}"

        doc_html = (out_dir / "docs" / "architecture.html").read_text(encoding="utf-8")
        assert 'id="read-progress"' in doc_html
        assert 'class="pager"' in doc_html
        assert 'class="heading-anchor"' in doc_html
        assert 'class="source-lang-notice"' not in doc_html
        html_files = list(out_dir.rglob("*.html"))
        assert len(html_files) >= 70, f"T79 expected at least 70 HTML pages, got {len(html_files)}"
        for html_file in html_files:
            assert 'class="source-lang-notice"' not in html_file.read_text(encoding="utf-8"), (
                f"T79 unexpected source-lang-notice element in {html_file}"
            )

        css_text = (out_dir / "assets" / "site.css").read_text(encoding="utf-8")
        for token in ("::selection", "tabular-nums", "prefers-reduced-motion"):
            assert token in css_text, f"T79 missing craft CSS token: {token}"
        assert "border-left: 4px" not in css_text, "T79 forbidden thick border-left found in site.css"

    print(f"[PASS] T79: GitHub Pages build & live integrity verification ({len(html_files)} HTML pages, 7 verbatim schemas)")


def test_t80_pages_verifier_negative_fixtures():
    with tempfile.TemporaryDirectory(prefix="gdpm_t80_") as tmp:
        base_dir = Path(tmp) / "base"
        build_pages_site.build_site(REPO, base_dir, BASE_URL)
        assert not build_pages_site.verify_built_site(base_dir, REPO)

        broken_link_dir = Path(tmp) / "broken_link"
        shutil.copytree(base_dir, broken_link_dir)
        index_html = (broken_link_dir / "index.html").read_text(encoding="utf-8")
        (broken_link_dir / "index.html").write_text(
            index_html + '\n<a href="docs/does-not-exist.html">bad</a>\n',
            encoding="utf-8",
        )
        errors = build_pages_site.verify_built_site(broken_link_dir, REPO)
        assert any("broken relative link" in item for item in errors), f"T80 missed broken link: {errors}"

        broken_anchor_dir = Path(tmp) / "broken_anchor"
        shutil.copytree(base_dir, broken_anchor_dir)
        (broken_anchor_dir / "index.html").write_text(
            index_html + '\n<a href="docs/index.html#no-such-anchor">bad</a>\n',
            encoding="utf-8",
        )
        errors = build_pages_site.verify_built_site(broken_anchor_dir, REPO)
        assert any("broken fragment" in item for item in errors), f"T80 missed broken anchor: {errors}"

        missing_nojekyll_dir = Path(tmp) / "no_nojekyll"
        shutil.copytree(base_dir, missing_nojekyll_dir)
        (missing_nojekyll_dir / ".nojekyll").unlink()
        errors = build_pages_site.verify_built_site(missing_nojekyll_dir, REPO)
        assert any(".nojekyll" in item for item in errors), f"T80 missed missing .nojekyll: {errors}"

        schema_drift_dir = Path(tmp) / "schema_drift"
        shutil.copytree(base_dir, schema_drift_dir)
        (schema_drift_dir / "schemas" / "v1" / "godot.schema.json").write_text("{}\n", encoding="utf-8")
        errors = build_pages_site.verify_built_site(schema_drift_dir, REPO)
        assert any("mirrored schema drift" in item for item in errors), f"T80 missed schema drift: {errors}"

        leaked_path_dir = Path(tmp) / "leaked_path"
        shutil.copytree(base_dir, leaked_path_dir)
        fake_path = "/" + "Users/" + "alice/private"
        (leaked_path_dir / "index.html").write_text(
            index_html + f"\n<!-- {fake_path} -->\n",
            encoding="utf-8",
        )
        errors = build_pages_site.verify_built_site(leaked_path_dir, REPO)
        assert any("personal path leaked" in item for item in errors), f"T80 missed personal path: {errors}"

        fallback_banner_dir = Path(tmp) / "fallback_banner"
        shutil.copytree(base_dir, fallback_banner_dir)
        (fallback_banner_dir / "index.html").write_text(
            index_html + '\n<div class="source-lang-notice">fallback</div>\n',
            encoding="utf-8",
        )
        errors = build_pages_site.verify_built_site(fallback_banner_dir, REPO)
        assert any("source-lang-notice" in item for item in errors), f"T80 missed source-lang-notice: {errors}"

        import re as _re

        article_re = _re.compile(r'(<article class="doc-body">)(.*?)(</article>)', _re.DOTALL)
        zh_untranslated_dir = Path(tmp) / "zh_untranslated"
        shutil.copytree(base_dir, zh_untranslated_dir)
        zh_arch_path = zh_untranslated_dir / "zh-CN" / "docs" / "architecture.html"
        zh_arch_html = zh_arch_path.read_text(encoding="utf-8")
        zh_arch_mut, n_sub = article_re.subn(
            r"\1<p>Pure English prose without Chinese characters inside the translated body.</p>\3",
            zh_arch_html,
            count=1,
        )
        assert n_sub == 1
        zh_arch_path.write_text(zh_arch_mut, encoding="utf-8")
        errors = build_pages_site.verify_built_site(zh_untranslated_dir, REPO)
        assert any("zh-CN doc body contains only" in item for item in errors), f"T80 missed untranslated zh-CN body: {errors}"

        en_cjk_dir = Path(tmp) / "en_cjk"
        shutil.copytree(base_dir, en_cjk_dir)
        en_arch_path = en_cjk_dir / "docs" / "architecture.html"
        en_arch_html = en_arch_path.read_text(encoding="utf-8")
        en_arch_mut, n_sub = article_re.subn(
            r"\1<p>这段英文文档正文中不小心混入了超过二十五个简体中文字符用于验证语言纯度门禁能够拦截。</p>\3",
            en_arch_html,
            count=1,
        )
        assert n_sub == 1
        en_arch_path.write_text(en_arch_mut, encoding="utf-8")
        errors = build_pages_site.verify_built_site(en_cjk_dir, REPO)
        assert any("EN doc body contains" in item for item in errors), f"T80 missed CJK leak in EN body: {errors}"

    print("[PASS] T80: GitHub Pages verifier negative fixtures (links/anchors/.nojekyll/schemas/privacy)")


def test_t81_pages_workflow_and_settings_governance():
    pages_workflow = REPO / ".github" / "workflows" / "pages.yml"
    assert pages_workflow.is_file(), "T81 missing .github/workflows/pages.yml"
    assert not check_github_hygiene.audit_pages_workflow(pages_workflow, REPO)

    with tempfile.TemporaryDirectory(prefix="gdpm_t81_") as tmp:
        bad_wf = Path(tmp) / "pages.yml"
        upload_pin = "actions/upload-pages-artifact@184611a949513b20f61dfa428290541c8711cfdf # v5.0.1"
        deploy_pin = "actions/deploy-pages@368f82528645a54fb793d4d04e342629a3f51346 # v5.0.1"
        bad_wf.write_text(
            "name: bad-pages\n"
            "on:\n  pull_request:\n"
            "permissions:\n  contents: read\n  pages: write\n"
            "concurrency:\n  group: pages\n  cancel-in-progress: true\n"
            "jobs:\n"
            "  deploy-pages:\n"
            "    runs-on: ubuntu-latest\n"
            "    timeout-minutes: 5\n"
            "    steps:\n"
            f"      - uses: {upload_pin}\n"
            f"      - uses: {deploy_pin}\n",
            encoding="utf-8",
        )
        errors = check_github_hygiene.audit_pages_workflow(bad_wf, Path(tmp))
        assert any("pages: write" in item for item in errors), f"T81 missed top-level pages: write: {errors}"
        assert any("cancel-in-progress: false" in item for item in errors), f"T81 missed cancel-in-progress: {errors}"
        assert any("pull_request" in item for item in errors), f"T81 missed pull_request guard: {errors}"

    settings = json.loads((REPO / ".github" / "repo-settings.json").read_text(encoding="utf-8"))
    assert settings.get("settings", {}).get("homepage", "").startswith("https://")
    assert settings.get("pages", {}).get("build_type") == "workflow"

    sync_proc = subprocess.run(
        [sys.executable, str(REPO / "scripts" / "sync_github_settings.py"), "--dry-run", "--apply-pages"],
        cwd=REPO,
        capture_output=True,
        text=True,
    )
    assert sync_proc.returncode == 0, f"T81 sync_github_settings dry-run failed: {sync_proc.stderr}"
    assert "Pages: build_type=workflow" in sync_proc.stdout, f"T81 missing Pages plan in output: {sync_proc.stdout}"

    print("[PASS] T81: Pages workflow hardening, repo-settings.json & sync dry-run governance")


def test_t82_pages_determinism_and_ssot_parity():
    with tempfile.TemporaryDirectory(prefix="gdpm_t82_") as tmp:
        dir_a = Path(tmp) / "run_a"
        dir_b = Path(tmp) / "run_b"
        build_pages_site.build_site(REPO, dir_a, BASE_URL)
        build_pages_site.build_site(REPO, dir_b, BASE_URL)

        files_a = sorted(str(p.relative_to(dir_a)) for p in dir_a.rglob("*") if p.is_file())
        files_b = sorted(str(p.relative_to(dir_b)) for p in dir_b.rglob("*") if p.is_file())
        assert files_a == files_b, "T82 non-deterministic output file list"

        for key_rel in ("api/ssot.json", "search-index.json", "zh-CN/search-index.json", "sitemap.xml", "index.html", "zh-CN/index.html", "assets/site.css", "assets/site.js"):
            assert (dir_a / key_rel).read_bytes() == (dir_b / key_rel).read_bytes(), (
                f"T82 non-deterministic content in {key_rel}"
            )

        ssot = json.loads((dir_a / "api" / "ssot.json").read_text(encoding="utf-8"))
        invariants = ssot["invariants"]
        assert invariants["schemas"] == 7
        assert invariants["c_abi_exports"] == 7
        assert invariants["error_codes"] == 23
        assert invariants["mcp_tools"] == 10
        assert invariants["mcp_resources"] == 5
        assert invariants["mcp_prompts"] == 4
        assert invariants["harnesses"] == 8
        expected_tests = sum(int(suite["count"]) for suite in generate_docs.extract_test_suites(REPO))
        assert expected_tests >= 93, f"T82 expected at least 93 tests, got {expected_tests}"
        assert invariants["tests"] == expected_tests, (
            f"T82 expected {expected_tests} tests in api/ssot.json, got {invariants['tests']}"
        )
        assert ssot.get("bilingual_pair_count") == 30, (
            f"T82 expected 30 bilingual pairs in api/ssot.json, got {ssot.get('bilingual_pair_count')}"
        )
        assert len(ssot.get("bilingual_pairs", [])) == 30

    print(f"[PASS] T82: GitHub Pages build determinism & SSOT API parity ({expected_tests} tests, 8 harnesses)")


def test_t83_wasm_playground_assets_and_verifier():
    with tempfile.TemporaryDirectory(prefix="gdpm_t83_") as tmp:
        out_dir = Path(tmp) / "site"
        build_pages_site.build_site(REPO, out_dir, BASE_URL)
        pg_html = (out_dir / "playground" / "index.html").read_text(encoding="utf-8")
        pg_css = (out_dir / "playground" / "playground.css").read_text(encoding="utf-8")
        pg_js = (out_dir / "playground" / "playground.js").read_text(encoding="utf-8")
        pg_opfs = (out_dir / "playground" / "opfs-vfs.js").read_text(encoding="utf-8")
        pg_worker = (out_dir / "playground" / "worker.js").read_text(encoding="utf-8")

        for id_token in (
            'id="pg-status"',
            'id="pg-vfs-status"',
            'id="pg-vfs-backend"',
            'id="pg-scenario"',
            'id="pg-host-flavor"',
            'id="pg-file-tree"',
            'id="pg-editor"',
            'id="pg-cmd-input"',
        ):
            assert id_token in pg_html, f"T83 missing playground element {id_token}"
        assert "border-left: 4px" not in pg_css, "T83 forbidden thick border-left in playground.css"
        assert "createSyncAccessHandle" in pg_opfs, "T83 opfs-vfs.js missing createSyncAccessHandle"
        assert "createOpfsVfs" in pg_worker, "T83 worker missing createOpfsVfs integration"
        assert "gdpm_wasm_exec_with_config" in pg_worker, "T83 worker missing gdpm_wasm_exec_with_config call"
        assert "fetchCommunityRegistry" in pg_worker, "T83 worker missing fetchCommunityRegistry handler"
        assert "_gdpm_wasm_free(outPtr)" not in pg_worker, "T83 worker.js must not free static WASM result outPtr"
        assert '"godot-ui": "^2.1.0"' in pg_worker, "T83 worker.js virtual registry dependency must use SemVer string"
        assert "file:///registry/index.json" in pg_js, "T83 playground missing virtual registry URL"
        assert "community-index.json" in pg_js, "T83 playground missing community registry scenario"
        assert "preserveBanner" in pg_js, "T83 playground.js must preserve scenario banner during initial auto-exec"
        assert "innerHTML" not in pg_js, "T83 playground.js must not use innerHTML"
        assert "innerHTML" not in pg_opfs, "T83 opfs-vfs.js must not use innerHTML"

        missing_errors = build_pages_site.verify_built_site(out_dir, REPO, require_wasm=True)
        assert any("missing WASM binary" in item for item in missing_errors), f"T83 missed require_wasm check: {missing_errors}"

        fake_wasm_dir = Path(tmp) / "fake_wasm"
        fake_wasm_dir.mkdir(parents=True)
        (fake_wasm_dir / "gdpm.js").write_text("var createGdpmModule = function() {};\n", encoding="utf-8")
        (fake_wasm_dir / "gdpm.wasm").write_bytes(b"\x00asm\x01\x00\x00\x00" + b"\x00" * 40000)

        with_wasm_dir = Path(tmp) / "site_with_wasm"
        build_pages_site.build_site(REPO, with_wasm_dir, BASE_URL, wasm_dir=fake_wasm_dir)
        assert not build_pages_site.verify_built_site(with_wasm_dir, REPO, require_wasm=True)

        (with_wasm_dir / "playground" / "wasm" / "gdpm.wasm").write_bytes(b"NOT_WASM")
        corrupt_errors = build_pages_site.verify_built_site(with_wasm_dir, REPO, require_wasm=True)
        assert any("invalid WASM binary header" in item for item in corrupt_errors), f"T83 missed corrupt WASM check: {corrupt_errors}"

    pages_wf = (REPO / ".github" / "workflows" / "pages.yml").read_text(encoding="utf-8")
    for required_snippet in (
        "emscripten-core/setup-emsdk@",
        "scripts/build_wasm.py",
        "tests/test_wasm_runtime.mjs",
        "tests/test_opfs_vfs.mjs",
        "--require-wasm",
    ):
        assert required_snippet in pages_wf, f"T83 pages.yml missing '{required_snippet}'"

    built_wasm = REPO / "build" / "wasm" / "gdpm.wasm"
    if built_wasm.is_file():
        for script_name in ("test_wasm_runtime.mjs", "test_opfs_vfs.mjs"):
            runtime_proc = subprocess.run(
                ["node", str(REPO / "tests" / script_name), str(REPO / "build" / "wasm")],
                cwd=REPO,
                capture_output=True,
                text=True,
            )
            assert runtime_proc.returncode == 0, f"T83 {script_name} failed:\n{runtime_proc.stderr}\n{runtime_proc.stdout}"

    print("[PASS] T83: WASM playground assets, verifier guards, workflow wiring & runtime check")


def test_t84_pages_i18n_en_and_zh_cn():
    import pages_i18n  # noqa: E402

    with tempfile.TemporaryDirectory(prefix="gdpm_t84_") as tmp:
        out_dir = Path(tmp) / "site"
        build_pages_site.build_site(REPO, out_dir, BASE_URL)
        violations = build_pages_site.verify_built_site(out_dir, REPO)
        assert not violations, "T84 verify_built_site failed:\n" + "\n".join(violations)

        ssot = json.loads((out_dir / "api" / "ssot.json").read_text(encoding="utf-8"))
        assert ssot.get("locales") == ["en", "zh-CN"]
        for err_entry in ssot["error_codes"]:
            code = str(err_entry["code"])
            assert code in pages_i18n.ERROR_DESCRIPTIONS_ZH, f"T84 missing zh-CN error desc for {code}"
        for schema_entry in ssot["schemas"]:
            target = str(schema_entry["target"])
            assert target in pages_i18n.SCHEMA_TITLES_ZH, f"T84 missing zh-CN schema title for {target}"

        en_index = (out_dir / "index.html").read_text(encoding="utf-8")
        zh_index = (out_dir / "zh-CN" / "index.html").read_text(encoding="utf-8")
        assert '<html lang="en">' in en_index and 'href="zh-CN/index.html"' in en_index
        assert '<html lang="zh-CN">' in zh_index and 'href="../index.html"' in zh_index
        assert "一核十一端，统一入口" in zh_index

        en_arch = (out_dir / "docs" / "architecture.html").read_text(encoding="utf-8")
        zh_arch = (out_dir / "zh-CN" / "docs" / "architecture.html").read_text(encoding="utf-8")
        zh_overview = (out_dir / "zh-CN" / "overview.html").read_text(encoding="utf-8")
        assert 'class="source-lang-notice"' not in en_arch and 'class="source-lang-notice"' not in zh_arch
        assert "blob/main/docs/architecture.md" in en_arch
        assert "blob/main/docs/zh-CN/architecture.md" in zh_arch
        assert "系统架构" in zh_arch
        assert "快速开始" in zh_overview or "核心特性" in zh_overview or "gdpm" in zh_overview

        zh_pg = (out_dir / "zh-CN" / "playground" / "index.html").read_text(encoding="utf-8")
        assert 'data-worker-url="../../playground/worker.js"' in zh_pg
        assert 'href="../../playground/playground.css"' in zh_pg
        assert 'src="../../playground/playground.js"' in zh_pg

        zh_schemas = (out_dir / "zh-CN" / "schemas" / "index.html").read_text(encoding="utf-8")
        assert 'href="../../schemas/v1/godot.schema.json"' in zh_schemas

        zh_errors = (out_dir / "zh-CN" / "errors" / "index.html").read_text(encoding="utf-8")
        assert "规范错误码浏览器" in zh_errors
        assert pages_i18n.ERROR_DESCRIPTIONS_ZH["ERR_HASH_MISMATCH"] in zh_errors

        zh_search = json.loads((out_dir / "zh-CN" / "search-index.json").read_text(encoding="utf-8"))
        assert any(item["path"] == "zh-CN/playground/index.html" and "演练场" in item["title"] for item in zh_search)

        sitemap = (out_dir / "sitemap.xml").read_text(encoding="utf-8")
        assert 'xmlns:xhtml="http://www.w3.org/1999/xhtml"' in sitemap
        assert f"{BASE_URL}/zh-CN/playground/index.html" in sitemap
        assert 'hreflang="zh-CN"' in sitemap

    print("[PASS] T84: Bilingual i18n (en + zh-CN) hreflang, switcher, schemas, errors, search & OPFS worker sharing")


def main():
    test_t79_build_and_verify_pages_site()
    test_t80_pages_verifier_negative_fixtures()
    test_t81_pages_workflow_and_settings_governance()
    test_t82_pages_determinism_and_ssot_parity()
    test_t83_wasm_playground_assets_and_verifier()
    test_t84_pages_i18n_en_and_zh_cn()
    print("ALL GITHUB PAGES TESTS PASSED (T79-T84).")


if __name__ == "__main__":
    main()
