from __future__ import annotations

import hashlib
import html
import html.parser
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
    "llms-zh.txt",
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

PLACEHOLDER_LEAK_RE = re.compile(r"\x00|PH\d+\x00")
CONTROL_AND_WS_RE = re.compile(r"[\x00-\x20\x7f]+")
UNSAFE_URI_RE = re.compile(r"^(?:javascript|data|vbscript):", re.IGNORECASE)
URI_ATTRS = frozenset({"href", "src", "action", "formaction", "xlink:href", "poster"})
PORTAL_CHROME_BASE_PAGES = frozenset({
    "index.html",
    "404.html",
    "errors/index.html",
    "schemas/index.html",
    "playground/index.html",
})
CJK_CHAR_RE = re.compile(r"[\u4e00-\u9fff]")


class _DocBodyTextParser(html.parser.HTMLParser):
    def __init__(self) -> None:
        super().__init__(convert_charrefs=True)
        self._article_depth = 0
        self._skip_depth = 0
        self.parts: list[str] = []

    def handle_starttag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        tag_l = tag.lower()
        attr_map = {k.lower(): (v or "") for k, v in attrs}
        if self._article_depth > 0:
            if tag_l == "article":
                self._article_depth += 1
            elif tag_l in ("pre", "code", "script", "style"):
                self._skip_depth += 1
        elif tag_l == "article" and "doc-body" in attr_map.get("class", "").split():
            self._article_depth = 1

    def handle_endtag(self, tag: str) -> None:
        tag_l = tag.lower()
        if self._article_depth > 0:
            if self._skip_depth > 0 and tag_l in ("pre", "code", "script", "style"):
                self._skip_depth -= 1
            elif tag_l == "article":
                self._article_depth -= 1

    def handle_data(self, data: str) -> None:
        if self._article_depth > 0 and self._skip_depth == 0:
            self.parts.append(data)

    def prose(self) -> str:
        text = " ".join(self.parts)
        return text.replace("简体中文", "").replace("English", "")


class _SiteSecurityParser(html.parser.HTMLParser):
    def __init__(self) -> None:
        super().__init__(convert_charrefs=True)
        self.refs: list[str] = []
        self.ids: list[str] = []
        self.duplicate_ids: list[str] = []
        self.seen_ids: set[str] = set()
        self.security_issues: list[str] = []
        self._in_script = False
        self._script_has_src = False
        self._script_buf: list[str] = []

    def handle_starttag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        tag_l = tag.lower()
        has_src = False
        for raw_name, raw_val in attrs:
            name_l = raw_name.lower()
            val = raw_val or ""
            if name_l == "class" and "source-lang-notice" in val.split():
                self.security_issues.append("forbidden source-lang-notice fallback banner present")
            if name_l.startswith("on"):
                self.security_issues.append(f"forbidden event handler attribute '{name_l}' on <{tag_l}>")
            if name_l == "srcdoc":
                self.security_issues.append(f"forbidden 'srcdoc' attribute on <{tag_l}>")
            if name_l == "id" and val:
                if val in self.seen_ids:
                    self.duplicate_ids.append(val)
                self.seen_ids.add(val)
                self.ids.append(val)
            if name_l in URI_ATTRS:
                cleaned = CONTROL_AND_WS_RE.sub("", val)
                if UNSAFE_URI_RE.match(cleaned):
                    self.security_issues.append(f"unsafe URI scheme in '{name_l}' on <{tag_l}>")
                if name_l in ("href", "src"):
                    self.refs.append(val)
                if name_l == "src" and cleaned:
                    has_src = True
        if tag_l == "script":
            self._in_script = True
            self._script_has_src = has_src
            self._script_buf = []

    def handle_startendtag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        self.handle_starttag(tag, attrs)
        if tag.lower() == "script":
            self.handle_endtag(tag)

    def handle_data(self, data: str) -> None:
        if self._in_script:
            self._script_buf.append(data)

    def handle_endtag(self, tag: str) -> None:
        if tag.lower() == "script" and self._in_script:
            body = "".join(self._script_buf).strip()
            if body and not self._script_has_src:
                self.security_issues.append("forbidden inline <script> body")
            self._in_script = False
            self._script_has_src = False
            self._script_buf = []


