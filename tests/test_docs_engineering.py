#!/usr/bin/env python3
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "scripts"))
import check_docs_engineering  # noqa: E402
import generate_docs  # noqa: E402


def resolve_gdpm_binary() -> Path:
    build_dir = Path(os.environ.get("GDPM_BUILD_DIR", REPO / "build"))
    binary_name = "gdpm.exe" if os.name == "nt" else "gdpm"
    return build_dir / binary_name


def test_t66_markdown_structure_links_and_negative_fixtures():
    violations = check_docs_engineering.audit_repository(REPO, gdpm_bin=None, run_mermaid_cli=False)
    assert not violations, f"T66 repository docs audit failed: {violations}"

    with tempfile.TemporaryDirectory(prefix="gdpm_t66_") as tmp:
        fixture_root = Path(tmp)
        sample_file = fixture_root / "sample.md"
        slug_cache: dict[Path, set[str]] = {}

        sample_file.write_text("# Title\n\n[Missing](./nope.md)\n", encoding="utf-8")
        found = check_docs_engineering.audit_markdown_file(sample_file, fixture_root, slug_cache)
        assert any("broken link target" in item for item in found), f"T66 missed broken link: {found}"

        sample_file.write_text("# 中文标题\n\n[Bad](#不存在锚点)\n", encoding="utf-8")
        slug_cache.clear()
        found = check_docs_engineering.audit_markdown_file(sample_file, fixture_root, slug_cache)
        assert any("broken anchor" in item for item in found), f"T66 missed broken CJK anchor: {found}"

        sample_file.write_text("# Title\n\n### Skipped\n", encoding="utf-8")
        slug_cache.clear()
        found = check_docs_engineering.audit_markdown_file(sample_file, fixture_root, slug_cache)
        assert any("skipped heading level" in item for item in found), f"T66 missed skipped heading: {found}"

        sample_file.write_text("# Title\n\n## Same\n\n## Same\n", encoding="utf-8")
        slug_cache.clear()
        found = check_docs_engineering.audit_markdown_file(sample_file, fixture_root, slug_cache)
        assert any("duplicate sibling heading" in item for item in found), f"T66 missed duplicate heading: {found}"

        sample_file.write_text("# Title\n\n```\nplain\n```\n", encoding="utf-8")
        slug_cache.clear()
        found = check_docs_engineering.audit_markdown_file(sample_file, fixture_root, slug_cache)
        assert any("missing language tag" in item for item in found), f"T66 missed unlabelled fence: {found}"

        sample_file.write_text("# Title\n\nVisit https://example.com/docs today.\n", encoding="utf-8")
        slug_cache.clear()
        found = check_docs_engineering.audit_markdown_file(sample_file, fixture_root, slug_cache)
        assert any("bare URL" in item for item in found), f"T66 missed bare URL: {found}"

        sample_file.write_text("# Title\n\n| A | B |\n| --- | --- |\n| 1 | 2 | 3 |\n", encoding="utf-8")
        slug_cache.clear()
        found = check_docs_engineering.audit_markdown_file(sample_file, fixture_root, slug_cache)
        assert any("malformed table row" in item for item in found), f"T66 missed malformed table: {found}"

        sample_file.write_text("# Title\n\n本文档暂未进入代码实现。\n", encoding="utf-8")
        slug_cache.clear()
        found = check_docs_engineering.audit_markdown_file(
            sample_file, fixture_root, slug_cache, check_stale_text=True
        )
        assert any("stale pre-implementation text" in item for item in found), f"T66 missed stale text: {found}"

        sample_file.write_bytes(b"# Title\r\n\r\nHello.\r\n")
        slug_cache.clear()
        found = check_docs_engineering.audit_markdown_file(sample_file, fixture_root, slug_cache)
        assert any("CRLF" in item for item in found), f"T66 missed CRLF endings: {found}"

    print("[PASS] T66: Markdown structure, link/anchor integrity & negative fixtures")


