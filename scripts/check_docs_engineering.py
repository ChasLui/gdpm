#!/usr/bin/env python3
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.parse
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))
import _audit_common  # noqa: E402
import generate_docs  # noqa: E402
import sync_i18n_docs  # noqa: E402

H1_OPTIONAL_FILES = {
    "CLAUDE.md",
    ".github/PULL_REQUEST_TEMPLATE.md",
}
SUPPORTED_MERMAID_TYPES = (
    "flowchart",
    "graph",
    "sequenceDiagram",
    "stateDiagram",
    "stateDiagram-v2",
    "classDiagram",
    "erDiagram",
    "xychart-beta",
)
STALE_PHRASES = (
    "不构成实际源码",
    "不产出实现文件",
    "文档阶段仅定义",
    "规划中的使用方式",
    "进入编码阶段后",
    "编码启动后",
    "设计文档阶段",
    "暂未进入代码实现",
    "暂未落盘",
    "尚未落盘",
    "编码启动就绪状态",
    "非实际源码",
)
SCHEMA_TAG_PATTERN = re.compile(r"<!--\s*gdpm:schema=([a-z0-9-]+)\s*-->")
RAW_HTML_TAG_PATTERN = re.compile(r"</?[A-Za-z][^>]*>")
BARE_URL_PATTERN = re.compile(r"(?<![(\[<\"'`])https?://[^\s)>\]\"']+")
INLINE_LINK_PATTERN = re.compile(r"(?<!!)\[([^\]]*)\]\(([^)]+)\)")
IMAGE_LINK_PATTERN = re.compile(r"!\[([^\]]*)\]\(([^)]+)\)")
HEADING_PATTERN = re.compile(r"^(#{1,6})\s+(.+?)\s*#*$")
BULLET_ASTERISK_PATTERN = re.compile(r"^(?:>\s*)*\s*\*\s+")
EXPECTED_SCHEMA_TARGETS = (
    "godot",
    "lock",
    "registry-index",
    "registry-package",
    "cli-envelope",
    "mcp-plan",
    "cas-project-refs",
)


def compute_github_slug(heading_text: str) -> str:
    normalized = heading_text.strip().lower()
    normalized = re.sub(r"`([^`]*)`", r"\1", normalized)
    normalized = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", normalized)
    normalized = re.sub(r"[^\w\s\u4e00-\u9fff-]", "", normalized)
    normalized = re.sub(r"\s+", "-", normalized.strip())
    return normalized


def collect_markdown_files(repo_root: Path) -> list[Path]:
    discovered: list[Path] = []
    for path in sorted(repo_root.rglob("*.md")):
        rel_parts = path.relative_to(repo_root).parts
        if any(part in {".git", "build", "_site", ".godot", "node_modules", "__pycache__"} for part in rel_parts):
            continue
        if path.is_file():
            discovered.append(path)
    return discovered


def strip_blockquote_prefix(line: str) -> tuple[bool, str]:
    match = re.match(r"^(>+)(?:\s?(.*))?$", line)
    if match:
        return True, match.group(2) or ""
    return False, line


def strip_yaml_frontmatter(lines: list[str]) -> tuple[list[str], int]:
    if not lines or lines[0].strip() != "---":
        return lines, 0
    for idx in range(1, len(lines)):
        if lines[idx].strip() == "---":
            return lines[idx + 1 :], idx + 1
    return lines, 0


def _split_markdown_link_target(raw_inner: str) -> str:
    stripped = raw_inner.strip()
    if stripped.startswith("<"):
        close_idx = stripped.find(">")
        if close_idx != -1:
            return stripped[1:close_idx]
    return stripped.split()[0].strip("<>") if stripped else ""


