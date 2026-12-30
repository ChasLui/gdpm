from __future__ import annotations

import html
import json
import re
import urllib.parse
from pathlib import Path

import _audit_common
import pages_i18n
from pages.templates import base_path_prefix

REQUIRED_SITE_FILES = (
    ".nojekyll",
    "index.html",
    "404.html",
    "robots.txt",
    "sitemap.xml",
    "llms.txt",
    "LICENSE",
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
    "zh-CN/errors/index.html",
    "zh-CN/schemas/index.html",
    "zh-CN/playground/index.html",
    "zh-CN/search-index.json",
    "assets/site.css",
    "assets/site.js",
    "assets/favicon.svg",
)

HTML_REF_PATTERN = re.compile(r'\b(?:href|src)="([^"]+)"')
HTML_ID_PATTERN = re.compile(r'\bid="([^"]+)"')
PLACEHOLDER_LEAK_RE = re.compile(r"\x00|PH\d+\x00")
UNSAFE_URI_ATTR_RE = re.compile(r'\b(?:href|src)\s*=\s*"\s*(?:javascript|data|vbscript):', re.IGNORECASE)


def verify_built_site(out_dir: Path, repo_root: Path, require_wasm: bool = False) -> list[str]:
    out_dir = out_dir.resolve()
    repo_root = repo_root.resolve()
    violations: list[str] = []

    for rel_file in REQUIRED_SITE_FILES:
        if not (out_dir / rel_file).is_file():
            violations.append(f"missing required site file: {rel_file}")

    wasm_bin = out_dir / "playground" / "wasm" / "gdpm.wasm"
    wasm_js = out_dir / "playground" / "wasm" / "gdpm.js"
    if require_wasm or wasm_bin.exists() or wasm_js.exists():
        if not wasm_bin.is_file():
            violations.append("missing WASM binary: playground/wasm/gdpm.wasm")
        else:
            raw_wasm = wasm_bin.read_bytes()
            if len(raw_wasm) < 32768 or raw_wasm[:8] != _audit_common.WASM_MAGIC:
                violations.append("invalid WASM binary header or size: playground/wasm/gdpm.wasm")
        if not wasm_js.is_file():
            violations.append("missing WASM glue script: playground/wasm/gdpm.js")

    repo_schemas = sorted((repo_root / "schemas" / "v1").glob("*.schema.json"))
    if len(repo_schemas) != 7:
        violations.append(f"expected 7 repo schemas, found {len(repo_schemas)}")
    for schema_path in repo_schemas:
        copied = out_dir / "schemas" / "v1" / schema_path.name
        if not copied.is_file():
            violations.append(f"missing mirrored schema: schemas/v1/{schema_path.name}")
        elif copied.read_bytes() != schema_path.read_bytes():
            violations.append(f"mirrored schema drift: schemas/v1/{schema_path.name}")

    for search_rel in ("search-index.json", "zh-CN/search-index.json"):
        search_index_path = out_dir / search_rel
        if search_index_path.is_file():
            try:
                search_data = json.loads(search_index_path.read_text(encoding="utf-8"))
                if not isinstance(search_data, list) or not search_data:
                    violations.append(f"{search_rel} must be a non-empty JSON array")
            except json.JSONDecodeError as error:
                violations.append(f"{search_rel} invalid JSON: {error}")

    base_prefix = "/"
    ssot_path = out_dir / "api" / "ssot.json"
    if ssot_path.is_file():
        try:
            ssot_data = json.loads(ssot_path.read_text(encoding="utf-8"))
            if isinstance(ssot_data.get("base_url"), str):
                base_prefix = base_path_prefix(ssot_data["base_url"])
            if ssot_data.get("locales") != list(pages_i18n.LOCALES):
                violations.append(f"api/ssot.json locales={ssot_data.get('locales')!r} != {list(pages_i18n.LOCALES)!r}")
            invariants = ssot_data.get("invariants", {})
            expected_counts = {
                "schemas": 7,
                "c_abi_exports": 7,
                "error_codes": 23,
                "mcp_tools": 10,
                "harnesses": 8,
            }
            for key, expected_val in expected_counts.items():
                if invariants.get(key) != expected_val:
                    violations.append(f"api/ssot.json invariant '{key}'={invariants.get(key)!r} != {expected_val}")
        except json.JSONDecodeError as error:
            violations.append(f"api/ssot.json invalid JSON: {error}")

    html_files = sorted(out_dir.rglob("*.html"))
    ids_by_file: dict[Path, set[str]] = {}
    for html_path in html_files:
        content = html_path.read_text(encoding="utf-8")
        ids_by_file[html_path.resolve()] = set(HTML_ID_PATTERN.findall(content))

    for html_path in html_files:
        rel_html = html_path.relative_to(out_dir).as_posix()
        content = html_path.read_text(encoding="utf-8")
        if PLACEHOLDER_LEAK_RE.search(content):
            violations.append(f"{rel_html}: contains NUL byte or unexpanded placeholder remnant")
        if UNSAFE_URI_ATTR_RE.search(content):
            violations.append(f"{rel_html}: contains unsafe URI scheme in href/src attribute")
        expected_lang = "zh-CN" if rel_html.startswith("zh-CN/") else "en"
        if f'<html lang="{expected_lang}">' not in content:
            violations.append(f"{rel_html}: missing expected <html lang=\"{expected_lang}\">")
        for hreflang in ("en", "zh-CN", "x-default"):
            if f'hreflang="{hreflang}"' not in content:
                violations.append(f"{rel_html}: missing hreflang=\"{hreflang}\" alternate link")
        for ref in HTML_REF_PATTERN.findall(content):
            decoded_ref = html.unescape(ref).strip()
            if not decoded_ref or decoded_ref.startswith(("http://", "https://", "mailto:")):
                continue
            if decoded_ref.startswith("#"):
                fragment = urllib.parse.unquote(decoded_ref[1:])
                if fragment and fragment not in ids_by_file.get(html_path.resolve(), set()):
                    violations.append(f"{rel_html}: missing local anchor '#{fragment}'")
                continue
            if "#" in decoded_ref:
                path_part, raw_frag = decoded_ref.split("#", 1)
                fragment = urllib.parse.unquote(raw_frag)
            else:
                path_part, fragment = decoded_ref, ""
            if path_part.startswith(base_prefix):
                rel_from_root = urllib.parse.unquote(path_part[len(base_prefix):])
                target = (out_dir / rel_from_root).resolve()
            else:
                target = (html_path.parent / urllib.parse.unquote(path_part)).resolve()
            try:
                target.relative_to(out_dir)
            except ValueError:
                violations.append(f"{rel_html}: relative link escapes site root: {decoded_ref}")
                continue
            if not target.is_file():
                violations.append(f"{rel_html}: broken relative link: {decoded_ref}")
                continue
            if fragment and target.suffix == ".html":
                if fragment not in ids_by_file.get(target, set()):
                    violations.append(f"{rel_html}: broken fragment '#{fragment}' in {path_part}")

    text_suffixes = {".html", ".json", ".txt", ".xml", ".css", ".js", ".svg"}
    for asset_path in sorted(out_dir.rglob("*")):
        if not asset_path.is_file() or asset_path.suffix not in text_suffixes:
            continue
        rel_asset = asset_path.relative_to(out_dir).as_posix()
        text = asset_path.read_text(encoding="utf-8", errors="replace")
        violations.extend(_audit_common.scan_text_privacy(text, rel_asset, allow_dummy_tokens=True))

    return violations
