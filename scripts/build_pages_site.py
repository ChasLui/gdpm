#!/usr/bin/env python3
from __future__ import annotations

import argparse
import html
import json
import shutil
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

import _audit_common  # noqa: E402
import doctor_agents  # noqa: E402
import generate_docs  # noqa: E402
import pages_i18n  # noqa: E402
import sync_i18n_docs  # noqa: E402
from pages.markdown import (  # noqa: E402
    GITHUB_REPO_URL,
    STATIC_COPY_FILES,
    convert_markdown_to_html,
    estimate_reading_minutes,
    extract_display_title,
)
from pages.templates import (  # noqa: E402
    base_path_prefix,
    locale_site_path,
    render_404_body,
    render_errors_body,
    render_landing_body,
    render_page_shell,
    render_playground_body,
    render_schemas_body,
    root_prefix_for,
)
from pages.verifier import REQUIRED_SITE_FILES, verify_built_site  # noqa: E402

DEFAULT_BASE_URL = "https://chaslui.github.io/gdpm"
PLAYGROUND_STATIC_FILES = ("playground.css", "playground.js", "opfs-vfs.js", "worker.js")
SITE_STATIC_FILES = ("favicon.svg", "site.css", "site.js")


def build_repo_to_site_map(repo_root: Path) -> list[tuple[str, str, str]]:
    entries: list[tuple[str, str, str]] = [
        ("README.md", "overview.html", "Overview"),
        ("docs/README.md", "docs/index.html", "Docs Hub"),
    ]
    docs_dir = repo_root / "docs"
    if docs_dir.is_dir():
        for doc_path in sorted(docs_dir.glob("*.md")):
            if doc_path.name == "README.md":
                continue
            if doc_path.name == "index.md":
                raise ValueError("docs/index.md collides with docs/README.md -> docs/index.html")
            entries.append((f"docs/{doc_path.name}", f"docs/{doc_path.stem}.html", "Specifications"))
    adr_dir = docs_dir / "adr"
    if adr_dir.is_dir():
        for adr_path in sorted(adr_dir.glob("*.md")):
            entries.append((f"docs/adr/{adr_path.name}", f"docs/adr/{adr_path.stem}.html", "ADRs"))
    entries.append(("skills/gdpm/SKILL.md", "skills/gdpm/index.html", "Agent Skill"))
    refs_dir = repo_root / "skills" / "gdpm" / "references"
    if refs_dir.is_dir():
        for ref_path in sorted(refs_dir.glob("*.md")):
            entries.append((f"skills/gdpm/references/{ref_path.name}", f"skills/gdpm/references/{ref_path.stem}.html", "Agent Skill"))
    for root_doc in ("AGENTS.md", "GEMINI.md", "CONTRIBUTING.md", "SECURITY.md", "CODE_OF_CONDUCT.md", "CHANGELOG.md"):
        if (repo_root / root_doc).is_file():
            entries.append((root_doc, f"{Path(root_doc).stem}.html", "Governance"))
    return entries


def build_ssot_payload(repo_root: Path, base_url: str) -> dict[str, object]:
    schemas = generate_docs.parse_schemas(repo_root)
    c_exports = generate_docs.parse_c_abi_exports(repo_root)
    error_codes = generate_docs.parse_error_catalog(repo_root)
    mcp_surface = generate_docs.parse_mcp_surface(repo_root)
    cli_commands = generate_docs.parse_cli_commands(repo_root)
    test_suites = generate_docs.extract_test_suites(repo_root)
    total_tests = sum(int(suite["count"]) for suite in test_suites)
    harnesses = sorted(doctor_agents.HARNESS_SPECS.keys())
    bilingual_pairs = sync_i18n_docs.discover_bilingual_pairs(repo_root)
    return {
        "project": "gdpm",
        "base_url": base_url.rstrip("/"),
        "repository": GITHUB_REPO_URL,
        "locales": list(pages_i18n.LOCALES),
        "bilingual_pair_count": len(bilingual_pairs),
        "bilingual_pairs": [
            {
                "canonical": pair["canonical"],
                "zh_mirror": pair["zh_mirror"],
                "auto_generated": pair["auto_generated"],
            }
            for pair in bilingual_pairs
        ],
        "invariants": {
            "schemas": len(schemas),
            "c_abi_exports": len(c_exports),
            "error_codes": len(error_codes),
            "mcp_tools": len(mcp_surface["tools"]),
            "mcp_resources": len(mcp_surface["resources"]),
            "mcp_prompts": len(mcp_surface["prompts"]),
            "cli_commands": len(cli_commands),
            "harnesses": len(harnesses),
            "tests": total_tests,
        },
        "schemas": schemas,
        "c_abi_exports": c_exports,
        "error_codes": error_codes,
        "mcp": mcp_surface,
        "cli_commands": cli_commands,
        "test_suites": test_suites,
        "harnesses": harnesses,
    }