def extract_heading_slugs(text: str) -> set[str]:
    slugs: set[str] = set()
    counts: dict[str, int] = {}
    in_fence = False
    fence_char = ""
    fence_len = 0
    body_lines, _ = strip_yaml_frontmatter(text.splitlines())
    for line in body_lines:
        _, body = strip_blockquote_prefix(line)
        fence_match = re.match(r"^\s*(`{3,}|~{3,})(.*)$", body)
        if fence_match:
            marker = fence_match.group(1)
            info = fence_match.group(2).strip()
            if not in_fence:
                in_fence = True
                fence_char = marker[0]
                fence_len = len(marker)
            elif marker[0] == fence_char and len(marker) >= fence_len and not info:
                in_fence = False
            continue
        if in_fence:
            continue
        heading_match = HEADING_PATTERN.match(body)
        if heading_match:
            base = compute_github_slug(heading_match.group(2))
            seen = counts.get(base, 0)
            slugs.add(base if seen == 0 else f"{base}-{seen}")
            counts[base] = seen + 1
    return slugs


def validate_mermaid_block(rel_path: str, start_line: int, block_lines: list[str]) -> list[str]:
    violations: list[str] = []
    content_lines = [line.strip() for line in block_lines if line.strip() and not line.strip().startswith("%%")]
    if not content_lines:
        return [f"{rel_path}:{start_line}: empty mermaid diagram block"]
    first_token = content_lines[0].split()[0]
    if first_token not in SUPPORTED_MERMAID_TYPES:
        violations.append(
            f"{rel_path}:{start_line}: unsupported mermaid diagram type '{first_token}'"
        )
    for offset, raw_line in enumerate(block_lines, 1):
        line_no = start_line + offset
        stripped = raw_line.strip()
        if not stripped or stripped.startswith("%%"):
            continue
        if RAW_HTML_TAG_PATTERN.search(stripped):
            violations.append(f"{rel_path}:{line_no}: raw HTML tag forbidden inside mermaid diagram")
        quote_count = stripped.count('"') - stripped.count('\\"')
        if quote_count % 2 != 0:
            violations.append(f"{rel_path}:{line_no}: unbalanced double quotes in mermaid diagram")
    return violations


def validate_json_block_with_gdpm(
    rel_path: str,
    start_line: int,
    schema_target: str,
    payload: str,
    gdpm_bin: Path,
) -> list[str]:
    temp_path: Path | None = None
    try:
        with tempfile.NamedTemporaryFile("w", suffix=".json", encoding="utf-8", delete=False) as temp_file:
            temp_file.write(payload)
            temp_path = Path(temp_file.name)
        proc = subprocess.run(
            [str(gdpm_bin), "validate", "--schema", schema_target, str(temp_path), "--json"],
            capture_output=True,
            text=True,
            timeout=30,
        )
        if proc.returncode != 0:
            detail = proc.stdout.strip() or proc.stderr.strip()
            try:
                envelope = json.loads(proc.stdout)
                error_obj = envelope.get("error") or {}
                detail = error_obj.get("message", detail)
            except json.JSONDecodeError:
                pass
            return [f"{rel_path}:{start_line}: JSON block failed schema '{schema_target}': {detail}"]
    finally:
        if temp_path is not None:
            temp_path.unlink(missing_ok=True)
    return []


def infer_schema_target(parsed_json: object) -> str | None:
    if not isinstance(parsed_json, dict):
        return None
    if "schema_version" in parsed_json and "command" in parsed_json:
        return "cli-envelope"
    if "lockfile_version" in parsed_json:
        return "lock"
    if "plan_hash" in parsed_json and "operations" in parsed_json:
        return "mcp-plan"
    if "index_version" in parsed_json and "packages" in parsed_json:
        return "registry-index"
    if "versions" in parsed_json and "name" in parsed_json:
        return "registry-package"
    if "project_root" in parsed_json and "referenced_hashes" in parsed_json:
        return "cas-project-refs"
    if "name" in parsed_json and "version" in parsed_json and (
        "dependencies" in parsed_json or "godot_version" in parsed_json or "bin" in parsed_json
    ):
        return "godot"
    return None


def strip_inline_code_and_links(line: str) -> str:
    cleaned = re.sub(r"`[^`]*`", "", line)
    cleaned = re.sub(r"!?\[[^\]]*\]\([^)]+\)", "", cleaned)
    cleaned = re.sub(r"<https?://[^>]+>", "", cleaned)
    return cleaned