def test_t67_mermaid_validation_and_negative_fixtures():
    md_files = check_docs_engineering.collect_markdown_files(REPO)
    cli_violations = check_docs_engineering.run_mermaid_cli_check(REPO, md_files)
    assert not cli_violations, f"T67 mermaid-lint failed: {cli_violations}"

    empty_found = check_docs_engineering.validate_mermaid_block("fx.md", 1, ["   "])
    assert any("empty mermaid" in item for item in empty_found), f"T67 missed empty mermaid: {empty_found}"

    unsupported_found = check_docs_engineering.validate_mermaid_block(
        "fx.md", 1, ["gantt", "    title Bad"]
    )
    assert any("unsupported mermaid" in item for item in unsupported_found), (
        f"T67 missed unsupported diagram: {unsupported_found}"
    )

    html_found = check_docs_engineering.validate_mermaid_block(
        "fx.md", 1, ["flowchart LR", '    A["Line1<br/>Line2"] --> B["OK"]']
    )
    assert any("raw HTML tag" in item for item in html_found), f"T67 missed raw HTML tag: {html_found}"

    quote_found = check_docs_engineering.validate_mermaid_block(
        "fx.md", 1, ["flowchart LR", '    A["Unbalanced] --> B["OK"]']
    )
    assert any("unbalanced double quotes" in item for item in quote_found), (
        f"T67 missed unbalanced quotes: {quote_found}"
    )

    print("[PASS] T67: Mermaid diagram validation & negative fixtures")


def test_t68_live_schema_self_bootstrapping_validation():
    gdpm_bin = resolve_gdpm_binary()
    assert gdpm_bin.is_file(), f"T68 missing compiled gdpm binary at {gdpm_bin}"

    violations = check_docs_engineering.audit_repository(REPO, gdpm_bin=gdpm_bin, run_mermaid_cli=False)
    assert not violations, f"T68 live schema validation failed: {violations}"

    seen_targets: set[str] = set()
    for md_path in check_docs_engineering.collect_markdown_files(REPO):
        for match in check_docs_engineering.SCHEMA_TAG_PATTERN.finditer(md_path.read_text(encoding="utf-8")):
            tag = match.group(1)
            if tag != "none":
                seen_targets.add(tag)
    missing_targets = [t for t in check_docs_engineering.EXPECTED_SCHEMA_TARGETS if t not in seen_targets]
    assert not missing_targets, f"T68 missing tagged schema examples: {missing_targets}"

    with tempfile.TemporaryDirectory(prefix="gdpm_t68_") as tmp:
        fixture_root = Path(tmp)
        sample_file = fixture_root / "bad_examples.md"

        sample_file.write_text(
            "# Bad Envelope\n\n<!-- gdpm:schema=cli-envelope -->\n\n```json\n"
            '{"schema_version": 1, "command": "add", "ok": false, "exit_code": 2}\n```\n',
            encoding="utf-8",
        )
        found = check_docs_engineering.audit_markdown_file(
            sample_file, fixture_root, {}, gdpm_bin=gdpm_bin
        )
        assert any("failed schema 'cli-envelope'" in item for item in found), (
            f"T68 live validator failed to reject invalid cli-envelope: {found}"
        )

        sample_file.write_text(
            "# Bad JSON\n\n```json\n{broken: true}\n```\n",
            encoding="utf-8",
        )
        found = check_docs_engineering.audit_markdown_file(
            sample_file, fixture_root, {}, gdpm_bin=gdpm_bin
        )
        assert any("invalid JSON block" in item for item in found), f"T68 missed broken JSON: {found}"

    print("[PASS] T68: live doc-to-schema validation (7/7 schemas) & negative fixtures")