def _copy_static_assets(repo_root: Path, out_dir: Path, wasm_dir: Path | None) -> None:
    (out_dir / ".nojekyll").write_text("", encoding="utf-8", newline="\n")
    for asset_name in SITE_STATIC_FILES:
        shutil.copyfile(repo_root / "web" / "site" / asset_name, out_dir / "assets" / asset_name)
    for pg_file in PLAYGROUND_STATIC_FILES:
        shutil.copyfile(repo_root / "web" / "playground" / pg_file, out_dir / "playground" / pg_file)
    if wasm_dir is not None:
        resolved_wasm_dir = wasm_dir.resolve()
        target_wasm_dir = out_dir / "playground" / "wasm"
        target_wasm_dir.mkdir(parents=True, exist_ok=True)
        for artifact_name in ("gdpm.js", "gdpm.wasm", "manifest.json"):
            src_artifact = resolved_wasm_dir / artifact_name
            if src_artifact.is_file():
                shutil.copyfile(src_artifact, target_wasm_dir / artifact_name)
    for static_file in STATIC_COPY_FILES:
        src = repo_root / static_file
        if src.is_file():
            shutil.copyfile(src, out_dir / static_file)
    for schema_path in sorted((repo_root / "schemas" / "v1").glob("*.schema.json")):
        shutil.copyfile(schema_path, out_dir / "schemas" / "v1" / schema_path.name)


def _write_sitemap_and_robots(out_dir: Path, normalized_base: str, sitemap_base_paths: list[str]) -> None:
    sitemap_urls: list[str] = []
    for base_rel in sorted(set(sitemap_base_paths)):
        en_rel = "" if base_rel == "index.html" else base_rel
        zh_rel = locale_site_path(base_rel, "zh-CN")
        en_loc = html.escape(f"{normalized_base}/{en_rel}")
        zh_loc = html.escape(f"{normalized_base}/{zh_rel}")
        for loc in (en_loc, zh_loc):
            sitemap_urls.append(
                f'  <url><loc>{loc}</loc>'
                f'<xhtml:link rel="alternate" hreflang="en" href="{en_loc}"/>'
                f'<xhtml:link rel="alternate" hreflang="zh-CN" href="{zh_loc}"/>'
                f"</url>"
            )
    sitemap_xml = (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9" xmlns:xhtml="http://www.w3.org/1999/xhtml">\n'
        + "\n".join(sitemap_urls)
        + "\n</urlset>\n"
    )
    (out_dir / "sitemap.xml").write_text(sitemap_xml, encoding="utf-8", newline="\n")
    (out_dir / "robots.txt").write_text(
        f"User-agent: *\nAllow: /\nSitemap: {normalized_base}/sitemap.xml\n",
        encoding="utf-8",
        newline="\n",
    )