def audit_markdown_file(
    file_path: Path,
    repo_root: Path,
    slug_cache: dict[Path, set[str]],
    gdpm_bin: Path | None = None,
    schema_targets_seen: set[str] | None = None,
    check_stale_text: bool = False,
) -> list[str]:
    violations: list[str] = []
    repo_root = repo_root.resolve()
    file_path = file_path.resolve()
    rel_path = file_path.relative_to(repo_root).as_posix()
    raw_bytes = file_path.read_bytes()
    if b"\r\n" in raw_bytes:
        violations.append(f"{rel_path}: CRLF line endings detected (use LF)")
    try:
        text = raw_bytes.decode("utf-8")
    except UnicodeDecodeError as error:
        return [f"{rel_path}: invalid UTF-8 ({error})"]

    if text and not text.endswith("\n"):
        violations.append(f"{rel_path}: missing trailing newline")
    if _audit_common.CONFLICT_MARKER_PATTERN.search(text):
        violations.append(f"{rel_path}: unresolved merge conflict marker detected")

    all_lines = text.splitlines()
    lines, line_offset = strip_yaml_frontmatter(all_lines)
    in_fence = False
    fence_char = ""
    fence_len = 0
    fence_lang = ""
    fence_start = 0
    fence_lines: list[str] = []
    pending_schema_tag: str | None = None
    h1_count = 0
    prev_heading_level = 0
    heading_stack: list[tuple[int, str]] = []
    siblings_seen: dict[tuple[tuple[int, str], ...], set[str]] = {}
    table_cols: int | None = None

    for index, raw_line in enumerate(lines, line_offset + 1):
        _is_bq, body = strip_blockquote_prefix(raw_line)
        fence_match = re.match(r"^\s*(`{3,}|~{3,})(.*)$", body)
        if fence_match:
            marker = fence_match.group(1)
            info = fence_match.group(2).strip()
            if not in_fence:
                in_fence = True
                fence_char = marker[0]
                fence_len = len(marker)
                fence_lang = info.split()[0].lower() if info else ""
                fence_start = index
                fence_lines = []
                if not fence_lang:
                    violations.append(f"{rel_path}:{index}: fenced code block missing language tag")
            elif marker[0] == fence_char and len(marker) >= fence_len and not info:
                in_fence = False
                if fence_lang == "mermaid":
                    violations.extend(validate_mermaid_block(rel_path, fence_start, fence_lines))
                elif fence_lang == "json":
                    payload = "\n".join(fence_lines)
                    try:
                        parsed = json.loads(payload)
                    except json.JSONDecodeError as error:
                        violations.append(f"{rel_path}:{fence_start}: invalid JSON block ({error.msg})")
                        pending_schema_tag = None
                    else:
                        tag = pending_schema_tag
                        pending_schema_tag = None
                        if tag is None:
                            inferred = infer_schema_target(parsed)
                            if inferred is not None:
                                violations.append(
                                    f"{rel_path}:{fence_start}: JSON block matches schema '{inferred}' but lacks <!-- gdpm:schema={inferred} --> tag"
                                )
                        elif tag != "none":
                            if tag not in EXPECTED_SCHEMA_TARGETS:
                                violations.append(
                                    f"{rel_path}:{fence_start}: unknown gdpm:schema tag '{tag}'"
                                )
                            else:
                                if schema_targets_seen is not None:
                                    schema_targets_seen.add(tag)
                                if gdpm_bin is not None and gdpm_bin.is_file():
                                    violations.extend(
                                        validate_json_block_with_gdpm(rel_path, fence_start, tag, payload, gdpm_bin)
                                    )
                else:
                    pending_schema_tag = None
            continue

        if in_fence:
            fence_lines.append(body)
            continue

        tag_match = SCHEMA_TAG_PATTERN.search(body)
        if tag_match:
            pending_schema_tag = tag_match.group(1)

        if check_stale_text:
            for phrase in STALE_PHRASES:
                if phrase in body:
                    violations.append(f"{rel_path}:{index}: stale pre-implementation text '{phrase}'")

        if not body.strip():
            table_cols = None
            continue

        heading_match = HEADING_PATTERN.match(body)
        if heading_match:
            level = len(heading_match.group(1))
            title = heading_match.group(2).strip()
            if level == 1:
                h1_count += 1
            if prev_heading_level and level > prev_heading_level + 1:
                violations.append(
                    f"{rel_path}:{index}: skipped heading level H{prev_heading_level} -> H{level} ('{title}')"
                )
            prev_heading_level = level
            while heading_stack and heading_stack[-1][0] >= level:
                heading_stack.pop()
            parent_key = tuple(heading_stack)
            norm_title = title.lower()
            seen = siblings_seen.setdefault(parent_key, set())
            if norm_title in seen:
                violations.append(f"{rel_path}:{index}: duplicate sibling heading '{title}'")
            seen.add(norm_title)
            heading_stack.append((level, norm_title))
            table_cols = None
            continue

        stripped_body = body.strip()
        if stripped_body.startswith("|") and stripped_body.endswith("|"):
            cols = len(re.findall(r"(?<!\\)\|", stripped_body)) - 1
            if table_cols is None:
                table_cols = cols
            elif cols != table_cols:
                violations.append(
                    f"{rel_path}:{index}: malformed table row (expected {table_cols} columns, got {cols})"
                )
        else:
            table_cols = None

        if BULLET_ASTERISK_PATTERN.match(raw_line):
            violations.append(f"{rel_path}:{index}: unordered list uses '*' instead of '-'")

        url_scan_text = strip_inline_code_and_links(body)
        bare_url_match = BARE_URL_PATTERN.search(url_scan_text)
        if bare_url_match:
            violations.append(f"{rel_path}:{index}: bare URL '{bare_url_match.group(0)}'")

        link_scan_text = re.sub(r"`[^`]*`", "", body)
        for pattern in (INLINE_LINK_PATTERN, IMAGE_LINK_PATTERN):
            for match in pattern.finditer(link_scan_text):
                raw_target = _split_markdown_link_target(match.group(2))
                if not raw_target or raw_target.startswith(("http://", "https://", "mailto:", "file://")):
                    continue
                path_part, _, fragment = raw_target.partition("#")
                path_part = path_part.partition("?")[0]
                if not path_part:
                    target_path = file_path.resolve()
                else:
                    target_path = (file_path.parent / urllib.parse.unquote(path_part)).resolve()
                    if not target_path.exists():
                        violations.append(f"{rel_path}:{index}: broken link target '{raw_target}'")
                        continue
                if fragment and target_path.is_file() and target_path.suffix == ".md":
                    if target_path not in slug_cache:
                        slug_cache[target_path] = extract_heading_slugs(
                            target_path.read_text(encoding="utf-8")
                        )
                    decoded_frag = urllib.parse.unquote(fragment)
                    if decoded_frag not in slug_cache[target_path]:
                        try:
                            target_rel = target_path.relative_to(repo_root).as_posix()
                        except ValueError:
                            target_rel = str(target_path)
                        violations.append(
                            f"{rel_path}:{index}: broken anchor '#{decoded_frag}' in {target_rel}"
                        )

    if in_fence:
        violations.append(f"{rel_path}:{fence_start}: unclosed fenced code block")

    if rel_path not in H1_OPTIONAL_FILES and h1_count != 1:
        violations.append(f"{rel_path}: expected exactly 1 H1 heading, found {h1_count}")

    return violations