def test_t69_ssot_drift_and_generator_idempotency():
    check_proc = subprocess.run(
        [sys.executable, str(REPO / "scripts" / "generate_docs.py"), "--check"],
        cwd=REPO,
        capture_output=True,
        text=True,
    )
    assert check_proc.returncode == 0, f"T69 generate_docs --check failed: {check_proc.stderr}"

    with tempfile.TemporaryDirectory(prefix="gdpm_t69_") as tmp:
        fixture_root = Path(tmp)
        for rel in (
            "core_cpp/src/agent_support.hpp",
            "core_cpp/src/engine.cpp",
            "core_cpp/include/gdpm_c_api.h",
            "core_cpp/targets/cli_native/main.cpp",
            "docs/README.md",
            "docs/reference-matrix.md",
            "docs/module-contracts.md",
            "docs/json-schema.md",
            "docs/agent-integration.md",
            "docs/cli-and-ci.md",
            "skills/gdpm/references/error-remediation.md",
            "skills/gdpm/references/cli-json-schema.md",
            ".github/PULL_REQUEST_TEMPLATE.md",
            "llms.txt",
        ):
            dest = fixture_root / rel
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(REPO / rel, dest)
        shutil.copytree(REPO / "schemas", fixture_root / "schemas")
        shutil.copytree(REPO / "tests", fixture_root / "tests")
        shutil.copytree(REPO / "docs" / "adr", fixture_root / "docs" / "adr")

        (fixture_root / "docs" / "reference-matrix.md").write_text("# Drifted\n", encoding="utf-8")
        (fixture_root / "llms.txt").write_text("# Drifted\n", encoding="utf-8")
        drifted = generate_docs.check_up_to_date(fixture_root)
        assert len(drifted) >= 2, f"T69 failed to detect generated drift: {drifted}"

        generate_docs.sync_generated_docs(fixture_root)
        assert not generate_docs.check_up_to_date(fixture_root), "T69 generator not idempotent after --write"

        remediation_file = fixture_root / "skills" / "gdpm" / "references" / "error-remediation.md"
        remediation_file.write_text(
            remediation_file.read_text(encoding="utf-8").replace("`ERR_HASH_MISMATCH`", "`REMOVED`"),
            encoding="utf-8",
        )
        drift_violations = check_docs_engineering.check_ssot_drift(fixture_root)
        assert any("ERR_HASH_MISMATCH" in item for item in drift_violations), (
            f"T69 missed SSOT error code drift: {drift_violations}"
        )

        pr_tpl = fixture_root / ".github" / "PULL_REQUEST_TEMPLATE.md"
        pr_tpl.write_text(pr_tpl.read_text(encoding="utf-8").replace("T93", "T92"), encoding="utf-8")
        range_violations = check_docs_engineering.check_ssot_drift(fixture_root)
        assert any(
            "PULL_REQUEST_TEMPLATE.md" in item and "stale verification range" in item
            for item in range_violations
        ), f"T69 missed stale test range drift: {range_violations}"

        (fixture_root / "README.md").write_text("# Root\n\n[Hub](./docs/README.md)\n", encoding="utf-8")
        (fixture_root / "docs" / "orphan.md").write_text(
            "# Orphan\n\n> [Root](../README.md) [Hub](./README.md)\n",
            encoding="utf-8",
        )
        nav_violations = check_docs_engineering.check_navigation_graph(fixture_root)
        assert any("orphan.md" in item for item in nav_violations), (
            f"T69 missed orphan doc detection: {nav_violations}"
        )

        import os as _os
        import sync_i18n_docs  # noqa: E402

        ascii_env = _os.environ.copy()
        ascii_env["PYTHONIOENCODING"] = "ascii:strict"
        ascii_env["PYTHONUTF8"] = "0"
        status_proc = subprocess.run(
            [sys.executable, str(REPO / "scripts" / "sync_i18n_docs.py"), "--status", "--json"],
            cwd=REPO,
            env=ascii_env,
            capture_output=True,
            text=True,
            encoding="utf-8",
        )
        assert status_proc.returncode == 0, f"T69 ASCII stdio sync_i18n_docs failed: {status_proc.stderr}"
        assert json.loads(status_proc.stdout).get("ok") is True

        zh_hub_copy = fixture_root / "docs" / "zh-CN" / "README.md"
        zh_hub_copy.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(REPO / "docs" / "zh-CN" / "README.md", zh_hub_copy)
        zh_hub_orig = zh_hub_copy.read_text(encoding="utf-8")
        zh_hub_copy.write_text(zh_hub_orig.replace("| Accepted |", "| Unknown |", 1), encoding="utf-8")
        unk_violations = check_docs_engineering.check_ssot_drift(fixture_root)
        assert any("ADR_INDEX contains '| Unknown |'" in item for item in unk_violations), unk_violations

        zh_hub_copy.write_text(
            zh_hub_orig.replace(
                "<!-- END:GDPM_GENERATED:DOC_CATALOG -->",
                "| [AGENTS.md](./AGENTS.md) | 守则 | `0` | `0` |\n<!-- END:GDPM_GENERATED:DOC_CATALOG -->",
            ),
            encoding="utf-8",
        )
        gov_violations = check_docs_engineering.check_ssot_drift(fixture_root)
        assert any("DOC_CATALOG leaked root governance doc 'AGENTS.md'" in item for item in gov_violations), gov_violations
        zh_hub_copy.unlink()
        zh_hub_copy.parent.rmdir()

        with tempfile.TemporaryDirectory(prefix="gdpm_t69_i18n_") as i18n_tmp:
            i18n_root = Path(i18n_tmp)
            (i18n_root / "docs" / "adr").mkdir(parents=True)
            (i18n_root / "docs" / "zh-CN" / "adr").mkdir(parents=True)
            en_doc = (
                "# Sample Spec\n\n"
                "> [Home](../../README.md)\n\n"
                "## 1. Overview\n\n"
                "This English specification defines deterministic behavior for ERR_INVALID_ARGS validation.\n\n"
                "## 2. Schema\n\n"
                "<!-- gdpm:schema=none -->\n"
                "```json\n"
                '{"ok": true}\n'
                "```\n"
            )
            zh_doc = (
                "# 示例规范\n\n"
                "> [首页](../../../README.zh-CN.md)\n\n"
                "## 1. 概述\n\n"
                "本中文规范严格定义 ERR_INVALID_ARGS 参数校验的确定性行为与错误退出码语义。\n\n"
                "## 2. Schema\n\n"
                "<!-- gdpm:schema=none -->\n"
                "```json\n"
                '{"ok": true}\n'
                "```\n"
            )
            en_rel = "docs/adr/0001-sample.md"
            zh_rel = "docs/zh-CN/adr/0001-sample.md"
            (i18n_root / en_rel).write_text(en_doc, encoding="utf-8")
            assert any("missing zh-CN mirror" in v for v in sync_i18n_docs.audit_repository(i18n_root))

            (i18n_root / zh_rel).write_text(zh_doc.replace("ERR_INVALID_ARGS", "ERR_MISSING"), encoding="utf-8")
            ok_bad, errs_bad = sync_i18n_docs.stamp_pair(i18n_root, en_rel)
            assert not ok_bad and any("ERR_* codes" in e for e in errs_bad), errs_bad

            (i18n_root / zh_rel).write_text(zh_doc, encoding="utf-8")
            ok_good, errs_good = sync_i18n_docs.stamp_pair(i18n_root, en_rel)
            assert ok_good and not errs_good, errs_good
            assert sync_i18n_docs.audit_repository(i18n_root) == []

            (i18n_root / en_rel).write_text(en_doc + "\nUpdated line.\n", encoding="utf-8")
            assert any("stale translation" in v for v in sync_i18n_docs.audit_repository(i18n_root))

            (i18n_root / en_rel).write_text(en_doc, encoding="utf-8")
            (i18n_root / zh_rel).write_text(
                zh_doc.replace("本中文规范严格定义 ERR_INVALID_ARGS 参数校验的确定性行为与错误退出码语义。", "English untranslated ERR_INVALID_ARGS."),
                encoding="utf-8",
            )
            assert any("untranslated" in v for v in sync_i18n_docs.audit_repository(i18n_root))

            (i18n_root / zh_rel).write_text(zh_doc.replace("## 2. Schema\n\n", ""), encoding="utf-8")
            assert any("H2 section count mismatch" in v for v in sync_i18n_docs.audit_repository(i18n_root))

            (i18n_root / zh_rel).write_text(zh_doc, encoding="utf-8")
            ok_restamp, _ = sync_i18n_docs.stamp_pair(i18n_root, en_rel)
            assert ok_restamp
            (i18n_root / "docs" / "zh-CN" / "orphan.md").write_text("# 孤儿\n", encoding="utf-8")
            assert any("orphan zh-CN mirror" in v for v in sync_i18n_docs.audit_repository(i18n_root))

    print("[PASS] T69: SSOT drift detection & generate_docs idempotency")