def _base_search_entries(locale: str) -> list[dict[str, object]]:
    return [
        {
            "title": pages_i18n.t(locale, "search_home_title"),
            "path": locale_site_path("index.html", locale),
            "category": "Portal",
            "category_label": pages_i18n.cat_label(locale, "Portal"),
            "summary": pages_i18n.t(locale, "search_home_summary"),
            "headings": [pages_i18n.t(locale, "matrix_title"), pages_i18n.t(locale, "roles_title")],
            "keywords": ["godot", "gdpm", "gdx", "mcp", "cas"],
        },
        {
            "title": pages_i18n.t(locale, "search_pg_title"),
            "path": locale_site_path("playground/index.html", locale),
            "category": "Portal",
            "category_label": pages_i18n.cat_label(locale, "Portal"),
            "summary": pages_i18n.t(locale, "search_pg_summary"),
            "headings": [pages_i18n.t(locale, "pg_title")],
            "keywords": ["wasm", "vfs", "opfs", "playground", "sandbox", "memfs", "browser", "演练场"],
        },
        {
            "title": pages_i18n.t(locale, "search_err_title"),
            "path": locale_site_path("errors/index.html", locale),
            "category": "Portal",
            "category_label": pages_i18n.cat_label(locale, "Portal"),
            "summary": pages_i18n.t(locale, "search_err_summary"),
            "headings": [pages_i18n.t(locale, "errors_title")],
            "keywords": ["error", "remediation", "exit_code", "错误码"],
        },
        {
            "title": pages_i18n.t(locale, "search_schema_title"),
            "path": locale_site_path("schemas/index.html", locale),
            "category": "Portal",
            "category_label": pages_i18n.cat_label(locale, "Portal"),
            "summary": pages_i18n.t(locale, "search_schema_summary"),
            "headings": [pages_i18n.t(locale, "schemas_title")],
            "keywords": ["schema", "draft-2020-12", "validation", "契约"],
        },
    ]