def collect_local_links(file_path: Path, repo_root: Path) -> set[Path]:
    links: set[Path] = set()
    if not file_path.is_file():
        return links
    text = file_path.read_text(encoding="utf-8")
    in_fence = False
    fence_char = ""
    fence_len = 0
    for line in text.splitlines():
        fence_match = re.match(r"^\s*(`{3,}|~{3,})(.*)$", line)
        if fence_match:
            marker = fence_match.group(1)
            info = fence_match.group(2).strip()
            if not in_fence:
                in_fence = True
                fence_char = marker[0]
                fence_len = len(marker)
            elif marker[0] == fence_char and len(marker) >= fence_len and not info:
                in_fence = False
            continue
        if in_fence:
            continue
        clean = re.sub(r"`[^`]*`", "", line)
        for match in INLINE_LINK_PATTERN.finditer(clean):
            raw_target = _split_markdown_link_target(match.group(2))
            if not raw_target or raw_target.startswith(("http://", "https://", "mailto:", "file://", "#")):
                continue
            path_part = raw_target.partition("#")[0].partition("?")[0]
            if not path_part:
                continue
            resolved = (file_path.parent / urllib.parse.unquote(path_part)).resolve()
            if resolved.exists():
                links.add(resolved)
    return links


def check_navigation_graph(repo_root: Path) -> list[str]:
    violations: list[str] = []
    docs_dir = repo_root / "docs"
    if not docs_dir.is_dir():
        return ["missing docs/ directory"]

    readme_path = (repo_root / "README.md").resolve()
    hub_path = (docs_dir / "README.md").resolve()
    if not hub_path.is_file():
        return ["missing docs/README.md hub"]

    readme_links = collect_local_links(readme_path, repo_root)
    hub_links = collect_local_links(hub_path, repo_root)

    if hub_path not in readme_links:
        violations.append("README.md: missing link to docs/README.md")

    for doc_path in sorted(docs_dir.glob("*.md")):
        resolved_doc = doc_path.resolve()
        if resolved_doc == hub_path:
            continue
        if resolved_doc not in hub_links:
            violations.append(f"docs/README.md: orphan spec not linked: {doc_path.name}")
        if resolved_doc not in readme_links:
            violations.append(f"README.md: spec not linked: docs/{doc_path.name}")
        doc_links = collect_local_links(resolved_doc, repo_root)
        if readme_path not in doc_links:
            violations.append(f"docs/{doc_path.name}: missing back-link to ../README.md")
        if hub_path not in doc_links:
            violations.append(f"docs/{doc_path.name}: missing back-link to ./README.md")

    adr_dir = docs_dir / "adr"
    if adr_dir.is_dir():
        for adr_path in sorted(adr_dir.glob("[0-9]*.md")):
            if adr_path.resolve() not in hub_links:
                violations.append(f"docs/README.md: orphan ADR not linked: adr/{adr_path.name}")

    zh_docs_dir = docs_dir / "zh-CN"
    zh_hub_path = (zh_docs_dir / "README.md").resolve()
    zh_readme_path = (repo_root / "README.zh-CN.md").resolve()
    if zh_hub_path.is_file():
        zh_readme_links = collect_local_links(zh_readme_path, repo_root)
        zh_hub_links = collect_local_links(zh_hub_path, repo_root)
        if zh_hub_path not in zh_readme_links:
            violations.append("README.zh-CN.md: missing link to docs/zh-CN/README.md")
        for doc_path in sorted(zh_docs_dir.glob("*.md")):
            resolved_doc = doc_path.resolve()
            if resolved_doc == zh_hub_path or doc_path.name in sync_i18n_docs.ROOT_GOVERNANCE_DOCS:
                continue
            if resolved_doc not in zh_hub_links:
                violations.append(f"docs/zh-CN/README.md: orphan spec not linked: {doc_path.name}")
            if resolved_doc not in zh_readme_links:
                violations.append(f"README.zh-CN.md: spec not linked: docs/zh-CN/{doc_path.name}")
            doc_links = collect_local_links(resolved_doc, repo_root)
            if zh_readme_path not in doc_links:
                violations.append(f"docs/zh-CN/{doc_path.name}: missing back-link to ../../README.zh-CN.md")
            if zh_hub_path not in doc_links:
                violations.append(f"docs/zh-CN/{doc_path.name}: missing back-link to ./README.md")
        zh_adr_dir = zh_docs_dir / "adr"
        if zh_adr_dir.is_dir():
            for adr_path in sorted(zh_adr_dir.glob("[0-9]*.md")):
                if adr_path.resolve() not in zh_hub_links:
                    violations.append(f"docs/zh-CN/README.md: orphan ADR not linked: adr/{adr_path.name}")

    return violations