def test_t70_markdownlint_policy_adrs_and_llms_txt():
    policy_path = REPO / ".markdownlint-cli2.jsonc"
    assert policy_path.is_file(), "T70 missing .markdownlint-cli2.jsonc"
    raw_policy = policy_path.read_text(encoding="utf-8")
    stripped_policy = re.sub(r"^\s*//.*$", "", raw_policy, flags=re.MULTILINE)
    policy = json.loads(stripped_policy)
    cfg = policy.get("config", {})
    for rule_id in ("MD004", "MD022", "MD024", "MD028", "MD031", "MD032", "MD034", "MD040"):
        assert cfg.get(rule_id) not in (None, False), f"T70 policy does not enforce {rule_id}"

    markdownlint_bin = shutil.which("markdownlint-cli2")
    if markdownlint_bin:
        lint_proc = subprocess.run(
            [markdownlint_bin, "**/*.md", "#build/**"],
            cwd=REPO,
            capture_output=True,
            text=True,
        )
        assert lint_proc.returncode == 0, (
            f"T70 markdownlint-cli2 failed:\n{lint_proc.stdout}\n{lint_proc.stderr}"
        )

    expected_adrs = (
        "0000-template.md",
        "0001-single-core-eleven-entrypoints.md",
        "0002-flat-semver-and-volume-sharded-cas.md",
        "0003-agent-first-mcp-and-schema-ssot.md",
        "0004-bilingual-documentation-ssot-and-anti-split-brain.md",
    )
    for adr_name in expected_adrs:
        adr_path = REPO / "docs" / "adr" / adr_name
        assert adr_path.is_file(), f"T70 missing ADR: {adr_name}"
        adr_text = adr_path.read_text(encoding="utf-8")
        for section in ("## Context", "## Decision", "## Consequences"):
            assert section in adr_text, f"T70 ADR {adr_name} missing section '{section}'"

    for llms_name in ("llms.txt", "llms-zh.txt"):
        llms_path = REPO / llms_name
        assert llms_path.is_file(), f"T70 missing {llms_name}"
        llms_links = check_docs_engineering.collect_local_links(llms_path, REPO)
        assert len(llms_links) >= 15, f"T70 expected >= 15 resolved links in {llms_name}, got {len(llms_links)}"

    print("[PASS] T70: markdownlint-cli2 policy, ADR completeness & llms.txt integrity")


def main():
    test_t66_markdown_structure_links_and_negative_fixtures()
    test_t67_mermaid_validation_and_negative_fixtures()
    test_t68_live_schema_self_bootstrapping_validation()
    test_t69_ssot_drift_and_generator_idempotency()
    test_t70_markdownlint_policy_adrs_and_llms_txt()
    print("ALL MARKDOWN DOCS ENGINEERING TESTS PASSED (T66-T70).")


if __name__ == "__main__":
    main()