def _resolve_site_target(out_dir: Path, html_path: Path, base_prefix: str, decoded_ref: str) -> tuple[Path | None, str, str]:
    no_frag, raw_frag = (decoded_ref.split("#", 1) if "#" in decoded_ref else (decoded_ref, ""))
    path_part = no_frag.split("?", 1)[0]
    fragment = urllib.parse.unquote(raw_frag)
    if not path_part:
        return html_path.resolve(), path_part, fragment
    if path_part.startswith(base_prefix):
        rel_from_root = urllib.parse.unquote(path_part[len(base_prefix) :])
        target = (out_dir / rel_from_root).resolve()
    else:
        target = (html_path.parent / urllib.parse.unquote(path_part)).resolve()
    if path_part.endswith("/") and target.is_dir():
        target = (target / "index.html").resolve()
    return target, path_part, fragment


def verify_built_site(out_dir: Path, repo_root: Path, require_wasm: bool = False) -> list[str]:
    out_dir = out_dir.resolve()
    repo_root = repo_root.resolve()
    violations: list[str] = []

    for rel_file in REQUIRED_SITE_FILES:
        if not (out_dir / rel_file).is_file():
            violations.append(f"missing required site file: {rel_file}")

    wasm_bin = out_dir / "playground" / "wasm" / "gdpm.wasm"
    wasm_js = out_dir / "playground" / "wasm" / "gdpm.js"
    wasm_manifest = out_dir / "playground" / "wasm" / "manifest.json"
    if require_wasm or wasm_bin.exists() or wasm_js.exists():
        if not wasm_bin.is_file():
            violations.append("missing WASM binary: playground/wasm/gdpm.wasm")
        else:
            raw_wasm = wasm_bin.read_bytes()
            if len(raw_wasm) < 32768 or raw_wasm[:8] != _audit_common.WASM_MAGIC:
                violations.append("invalid WASM binary header or size: playground/wasm/gdpm.wasm")
        if not wasm_js.is_file():
            violations.append("missing WASM glue script: playground/wasm/gdpm.js")
        if wasm_manifest.is_file():
            try:
                mdata = json.loads(wasm_manifest.read_text(encoding="utf-8"))
                if wasm_bin.is_file():
                    actual_wasm_sha = hashlib.sha256(wasm_bin.read_bytes()).hexdigest()
                    if mdata.get("wasm_sha256") and mdata["wasm_sha256"] != actual_wasm_sha:
                        violations.append("playground/wasm/manifest.json wasm_sha256 mismatch")
                    if mdata.get("wasm_bytes") is not None and int(mdata["wasm_bytes"]) != wasm_bin.stat().st_size:
                        violations.append("playground/wasm/manifest.json wasm_bytes mismatch")
                if wasm_js.is_file():
                    actual_js_sha = hashlib.sha256(wasm_js.read_bytes()).hexdigest()
                    if mdata.get("js_sha256") and mdata["js_sha256"] != actual_js_sha:
                        violations.append("playground/wasm/manifest.json js_sha256 mismatch")
                    if mdata.get("js_bytes") is not None and int(mdata["js_bytes"]) != wasm_js.stat().st_size:
                        violations.append("playground/wasm/manifest.json js_bytes mismatch")
            except (json.JSONDecodeError, ValueError, TypeError) as error:
                violations.append(f"playground/wasm/manifest.json invalid: {error}")

    repo_schemas = sorted((repo_root / "schemas" / "v1").glob("*.schema.json"))
    if len(repo_schemas) != 7:
        violations.append(f"expected 7 repo schemas, found {len(repo_schemas)}")
    for schema_path in repo_schemas:
        copied = out_dir / "schemas" / "v1" / schema_path.name
        if not copied.is_file():
            violations.append(f"missing mirrored schema: schemas/v1/{schema_path.name}")
        elif copied.read_bytes() != schema_path.read_bytes():
            violations.append(f"mirrored schema drift: schemas/v1/{schema_path.name}")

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
    parsed_by_file: dict[Path, _SiteSecurityParser] = {}
    ids_by_file: dict[Path, set[str]] = {}
    for html_path in html_files:
        content = html_path.read_text(encoding="utf-8")
        parser = _SiteSecurityParser()
        parser.feed(content)
        parser.close()
        resolved = html_path.resolve()
        parsed_by_file[resolved] = parser
        ids_by_file[resolved] = set(parser.ids)

    for html_path in html_files:
        rel_html = html_path.relative_to(out_dir).as_posix()
        content = html_path.read_text(encoding="utf-8")
        parser = parsed_by_file[html_path.resolve()]
        if PLACEHOLDER_LEAK_RE.search(content):
            violations.append(f"{rel_html}: contains NUL byte or unexpanded placeholder remnant")
        for issue in parser.security_issues:
            violations.append(f"{rel_html}: {issue}")
        for dup_id in sorted(set(parser.duplicate_ids)):
            violations.append(f"{rel_html}: duplicate id '{dup_id}'")
        expected_lang = "zh-CN" if rel_html.startswith("zh-CN/") else "en"
        if f'<html lang="{expected_lang}">' not in content:
            violations.append(f"{rel_html}: missing expected <html lang=\"{expected_lang}\">")
        for hreflang in ("en", "zh-CN", "x-default"):
            if f'hreflang="{hreflang}"' not in content:
                violations.append(f"{rel_html}: missing hreflang=\"{hreflang}\" alternate link")
        logical_rel = rel_html[len("zh-CN/") :] if rel_html.startswith("zh-CN/") else rel_html
        if logical_rel not in PORTAL_CHROME_BASE_PAGES:
            body_parser = _DocBodyTextParser()
            body_parser.feed(content)
            body_parser.close()
            cjk_len = len(CJK_CHAR_RE.findall(body_parser.prose()))
            if expected_lang == "en" and cjk_len > 25:
                violations.append(f"{rel_html}: EN doc body contains {cjk_len} CJK prose chars (max 25)")
            elif expected_lang == "zh-CN" and cjk_len < 20:
                violations.append(f"{rel_html}: zh-CN doc body contains only {cjk_len} CJK prose chars (min 20)")
        for ref in parser.refs:
            decoded_ref = ref.strip()
            if not decoded_ref or decoded_ref.startswith(("http://", "https://", "mailto:")):
                continue
            if decoded_ref.startswith("#"):
                fragment = urllib.parse.unquote(decoded_ref[1:])
                if fragment and fragment not in ids_by_file.get(html_path.resolve(), set()):
                    violations.append(f"{rel_html}: missing local anchor '#{fragment}'")
                continue
            target, path_part, fragment = _resolve_site_target(out_dir, html_path, base_prefix, decoded_ref)
            if target is None:
                continue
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

    for search_rel in ("search-index.json", "zh-CN/search-index.json"):
        search_index_path = out_dir / search_rel
        if search_index_path.is_file():
            try:
                search_data = json.loads(search_index_path.read_text(encoding="utf-8"))
                if not isinstance(search_data, list) or not search_data:
                    violations.append(f"{search_rel} must be a non-empty JSON array")
                else:
                    for item in search_data:
                        raw_p = str(item.get("path", "")) if isinstance(item, dict) else ""
                        if not raw_p:
                            violations.append(f"{search_rel}: entry missing path")
                            continue
                        target, _path_part, fragment = _resolve_site_target(out_dir, out_dir / "index.html", base_prefix, raw_p)
                        if target is None or not target.is_file():
                            violations.append(f"{search_rel}: broken entry path '{raw_p}'")
                        elif fragment and target.suffix == ".html" and fragment not in ids_by_file.get(target, set()):
                            violations.append(f"{search_rel}: broken entry fragment '{raw_p}'")
            except json.JSONDecodeError as error:
                violations.append(f"{search_rel} invalid JSON: {error}")

    text_suffixes = {".html", ".json", ".txt", ".xml", ".css", ".js", ".svg"}
    for asset_path in sorted(out_dir.rglob("*")):
        if not asset_path.is_file() or asset_path.suffix not in text_suffixes:
            continue
        rel_asset = asset_path.relative_to(out_dir).as_posix()
        text = asset_path.read_text(encoding="utf-8", errors="replace")
        violations.extend(_audit_common.scan_text_privacy(text, rel_asset, allow_dummy_tokens=True))

    return violations