def check_ssot_drift(repo_root: Path) -> list[str]:
    violations: list[str] = []
    required_files = (
        "core_cpp/src/agent_support.hpp",
        "core_cpp/src/engine.cpp",
        "core_cpp/targets/cli_native/main.cpp",
        "docs/module-contracts.md",
        "docs/json-schema.md",
        "docs/agent-integration.md",
        "docs/cli-and-ci.md",
        "docs/reference-matrix.md",
        "skills/gdpm/references/error-remediation.md",
        "skills/gdpm/references/cli-json-schema.md",
    )
    missing_required = [rel for rel in required_files if not (repo_root / rel).is_file()]
    if missing_required:
        return [f"SSOT drift check missing required file: {rel}" for rel in missing_required]

    error_catalog = generate_docs.parse_error_catalog(repo_root)
    module_contracts_text = (repo_root / "docs/module-contracts.md").read_text(encoding="utf-8")
    remediation_text = (repo_root / "skills/gdpm/references/error-remediation.md").read_text(encoding="utf-8")
    ref_matrix_text = (repo_root / "docs/reference-matrix.md").read_text(encoding="utf-8")
    for entry in error_catalog:
        code = str(entry["code"])
        exit_code = int(entry["exit_code"])
        if f"`{code}`" not in module_contracts_text:
            violations.append(f"docs/module-contracts.md: missing ERR code {code}")
        if f"`{code}`" not in remediation_text:
            violations.append(f"skills/gdpm/references/error-remediation.md: missing ERR code {code}")
        if f"`{code}` | `{exit_code}`" not in ref_matrix_text:
            violations.append(f"docs/reference-matrix.md: missing or mismatched exit code for {code}")

    schema_doc_text = (repo_root / "docs/json-schema.md").read_text(encoding="utf-8")
    for schema in generate_docs.parse_schemas(repo_root):
        filename = str(schema["filename"])
        if filename not in schema_doc_text:
            violations.append(f"docs/json-schema.md: missing schema filename {filename}")
        if filename not in ref_matrix_text:
            violations.append(f"docs/reference-matrix.md: missing schema filename {filename}")

    mcp_surface = generate_docs.parse_mcp_surface(repo_root)
    agent_doc_text = (repo_root / "docs/agent-integration.md").read_text(encoding="utf-8")
    skill_mcp_text = (repo_root / "skills/gdpm/references/cli-json-schema.md").read_text(encoding="utf-8")
    for tool_name in mcp_surface["tools"]:
        if tool_name not in agent_doc_text:
            violations.append(f"docs/agent-integration.md: missing MCP tool {tool_name}")
        if tool_name not in skill_mcp_text:
            violations.append(f"skills/gdpm/references/cli-json-schema.md: missing MCP tool {tool_name}")
        if tool_name not in ref_matrix_text:
            violations.append(f"docs/reference-matrix.md: missing MCP tool {tool_name}")
    for resource_uri in mcp_surface["resources"]:
        if resource_uri not in agent_doc_text:
            violations.append(f"docs/agent-integration.md: missing MCP resource {resource_uri}")
        if resource_uri not in skill_mcp_text:
            violations.append(f"skills/gdpm/references/cli-json-schema.md: missing MCP resource {resource_uri}")
        if resource_uri not in ref_matrix_text:
            violations.append(f"docs/reference-matrix.md: missing MCP resource {resource_uri}")
    for prompt_name in mcp_surface["prompts"]:
        if prompt_name not in skill_mcp_text:
            violations.append(f"skills/gdpm/references/cli-json-schema.md: missing MCP prompt {prompt_name}")
        if prompt_name not in ref_matrix_text:
            violations.append(f"docs/reference-matrix.md: missing MCP prompt {prompt_name}")

    cli_doc_text = (repo_root / "docs/cli-and-ci.md").read_text(encoding="utf-8")
    for command in generate_docs.parse_cli_commands(repo_root):
        primary = command["primary"]
        if primary not in cli_doc_text:
            violations.append(f"docs/cli-and-ci.md: missing CLI command '{primary}'")
        if f"`{primary}`" not in ref_matrix_text:
            violations.append(f"docs/reference-matrix.md: missing CLI command '{primary}'")

    total_tests = sum(int(suite["count"]) for suite in generate_docs.extract_test_suites(repo_root))
    full_range_targets = (
        "AGENTS.md",
        "README.md",
        "README.zh-CN.md",
        "CONTRIBUTING.md",
        ".github/PULL_REQUEST_TEMPLATE.md",
        ".claude/commands/verify.md",
        ".gemini/commands/verify.toml",
        ".pi/prompts/verify.md",
        "docs/README.md",
        "docs/adr/0001-single-core-eleven-entrypoints.md",
        "docs/manifests-and-resolution.md",
        "docs/module-contracts.md",
        "docs/registries.md",
        "docs/security-and-roadmap.md",
        "docs/testing-and-verification.md",
        "docs/zh-CN/AGENTS.md",
        "docs/zh-CN/README.md",
        "docs/zh-CN/CONTRIBUTING.md",
        "docs/zh-CN/adr/0001-single-core-eleven-entrypoints.md",
        "docs/zh-CN/manifests-and-resolution.md",
        "docs/zh-CN/module-contracts.md",
        "docs/zh-CN/registries.md",
        "docs/zh-CN/security-and-roadmap.md",
        "docs/zh-CN/testing-and-verification.md",
    )
    range_pattern = re.compile(r"\bT1[–-]T(\d+)\b")
    for rel in full_range_targets:
        target_path = repo_root / rel
        if not target_path.is_file():
            continue
        target_text = target_path.read_text(encoding="utf-8")
        for match in range_pattern.finditer(target_text):
            if int(match.group(1)) != total_tests:
                violations.append(
                    f"{rel}: stale verification range '{match.group(0)}' (expected T1-T{total_tests})"
                )

    if (repo_root / "docs" / "zh-CN").is_dir():
        violations.extend(sync_i18n_docs.audit_repository(repo_root))

    for hub_rel in ("docs/README.md", "docs/zh-CN/README.md"):
        hub_file = repo_root / hub_rel
        if not hub_file.is_file():
            continue
        hub_text = hub_file.read_text(encoding="utf-8")
        adr_block = re.search(
            r"<!-- BEGIN:GDPM_GENERATED:ADR_INDEX -->(.*?)<!-- END:GDPM_GENERATED:ADR_INDEX -->",
            hub_text,
            re.DOTALL,
        )
        if adr_block and "| Unknown |" in adr_block.group(1):
            violations.append(f"{hub_rel}: ADR_INDEX contains '| Unknown |' status")
        if hub_rel == "docs/zh-CN/README.md":
            cat_block = re.search(
                r"<!-- BEGIN:GDPM_GENERATED:DOC_CATALOG -->(.*?)<!-- END:GDPM_GENERATED:DOC_CATALOG -->",
                hub_text,
                re.DOTALL,
            )
            if cat_block:
                for gov_doc in sync_i18n_docs.ROOT_GOVERNANCE_DOCS:
                    if gov_doc in cat_block.group(1):
                        violations.append(f"{hub_rel}: DOC_CATALOG leaked root governance doc '{gov_doc}'")

    llms_zh_file = repo_root / "llms-zh.txt"
    if llms_zh_file.is_file():
        llms_zh_text = llms_zh_file.read_text(encoding="utf-8")
        spec_section = re.search(r"(?m)^## (?:技术规范|核心规格书)\s*$(.*?)(?=^## |\Z)", llms_zh_text, re.DOTALL)
        if spec_section:
            for gov_doc in sync_i18n_docs.ROOT_GOVERNANCE_DOCS:
                if gov_doc in spec_section.group(1):
                    violations.append(f"llms-zh.txt: specification section leaked root governance doc '{gov_doc}'")

    violations.extend(generate_docs.check_up_to_date(repo_root))
    return violations