def build_site(
    repo_root: Path,
    out_dir: Path,
    base_url: str,
    wasm_dir: Path | None = None,
) -> dict[str, object]:
    repo_root = repo_root.resolve()
    out_dir = out_dir.resolve()
    if out_dir == repo_root or out_dir in repo_root.parents:
        raise ValueError(f"Refusing to overwrite repository root or ancestor: {out_dir}")
    normalized_base = base_url.rstrip("/")
    not_found_prefix = base_path_prefix(normalized_base)

    if out_dir.exists():
        shutil.rmtree(out_dir)
    for subdir in ("assets", "api", "errors", "schemas/v1", "playground"):
        (out_dir / subdir).mkdir(parents=True, exist_ok=True)
    _copy_static_assets(repo_root, out_dir, wasm_dir)

    ssot = build_ssot_payload(repo_root, normalized_base)
    (out_dir / "api" / "ssot.json").write_text(
        json.dumps(ssot, indent=2, sort_keys=True, ensure_ascii=False) + "\n",
        encoding="utf-8",
        newline="\n",
    )

    map_entries = build_repo_to_site_map(repo_root)
    for repo_rel, _base_site_rel, _category in map_entries:
        candidate = repo_root / repo_rel
        try:
            candidate.resolve().relative_to(repo_root)
        except ValueError as err:
            raise ValueError(f"Markdown source escapes repo root via symlink: {repo_rel}") from err
    sitemap_base_paths = ["index.html", "playground/index.html", "errors/index.html", "schemas/index.html"] + [
        base_site_rel for _repo_rel, base_site_rel, _category in map_entries
    ]
    raw_docs_cache: dict[tuple[str, str], str] = {}
    for repo_rel, _base_site_rel, _category in map_entries:
        raw_docs_cache[("en", repo_rel)] = (repo_root / repo_rel).read_text(encoding="utf-8")
        zh_rel = sync_i18n_docs.zh_mirror_path(repo_rel)
        zh_candidate = repo_root / zh_rel
        if not zh_candidate.is_file():
            raise FileNotFoundError(f"Missing zh-CN mirror '{zh_rel}' for canonical '{repo_rel}'")
        try:
            zh_candidate.resolve().relative_to(repo_root)
        except ValueError as err:
            raise ValueError(f"zh-CN mirror escapes repo root via symlink: {zh_rel}") from err
        raw_docs_cache[("zh-CN", repo_rel)] = zh_candidate.read_text(encoding="utf-8")

    bilingual_repo_to_site: dict[str, str] = {}
    for repo_rel, base_site_rel, _category in map_entries:
        bilingual_repo_to_site[repo_rel] = locale_site_path(base_site_rel, "en")
        bilingual_repo_to_site[sync_i18n_docs.zh_mirror_path(repo_rel)] = locale_site_path(base_site_rel, "zh-CN")

    for locale in pages_i18n.LOCALES:
        repo_to_site = dict(bilingual_repo_to_site)
        display_titles = {
            base_site_rel: pages_i18n.doc_title(
                locale,
                repo_rel,
                extract_display_title(raw_docs_cache[(locale, repo_rel)], Path(repo_rel).stem),
            )
            for repo_rel, base_site_rel, _category in map_entries
        }
        search_entries = _base_search_entries(locale)

        def write_page(base_rel: str, content: str) -> None:
            dest = out_dir / locale_site_path(base_rel, locale)
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_text(content, encoding="utf-8", newline="\n")

        write_page(
            "index.html",
            render_page_shell(
                title=pages_i18n.t(locale, "home_title"),
                body_html=render_landing_body(ssot, locale),
                site_rel_path=locale_site_path("index.html", locale),
                base_url=normalized_base,
                map_entries=map_entries,
                display_titles=display_titles,
                full_width=True,
                locale=locale,
                base_rel_path="index.html",
            ),
        )
        write_page(
            "404.html",
            render_page_shell(
                title="404",
                body_html=render_404_body(locale, prefix=not_found_prefix),
                site_rel_path=locale_site_path("404.html", locale),
                base_url=normalized_base,
                map_entries=map_entries,
                display_titles=display_titles,
                full_width=True,
                locale=locale,
                base_rel_path="404.html",
                root_prefix_override=not_found_prefix,
            ),
        )
        write_page(
            "errors/index.html",
            render_page_shell(
                title=pages_i18n.t(locale, "errors_title"),
                body_html=render_errors_body(ssot, locale),
                site_rel_path=locale_site_path("errors/index.html", locale),
                base_url=normalized_base,
                map_entries=map_entries,
                display_titles=display_titles,
                full_width=True,
                locale=locale,
                base_rel_path="errors/index.html",
            ),
        )
        schemas_loc_rel = locale_site_path("schemas/index.html", locale)
        write_page(
            "schemas/index.html",
            render_page_shell(
                title=pages_i18n.t(locale, "schemas_title"),
                body_html=render_schemas_body(ssot, repo_root, locale, prefix=root_prefix_for(schemas_loc_rel)),
                site_rel_path=schemas_loc_rel,
                base_url=normalized_base,
                map_entries=map_entries,
                display_titles=display_titles,
                full_width=True,
                locale=locale,
                base_rel_path="schemas/index.html",
            ),
        )
        pg_loc_rel = locale_site_path("playground/index.html", locale)
        pg_prefix = root_prefix_for(pg_loc_rel)
        write_page(
            "playground/index.html",
            render_page_shell(
                title=pages_i18n.t(locale, "pg_title"),
                body_html=render_playground_body(ssot, locale, prefix=pg_prefix),
                site_rel_path=pg_loc_rel,
                base_url=normalized_base,
                map_entries=map_entries,
                display_titles=display_titles,
                description=pages_i18n.t(locale, "pg_desc"),
                full_width=True,
                extra_head_html=f'<link rel="stylesheet" href="{pg_prefix}playground/playground.css">',
                extra_scripts_html=f'<script src="{pg_prefix}playground/playground.js" defer></script>',
                locale=locale,
                base_rel_path="playground/index.html",
            ),
        )

        for idx, (repo_rel, base_site_rel, category) in enumerate(map_entries):
            actual_repo_rel = repo_rel if locale == "en" else sync_i18n_docs.zh_mirror_path(repo_rel)
            raw_md = raw_docs_cache[(locale, repo_rel)]
            loc_site_rel = locale_site_path(base_site_rel, locale)
            title, content_html, toc, summary = convert_markdown_to_html(
                raw_md, repo_root / actual_repo_rel, loc_site_rel, repo_root, repo_to_site, locale
            )
            prev_page = (display_titles[map_entries[idx - 1][1]], locale_site_path(map_entries[idx - 1][1], locale)) if idx > 0 else None
            next_page = (display_titles[map_entries[idx + 1][1]], locale_site_path(map_entries[idx + 1][1], locale)) if idx + 1 < len(map_entries) else None
            write_page(
                base_site_rel,
                render_page_shell(
                    title=title,
                    body_html=content_html,
                    site_rel_path=loc_site_rel,
                    base_url=normalized_base,
                    map_entries=map_entries,
                    display_titles=display_titles,
                    toc=toc,
                    description=summary,
                    full_width=False,
                    category=category,
                    source_repo_rel=actual_repo_rel,
                    reading_minutes=estimate_reading_minutes(raw_md),
                    prev_page=prev_page,
                    next_page=next_page,
                    locale=locale,
                    base_rel_path=base_site_rel,
                ),
            )
            search_entries.append(
                {
                    "title": title,
                    "path": loc_site_rel,
                    "category": category,
                    "category_label": pages_i18n.cat_label(locale, category),
                    "summary": summary,
                    "headings": [item[1] for item in toc],
                    "keywords": [Path(repo_rel).stem, title],
                }
            )

        for err_entry in ssot["error_codes"]:
            code = str(err_entry["code"])
            err_summary = (
                pages_i18n.ERROR_DESCRIPTIONS_ZH.get(code, str(err_entry["description"]))
                if locale == "zh-CN"
                else str(err_entry["description"])
            )
            search_entries.append(
                {
                    "title": code,
                    "path": f"{locale_site_path('errors/index.html', locale)}#{code}",
                    "category": "Error Code",
                    "category_label": pages_i18n.cat_label(locale, "Error Code"),
                    "summary": err_summary,
                    "headings": [],
                    "keywords": [str(err_entry["action"]), str(err_entry["command"])],
                }
            )
        for cmd_entry in ssot["cli_commands"]:
            primary = str(cmd_entry["primary"])
            search_entries.append(
                {
                    "title": f"gdpm {primary}",
                    "path": locale_site_path("docs/reference-matrix.html", locale),
                    "category": "CLI Command",
                    "category_label": pages_i18n.cat_label(locale, "CLI Command"),
                    "summary": str(cmd_entry["summary"]),
                    "headings": [],
                    "keywords": [str(cmd_entry["usage"])],
                }
            )
        for tool_name in ssot["mcp"]["tools"]:
            search_entries.append(
                {
                    "title": str(tool_name),
                    "path": locale_site_path("docs/reference-matrix.html", locale),
                    "category": "MCP Tool",
                    "category_label": pages_i18n.cat_label(locale, "MCP Tool"),
                    "summary": pages_i18n.t(locale, "search_mcp_summary"),
                    "headings": [],
                    "keywords": ["mcp", str(tool_name)],
                }
            )

        search_out = out_dir / locale_site_path("search-index.json", locale)
        search_out.parent.mkdir(parents=True, exist_ok=True)
        search_out.write_text(
            json.dumps(search_entries, indent=2, sort_keys=True, ensure_ascii=False) + "\n",
            encoding="utf-8",
            newline="\n",
        )

    _write_sitemap_and_robots(out_dir, normalized_base, sitemap_base_paths)
    return ssot