def run_mermaid_cli_check(repo_root: Path, md_files: list[Path]) -> list[str]:
    mermaid_bin = shutil.which("mermaid-lint")
    if not mermaid_bin:
        return []
    mermaid_fence = re.compile(r"^\s*(?:`{3,}|~{3,})mermaid\b", re.IGNORECASE | re.MULTILINE)
    targets: list[str] = []
    for path in md_files:
        if mermaid_fence.search(path.read_text(encoding="utf-8")):
            targets.append(str(path.relative_to(repo_root)))
    if not targets:
        return []
    try:
        proc = subprocess.run([mermaid_bin, *targets], cwd=repo_root, capture_output=True, text=True, timeout=30)
    except (subprocess.TimeoutExpired, OSError) as error:
        return [f"mermaid-lint execution failed: {error}"]
    if proc.returncode != 0:
        output = (proc.stdout + "\n" + proc.stderr).strip()
        return [f"mermaid-lint failed:\n{output}"]
    return []


def audit_repository(
    repo_root: Path,
    gdpm_bin: Path | None = None,
    run_mermaid_cli: bool = True,
) -> list[str]:
    violations: list[str] = []
    repo_root = repo_root.resolve()
    md_files = collect_markdown_files(repo_root)
    slug_cache: dict[Path, set[str]] = {}
    schema_targets_seen: set[str] = set()

    for md_path in md_files:
        rel_path = md_path.relative_to(repo_root).as_posix()
        check_stale = rel_path == "README.md" or rel_path.startswith("docs/")
        violations.extend(
            audit_markdown_file(
                md_path,
                repo_root,
                slug_cache,
                gdpm_bin=gdpm_bin,
                schema_targets_seen=schema_targets_seen,
                check_stale_text=check_stale,
            )
        )

    for llms_name in ("llms.txt", "llms-zh.txt"):
        llms_path = repo_root / llms_name
        if not llms_path.is_file():
            if llms_name == "llms.txt" or (repo_root / "docs" / "zh-CN").is_dir():
                violations.append(f"missing {llms_name} at repository root")
            continue
        llms_text = llms_path.read_text(encoding="utf-8")
        for index, line in enumerate(llms_text.splitlines(), 1):
            clean = re.sub(r"`[^`]*`", "", line)
            for match in INLINE_LINK_PATTERN.finditer(clean):
                raw_target = _split_markdown_link_target(match.group(2))
                if not raw_target or raw_target.startswith(("http://", "https://", "mailto:")):
                    continue
                path_part, _, fragment = raw_target.partition("#")
                path_part = urllib.parse.unquote(path_part.partition("?")[0])
                decoded_frag = urllib.parse.unquote(fragment)
                target_path = (llms_path.parent / path_part).resolve()
                if not target_path.exists():
                    violations.append(f"{llms_name}:{index}: broken link target '{raw_target}'")
                elif decoded_frag and target_path.is_file() and target_path.suffix == ".md":
                    if target_path not in slug_cache:
                        slug_cache[target_path] = extract_heading_slugs(
                            target_path.read_text(encoding="utf-8")
                        )
                    if decoded_frag not in slug_cache[target_path]:
                        violations.append(f"{llms_name}:{index}: broken anchor '#{decoded_frag}' in {path_part}")

    missing_schema_examples = [
        target for target in EXPECTED_SCHEMA_TARGETS if target not in schema_targets_seen
    ]
    if missing_schema_examples:
        violations.append(
            f"missing tagged JSON doc examples for schemas: {', '.join(missing_schema_examples)}"
        )

    violations.extend(check_navigation_graph(repo_root))
    violations.extend(check_ssot_drift(repo_root))
    if run_mermaid_cli:
        violations.extend(run_mermaid_cli_check(repo_root, md_files))
    return violations


def parse_arguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Audit Markdown documentation engineering for gdpm.")
    parser.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[1], help="Repository root.")
    parser.add_argument("--gdpm-bin", type=Path, default=None, help="Optional gdpm binary for live schema validation.")
    parser.add_argument("--skip-mermaid-cli", action="store_true", help="Skip external mermaid-lint execution.")
    return parser.parse_args()


def main() -> int:
    _audit_common.configure_utf8_stdio()
    arguments = parse_arguments()
    repo_root = arguments.repo.resolve()
    gdpm_bin = arguments.gdpm_bin.resolve() if arguments.gdpm_bin else None
    if gdpm_bin is None:
        candidate = repo_root / "build" / ("gdpm.exe" if os.name == "nt" else "gdpm")
        if candidate.is_file():
            gdpm_bin = candidate
    violations = audit_repository(
        repo_root,
        gdpm_bin=gdpm_bin,
        run_mermaid_cli=not arguments.skip_mermaid_cli,
    )
    if violations:
        for violation in violations:
            print(f"[docs-audit] ERROR: {violation}", file=sys.stderr)
        return 1
    schema_mode = f"live schema ({gdpm_bin.name})" if gdpm_bin and gdpm_bin.is_file() else "syntax + tags"
    print(f"[PASS] Documentation engineering audit passed for {repo_root} [{schema_mode}]")
    return 0


if __name__ == "__main__":
    sys.exit(main())