def parse_arguments() -> argparse.Namespace:
    repo_default = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description="Build and verify the zero-dependency GitHub Pages site for gdpm.")
    parser.add_argument("--repo", type=Path, default=repo_default, help="Repository root directory.")
    parser.add_argument("--out", type=Path, default=repo_default / "_site", help="Output directory.")
    parser.add_argument("--base-url", default=DEFAULT_BASE_URL, help="Canonical GitHub Pages base URL.")
    parser.add_argument("--wasm-dir", type=Path, default=None, help="Directory containing built gdpm.js and gdpm.wasm.")
    parser.add_argument("--require-wasm", action="store_true", help="Fail verification if WASM playground artifacts are missing.")
    parser.add_argument("--verify", action="store_true", help="Verify built site integrity after generation.")
    return parser.parse_args()


def main() -> int:
    _audit_common.configure_utf8_stdio()
    arguments = parse_arguments()
    repo_root = arguments.repo.resolve()
    out_dir = arguments.out.resolve()
    build_site(repo_root, out_dir, arguments.base_url, wasm_dir=arguments.wasm_dir)
    if arguments.verify:
        violations = verify_built_site(out_dir, repo_root, require_wasm=arguments.require_wasm)
        if violations:
            for item in violations:
                print(f"[pages] ERROR: {item}", file=sys.stderr)
            return 1
    page_count = len(list(out_dir.rglob("*.html")))
    print(f"[PASS] Built GitHub Pages site at {out_dir} ({page_count} HTML pages)")
    return 0


__all__ = ["DEFAULT_BASE_URL", "REQUIRED_SITE_FILES", "build_site", "verify_built_site", "main"]

if __name__ == "__main__":
    sys.exit(main())
