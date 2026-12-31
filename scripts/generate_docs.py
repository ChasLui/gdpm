#!/usr/bin/env python3
import argparse
import json
import re
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))
import _audit_common  # noqa: E402
import sync_i18n_docs  # noqa: E402

BEGIN_MARKER_TEMPLATE = "<!-- BEGIN:GDPM_GENERATED:{name} -->"
END_MARKER_TEMPLATE = "<!-- END:GDPM_GENERATED:{name} -->"


def parse_error_catalog(repo_root: Path) -> list[dict[str, object]]:
    header_text = (repo_root / "core_cpp" / "src" / "agent_support.hpp").read_text(encoding="utf-8")
    catalog_match = re.search(
        r"kCatalog\s*=\s*\{\{(.*?)\}\};",
        header_text,
        re.DOTALL,
    )
    if not catalog_match:
        raise RuntimeError("Could not locate canonical_error_catalog() kCatalog in agent_support.hpp")
    entry_pattern = re.compile(
        r'\{"(ERR_[A-Z0-9_]+)",\s*(\d+),\s*"((?:\\.|[^"\\])+)",\s*"((?:\\.|[^"\\])+)",\s*"((?:\\.|[^"\\])*)",\s*(true|false)\}'
    )
    entries: list[dict[str, object]] = []
    for match in entry_pattern.finditer(catalog_match.group(1)):
        entries.append(
            {
                "code": match.group(1),
                "exit_code": int(match.group(2)),
                "action": match.group(3).replace('\\"', '"'),
                "description": match.group(4).replace('\\"', '"'),
                "command": match.group(5).replace('\\"', '"'),
                "safe_auto": match.group(6) == "true",
            }
        )
    return entries


def parse_c_abi_exports(repo_root: Path) -> list[dict[str, str]]:
    header_text = (repo_root / "core_cpp" / "include" / "gdpm_c_api.h").read_text(encoding="utf-8")
    export_pattern = re.compile(r"GDPM_API\s+([\w\s\*]+?)\s+(gdpm_\w+)\s*\(([^)]*)\);")
    exports: list[dict[str, str]] = []
    for match in export_pattern.finditer(header_text):
        return_type = " ".join(match.group(1).split())
        function_name = match.group(2).strip()
        parameters = " ".join(match.group(3).split())
        exports.append(
            {
                "name": function_name,
                "signature": f"{return_type} {function_name}({parameters})",
            }
        )
    return exports


def parse_mcp_surface(repo_root: Path) -> dict[str, list[str]]:
    engine_text = (repo_root / "core_cpp" / "src" / "engine.cpp").read_text(encoding="utf-8")
    tools = list(dict.fromkeys(re.findall(r'add_tool\("([^"]+)"', engine_text)))
    resources = list(dict.fromkeys(re.findall(r'"(gdpm://[^"]+)"', engine_text)))
    prompts = list(dict.fromkeys(re.findall(r'add_prompt\("([^"]+)"', engine_text)))
    return {
        "tools": tools,
        "resources": resources,
        "prompts": prompts,
    }


def parse_cli_commands(repo_root: Path) -> list[dict[str, str]]:
    main_text = (repo_root / "core_cpp" / "targets" / "cli_native" / "main.cpp").read_text(encoding="utf-8")
    help_match = re.search(r"Commands:\\n\"(.*?)Agent & Automation Options:", main_text, re.DOTALL)
    if not help_match:
        raise RuntimeError("Could not locate Commands section in core_cpp/targets/cli_native/main.cpp")
    commands: list[dict[str, str]] = []
    line_pattern = re.compile(r'<<\s*"\s{2}([^"]+)\\n"')
    for match in line_pattern.finditer(help_match.group(1)):
        raw_entry = match.group(1).replace("\\n", " ").strip()
        parts = re.split(r"\s{2,}", raw_entry, maxsplit=1)
        if len(parts) == 2:
            usage = parts[0].strip()
            summary = parts[1].strip()
            primary = usage.split()[0].rstrip(",")
            commands.append({"primary": primary, "usage": usage, "summary": summary})
    if not commands:
        raise RuntimeError("Parsed 0 CLI commands from core_cpp/targets/cli_native/main.cpp")
    return commands


def parse_schemas(repo_root: Path) -> list[dict[str, object]]:
    schemas_dir = repo_root / "schemas" / "v1"
    items: list[dict[str, object]] = []
    for schema_path in sorted(schemas_dir.glob("*.schema.json")):
        data = json.loads(schema_path.read_text(encoding="utf-8"))
        items.append(
            {
                "filename": schema_path.name,
                "target": schema_path.name.removesuffix(".schema.json"),
                "id": data.get("$id", ""),
                "title": data.get("title", ""),
                "required": data.get("required", []),
                "additional_properties": data.get("additionalProperties", True),
            }
        )
    return items


def extract_doc_metadata(doc_path: Path) -> dict[str, object]:
    text = doc_path.read_text(encoding="utf-8")
    lines = text.splitlines()
    title = doc_path.stem
    for line in lines:
        if line.startswith("# "):
            title = line[2:].strip()
            break
    mermaid_count = len(re.findall(r"^\s*```mermaid\s*$", text, re.MULTILINE))
    schema_tags = [tag for tag in re.findall(r"<!--\s*gdpm:schema=([a-z0-9-]+)\s*-->", text) if tag != "none"]
    return {
        "filename": doc_path.name,
        "title": title,
        "mermaid_count": mermaid_count,
        "schema_json_count": len(schema_tags),
    }


def extract_test_suites(repo_root: Path) -> list[dict[str, object]]:
    tests_dir = repo_root / "tests"
    suites: list[dict[str, object]] = []
    for test_path in sorted(tests_dir.glob("*.py")):
        if test_path.name.startswith("_"):
            continue
        text = test_path.read_text(encoding="utf-8")
        case_ids = sorted(
            {int(num) for num in re.findall(r"\[PASS\]\s+T(\d+)", text)},
        )
        suites.append(
            {
                "filename": test_path.name,
                "count": len(case_ids),
                "range": f"T{case_ids[0]}–T{case_ids[-1]}" if case_ids else "-",
            }
        )
    return suites


def build_invariant_summary_block(repo_root: Path, locale: str = "en") -> str:
    error_catalog = parse_error_catalog(repo_root)
    c_exports = parse_c_abi_exports(repo_root)
    mcp_surface = parse_mcp_surface(repo_root)
    schemas = parse_schemas(repo_root)
    cli_commands = parse_cli_commands(repo_root)
    test_suites = extract_test_suites(repo_root)
    total_tests = sum(int(item["count"]) for item in test_suites)
    if locale == "zh-CN":
        return "\n".join(
            [
                "| 不变量 | 权威来源 | 数量 |",
                "| --- | --- | :---: |",
                f"| Draft 2020-12 JSON Schema | `schemas/v1/*.schema.json` | `{len(schemas)}` |",
                f"| C ABI 导出函数 | `core_cpp/include/gdpm_c_api.h` | `{len(c_exports)}` |",
                f"| 规范 `ERR_*` 错误码 | `core_cpp/src/agent_support.hpp` | `{len(error_catalog)}` |",
                f"| MCP 工具 | `core_cpp/src/engine.cpp` | `{len(mcp_surface['tools'])}` |",
                f"| MCP 资源 | `core_cpp/src/engine.cpp` | `{len(mcp_surface['resources'])}` |",
                f"| MCP 提示词 | `core_cpp/src/engine.cpp` | `{len(mcp_surface['prompts'])}` |",
                f"| CLI 命令 | `core_cpp/targets/cli_native/main.cpp` | `{len(cli_commands)}` |",
                f"| 验证用例（`T1–T{total_tests}`） | `tests/*.py` | `{total_tests}` |",
            ]
        )
    return "\n".join(
        [
            "| Invariant | Source of Truth | Count |",
            "| --- | --- | :---: |",
            f"| Draft 2020-12 JSON Schemas | `schemas/v1/*.schema.json` | `{len(schemas)}` |",
            f"| C ABI Exports | `core_cpp/include/gdpm_c_api.h` | `{len(c_exports)}` |",
            f"| Canonical `ERR_*` Codes | `core_cpp/src/agent_support.hpp` | `{len(error_catalog)}` |",
            f"| MCP Tools | `core_cpp/src/engine.cpp` | `{len(mcp_surface['tools'])}` |",
            f"| MCP Resources | `core_cpp/src/engine.cpp` | `{len(mcp_surface['resources'])}` |",
            f"| MCP Prompts | `core_cpp/src/engine.cpp` | `{len(mcp_surface['prompts'])}` |",
            f"| CLI Commands | `core_cpp/targets/cli_native/main.cpp` | `{len(cli_commands)}` |",
            f"| Verification Cases (`T1–T{total_tests}`) | `tests/*.py` | `{total_tests}` |",
        ]
    )


def build_doc_catalog_block(repo_root: Path, locale: str = "en") -> str:
    docs_dir = repo_root / "docs" / "zh-CN" if locale == "zh-CN" else repo_root / "docs"
    if locale == "zh-CN":
        rows = [
            "| 文档 | 标题 | Mermaid 图 | 已标注 JSON 示例 |",
            "| --- | --- | :---: | :---: |",
        ]
    else:
        rows = [
            "| Document | Title | Mermaid Diagrams | Tagged JSON Examples |",
            "| --- | --- | :---: | :---: |",
        ]
    for doc_path in sorted(docs_dir.glob("*.md")):
        if doc_path.name in {"README.md", "reference-matrix.md"} or (
            locale == "zh-CN" and doc_path.name in sync_i18n_docs.ROOT_GOVERNANCE_DOCS
        ):
            continue
        meta = extract_doc_metadata(doc_path)
        title = str(meta["title"]).replace("|", "\\|")
        rows.append(
            f"| [{meta['filename']}](./{meta['filename']}) | {title} | `{meta['mermaid_count']}` | `{meta['schema_json_count']}` |"
        )
    ref_title = "SSOT 自动生成参考矩阵" if locale == "zh-CN" else "SSOT Auto-Generated Reference Matrix"
    rows.append(
        f"| [reference-matrix.md](./reference-matrix.md) | {ref_title} | `0` | `0` |"
    )
    return "\n".join(rows)


def build_adr_index_block(repo_root: Path, locale: str = "en") -> str:
    adr_dir = (repo_root / "docs" / "zh-CN" / "adr") if locale == "zh-CN" else (repo_root / "docs" / "adr")
    rows = [
        "| ADR | 标题 | 状态 |" if locale == "zh-CN" else "| ADR | Title | Status |",
        "| --- | --- | --- |",
    ]
    if adr_dir.is_dir():
        for adr_path in sorted(adr_dir.glob("*.md")):
            text = adr_path.read_text(encoding="utf-8")
            title = adr_path.stem
            status = "Unknown"
            for line in text.splitlines():
                if line.startswith("# "):
                    title = line[2:].strip()
                elif line.startswith(("- **Status**:", "- **Status**：", "- **状态**:", "- **状态**：")):
                    status = re.split(r"[:：]", line, maxsplit=1)[1].strip()
            escaped_title = title.replace("|", "\\|")
            escaped_status = status.replace("|", "\\|")
            rows.append(f"| [{adr_path.name}](./adr/{adr_path.name}) | {escaped_title} | {escaped_status} |")
    return "\n".join(rows)


def replace_marker_block(document_text: str, marker_name: str, replacement_body: str) -> str:
    begin_marker = BEGIN_MARKER_TEMPLATE.format(name=marker_name)
    end_marker = END_MARKER_TEMPLATE.format(name=marker_name)
    pattern = re.compile(
        re.escape(begin_marker) + r".*?" + re.escape(end_marker),
        re.DOTALL,
    )
    if not pattern.search(document_text):
        raise RuntimeError(f"Missing marker pair {begin_marker} / {end_marker}")
    replacement = f"{begin_marker}\n{replacement_body}\n{end_marker}"
    return pattern.sub(lambda _match: replacement, document_text, count=1)


def render_reference_matrix(repo_root: Path, locale: str = "en") -> str:
    error_catalog = parse_error_catalog(repo_root)
    c_exports = parse_c_abi_exports(repo_root)
    mcp_surface = parse_mcp_surface(repo_root)
    cli_commands = parse_cli_commands(repo_root)
    schemas = parse_schemas(repo_root)
    test_suites = extract_test_suites(repo_root)
    is_zh = locale == "zh-CN"

    if is_zh:
        lines: list[str] = [
            "# SSOT 自动生成参考矩阵",
            "",
            "<!-- Generated by scripts/generate_docs.py --write; do not edit manually. -->",
            "",
            "> 返回 [项目总览](../../README.zh-CN.md) · [文档中心](./README.md) · [English](../reference-matrix.md)。本矩阵由 `scripts/generate_docs.py` 从源码确定性提取，并在 CI 中校验防漂移。",
            "",
            "## 1. JSON Schema 契约（`schemas/v1/`）",
            "",
            "| 文件名 | Schema `$id` | `additionalProperties` | 必填字段 |",
            "| --- | --- | :---: | --- |",
        ]
    else:
        lines = [
            "# SSOT Auto-Generated Reference Matrix",
            "",
            "<!-- Generated by scripts/generate_docs.py --write; do not edit manually. -->",
            "",
            "> Return to [Repository Overview](../README.md) · [Documentation Hub](./README.md) · [简体中文](./zh-CN/reference-matrix.md). This matrix is deterministically extracted from repository source files by `scripts/generate_docs.py` and verified against drift in CI.",
            "",
            "## 1. JSON Schemas (`schemas/v1/`)",
            "",
            "| Filename | Schema `$id` | `additionalProperties` | Required Fields |",
            "| --- | --- | :---: | --- |",
        ]
    for schema in schemas:
        req_str = ", ".join(f"`{field}`" for field in schema["required"])
        lines.append(
            f"| `{schema['filename']}` | `{schema['id']}` | `{str(schema['additional_properties']).lower()}` | {req_str} |"
        )

    lines.extend(
        [
            "",
            "## 2. C ABI 导出函数（`core_cpp/include/gdpm_c_api.h`）"
            if is_zh
            else "## 2. C ABI Exports (`core_cpp/include/gdpm_c_api.h`)",
            "",
            "| 函数名 | 签名 |" if is_zh else "| Function | Signature |",
            "| --- | --- |",
        ]
    )
    for export in c_exports:
        lines.append(f"| `{export['name']}` | `{export['signature']}` |")

    lines.extend(
        [
            "",
            "## 3. 规范错误码（`core_cpp/src/agent_support.hpp`）"
            if is_zh
            else "## 3. Canonical Error Codes (`core_cpp/src/agent_support.hpp`)",
            "",
            "| 错误码 | 退出码 | 动作 | `safe_auto` | 推荐命令 |"
            if is_zh
            else "| Code | Exit | Action | `safe_auto` | Recommended Command |",
            "| --- | :---: | --- | :---: | --- |",
        ]
    )
    for entry in error_catalog:
        cmd_value = f"`{entry['command']}`" if entry["command"] else "-"
        lines.append(
            f"| `{entry['code']}` | `{entry['exit_code']}` | `{entry['action']}` | `{str(entry['safe_auto']).lower()}` | {cmd_value} |"
        )

    lines.extend(
        [
            "",
            "## 4. 内置 MCP 服务端接口（`core_cpp/src/engine.cpp`）"
            if is_zh
            else "## 4. Built-in MCP Server Surface (`core_cpp/src/engine.cpp`)",
            "",
            "### 4.1 工具" if is_zh else "### 4.1 Tools",
            "",
        ]
    )
    for tool_name in mcp_surface["tools"]:
        lines.append(f"- `{tool_name}`")

    lines.extend(["", "### 4.2 资源" if is_zh else "### 4.2 Resources", ""])
    for resource_uri in mcp_surface["resources"]:
        lines.append(f"- `{resource_uri}`")

    lines.extend(["", "### 4.3 提示词" if is_zh else "### 4.3 Prompts", ""])
    for prompt_name in mcp_surface["prompts"]:
        lines.append(f"- `{prompt_name}`")

    lines.extend(
        [
            "",
            "## 5. 原生 CLI 命令（`core_cpp/targets/cli_native/main.cpp`）"
            if is_zh
            else "## 5. Native CLI Commands (`core_cpp/targets/cli_native/main.cpp`)",
            "",
            "| 命令 | 用法 | 说明 |" if is_zh else "| Command | Usage | Summary |",
            "| --- | --- | --- |",
        ]
    )
    for cmd in cli_commands:
        escaped_usage = cmd["usage"].replace("|", "\\|")
        escaped_summary = cmd["summary"].replace("|", "\\|")
        lines.append(f"| `{cmd['primary']}` | `{escaped_usage}` | {escaped_summary} |")

    lines.extend(
        [
            "",
            "## 6. 自动化测试套件（`tests/`）" if is_zh else "## 6. Verification Test Suites (`tests/`)",
            "",
            "| 测试文件 | 用例数 | 范围 |" if is_zh else "| Suite File | Case Count | Range |",
            "| --- | :---: | :---: |",
        ]
    )
    for suite in test_suites:
        lines.append(f"| `{suite['filename']}` | `{suite['count']}` | `{suite['range']}` |")

    scripts_dir = str(Path(__file__).resolve().parent)
    if scripts_dir not in sys.path:
        sys.path.insert(0, scripts_dir)
    import doctor_agents  # noqa: E402

    harness_meta = {
        "agy": ("Antigravity (`agy`)", "`--read-only`", "`scripts/agent_guard_hook.py --harness agy`"),
        "claude": ("Claude Code (`claude`)", "`--read-only`", "`permissions` + `scripts/agent_guard_hook.py --harness claude`"),
        "codex": ("OpenAI Codex (`codex`)", "`--read-only`", "`sandbox_mode = \"workspace-write\"`, `network_access = false`, `PreToolUse` hook"),
        "gemini": ("Gemini CLI (`gemini`)", "`--read-only`", "`trust: false` MCP + `BeforeTool` hook + scoped subagents"),
        "omp": ("Oh My Pi (`omp`)", "`--read-only`", "`task.isolation.enabled: true` + `bash.patterns` deny + `tool_call` extension"),
        "pi": ("Pi (`pi`)", "`--read-only`", "`codemode` + `tool_call` guard extension + project-trust safe settings"),
        "dsh": ("DeepSeek Harness (`dsh`)", "`--read-only`", "Cordis patch overlays + `read-only` permission preset (audit overlay)"),
        "devcontainer": ("Dev Container", "-", "Non-root `vscode` + `GDPM_NON_INTERACTIVE=1`"),
    }
    harness_meta_zh = {
        "agy": ("Antigravity (`agy`)", "`--read-only`", "`scripts/agent_guard_hook.py --harness agy`"),
        "claude": ("Claude Code (`claude`)", "`--read-only`", "`permissions` + `scripts/agent_guard_hook.py --harness claude`"),
        "codex": ("OpenAI Codex (`codex`)", "`--read-only`", "`sandbox_mode = \"workspace-write\"`、`network_access = false` 与 `PreToolUse` 钩子"),
        "gemini": ("Gemini CLI (`gemini`)", "`--read-only`", "`trust: false` MCP、`BeforeTool` 钩子与受限子代理"),
        "omp": ("Oh My Pi (`omp`)", "`--read-only`", "`task.isolation.enabled: true`、`bash.patterns` 拒绝列表与 `tool_call` 扩展"),
        "pi": ("Pi (`pi`)", "`--read-only`", "`codemode`、`tool_call` 守卫扩展与安全项目信任设置"),
        "dsh": ("DeepSeek Harness (`dsh`)", "`--read-only`", "Cordis 配置覆盖与只读权限预设（审计覆盖）"),
        "devcontainer": ("Dev Container", "-", "非 root 用户 `vscode` 与 `GDPM_NON_INTERACTIVE=1`"),
    }
    lines.extend(
        [
            "",
            "## 7. 多 Agent 环境与 Harness 矩阵"
            if is_zh
            else "## 7. Multi-Agent Harness & Environment Matrix",
            "",
            "| Harness | 配置路径 | MCP 默认模式 | 安全 / 沙箱层 |"
            if is_zh
            else "| Harness | Config Paths | MCP Default | Safety / Sandbox Layer |",
            "| --- | --- | :---: | --- |",
        ]
    )
    active_meta = harness_meta_zh if is_zh else harness_meta
    for key, spec_files in doctor_agents.HARNESS_SPECS.items():
        label, mcp_mode, safety = active_meta.get(key, (key, "-", "-"))
        roots = []
        for rel in spec_files:
            top = rel.split("/", 1)[0]
            display = f"`{top}/`" if "/" in rel else f"`{rel}`"
            if display not in roots:
                roots.append(display)
        lines.append(f"| {label} | {', '.join(roots)} | {mcp_mode} | {safety} |")

    return "\n".join(lines) + "\n"


def render_llms_txt(repo_root: Path, locale: str = "en") -> str:
    is_zh = locale == "zh-CN"
    docs_dir = (repo_root / "docs" / "zh-CN") if is_zh else (repo_root / "docs")
    if is_zh:
        lines: list[str] = [
            "# gdpm",
            "",
            "> 面向 Godot 4.7.2 的零依赖 C++20 内核（含纯 GDScript 兜底）包管理器与临时 `gdx` 运行器，统一覆盖 11 个入口、7 份 Draft 2020-12 JSON Schema、23 个规范 `ERR_*` 错误码与内置 MCP 服务端。",
            "",
            "## 核心入口与守则",
            "",
            "- [README.zh-CN.md](./README.zh-CN.md): 项目总览、核心特性与快速上手",
            "- [AGENTS.md（中文）](./docs/zh-CN/AGENTS.md): 不可违背的架构不变量与验证命令",
            "- [GEMINI.md（中文）](./docs/zh-CN/GEMINI.md): Gemini CLI 工作区指令与不变量",
            "- [文档中心](./docs/zh-CN/README.md): 按角色阅读路径与不变量摘要",
            "- [SSOT 参考矩阵](./docs/zh-CN/reference-matrix.md): Schema、C ABI、错误码、MCP、CLI 与测试自动生成矩阵",
            "- [English LLM Index](./llms.txt): 英文原版文档索引",
            "",
            "## 技术规范",
            "",
        ]
        spec_prefix = "./docs/zh-CN/"
        adr_prefix = "./docs/zh-CN/adr/"
    else:
        lines = [
            "# gdpm",
            "",
            "> Zero-dependency C++20 core (plus Pure GDScript fallback) package manager and ephemeral `gdx` runner for Godot 4.7.2 with 11 entrypoints, 7 Draft 2020-12 JSON Schemas, 23 canonical `ERR_*` codes, and a built-in MCP server.",
            "",
            "## Core Entrypoints & Guardrails",
            "",
            "- [README.md](./README.md): Project overview, feature summary, and quick start",
            "- [AGENTS.md](./AGENTS.md): Non-negotiable architectural invariants and verification commands",
            "- [GEMINI.md](./GEMINI.md): Gemini CLI workspace instructions and invariants",
            "- [Documentation Hub](./docs/README.md): Role-based reading paths and invariant summary",
            "- [SSOT Reference Matrix](./docs/reference-matrix.md): Auto-generated tables for schemas, C ABI, error codes, MCP, CLI, and tests",
            "- [简体中文 LLM 索引](./llms-zh.txt): Simplified Chinese documentation mirror index",
            "",
            "## Technical Specifications",
            "",
        ]
        spec_prefix = "./docs/"
        adr_prefix = "./docs/adr/"

    for doc_path in sorted(docs_dir.glob("*.md")):
        if doc_path.name in {"README.md", "reference-matrix.md"} or (
            is_zh and doc_path.name in sync_i18n_docs.ROOT_GOVERNANCE_DOCS
        ):
            continue
        meta = extract_doc_metadata(doc_path)
        lines.append(f"- [{meta['title']}]({spec_prefix}{doc_path.name})")

    lines.extend(["", "## 架构决策记录（ADR）" if is_zh else "## Architecture Decision Records", ""])
    adr_dir = docs_dir / "adr"
    if adr_dir.is_dir():
        for adr_path in sorted(adr_dir.glob("*.md")):
            meta = extract_doc_metadata(adr_path)
            lines.append(f"- [{meta['title']}]({adr_prefix}{adr_path.name})")

    if is_zh:
        lines.extend(
            [
                "",
                "## Agent 技能与范例",
                "",
                "- [gdpm Agent 技能](./docs/zh-CN/skills/gdpm/SKILL.md): 渐进式工作流与安全规则",
                "- [CLI JSON Schema 与 MCP 参考](./docs/zh-CN/skills/gdpm/references/cli-json-schema.md): `--json` 响应信封、参数、MCP 工具、资源与提示词",
                "- [错误修复手册](./docs/zh-CN/skills/gdpm/references/error-remediation.md): 全部 23 个规范 `ERR_*` 错误码与修复建议",
                "- [Code Mode 范例](./docs/zh-CN/skills/gdpm/references/codemode-recipes.md): Python 与 Node.js SDK 编排示例",
                "",
                "## 治理与自动化",
                "",
                "- [CONTRIBUTING.md（中文）](./docs/zh-CN/CONTRIBUTING.md): 分支规范、Conventional Commits、钩子与验证",
                "- [SECURITY.md（中文）](./docs/zh-CN/SECURITY.md): 安全政策、覆盖范围与私密上报渠道",
                "- [CHANGELOG.md（中文）](./docs/zh-CN/CHANGELOG.md): 发布与里程碑历史",
                "",
            ]
        )
    else:
        lines.extend(
            [
                "",
                "## Agent Skill & Recipes",
                "",
                "- [gdpm Agent Skill](./skills/gdpm/SKILL.md): Progressive workflow and non-negotiable safety rules",
                "- [CLI JSON Schema & MCP Reference](./skills/gdpm/references/cli-json-schema.md): `--json` envelope, flags, MCP tools, resources, and prompts",
                "- [Error Remediation Playbook](./skills/gdpm/references/error-remediation.md): All 23 canonical `ERR_*` codes and remediation actions",
                "- [Code Mode Recipes](./skills/gdpm/references/codemode-recipes.md): Python and Node.js SDK orchestration recipes",
                "",
                "## Governance & Automation",
                "",
                "- [CONTRIBUTING.md](./CONTRIBUTING.md): Branching, Conventional Commits, hooks, and verification",
                "- [SECURITY.md](./SECURITY.md): Security policy, scope, and private reporting channel",
                "- [CHANGELOG.md](./CHANGELOG.md): Release and milestone history",
                "",
            ]
        )
    return "\n".join(lines)


def build_expected_outputs(repo_root: Path) -> dict[Path, str]:
    outputs: dict[Path, str] = {}
    outputs[repo_root / "docs" / "reference-matrix.md"] = render_reference_matrix(repo_root, "en")
    outputs[repo_root / "llms.txt"] = render_llms_txt(repo_root, "en")
    if (repo_root / "docs" / "zh-CN").is_dir():
        outputs[repo_root / "docs" / "zh-CN" / "reference-matrix.md"] = render_reference_matrix(repo_root, "zh-CN")
        outputs[repo_root / "llms-zh.txt"] = render_llms_txt(repo_root, "zh-CN")

    hub_path = repo_root / "docs" / "README.md"
    if hub_path.is_file():
        hub_text = hub_path.read_text(encoding="utf-8")
        hub_text = replace_marker_block(hub_text, "INVARIANT_SUMMARY", build_invariant_summary_block(repo_root, "en"))
        hub_text = replace_marker_block(hub_text, "DOC_CATALOG", build_doc_catalog_block(repo_root, "en"))
        hub_text = replace_marker_block(hub_text, "ADR_INDEX", build_adr_index_block(repo_root, "en"))
        outputs[hub_path] = hub_text

    zh_hub_path = repo_root / "docs" / "zh-CN" / "README.md"
    if zh_hub_path.is_file():
        zh_hub_text = zh_hub_path.read_text(encoding="utf-8")
        zh_hub_text = replace_marker_block(zh_hub_text, "INVARIANT_SUMMARY", build_invariant_summary_block(repo_root, "zh-CN"))
        zh_hub_text = replace_marker_block(zh_hub_text, "DOC_CATALOG", build_doc_catalog_block(repo_root, "zh-CN"))
        zh_hub_text = replace_marker_block(zh_hub_text, "ADR_INDEX", build_adr_index_block(repo_root, "zh-CN"))
        outputs[zh_hub_path] = zh_hub_text
    return outputs


def sync_generated_docs(repo_root: Path) -> list[Path]:
    written: list[Path] = []
    for target_path, content in build_expected_outputs(repo_root).items():
        target_path.parent.mkdir(parents=True, exist_ok=True)
        existing = target_path.read_text(encoding="utf-8") if target_path.is_file() else None
        if existing != content:
            target_path.write_text(content, encoding="utf-8", newline="\n")
            written.append(target_path)
    return written


def check_up_to_date(repo_root: Path) -> list[str]:
    drifted: list[str] = []
    for target_path, expected in build_expected_outputs(repo_root).items():
        rel_name = str(target_path.relative_to(repo_root))
        if not target_path.is_file():
            drifted.append(f"{rel_name}: missing generated documentation file")
            continue
        actual = target_path.read_text(encoding="utf-8")
        if actual != expected:
            drifted.append(
                f"{rel_name}: out of sync with SSOT (run 'python3 scripts/generate_docs.py --write')"
            )
    return drifted


def parse_arguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Generate and check SSOT-derived Markdown documentation.")
    parser.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[1], help="Repository root.")
    mode_group = parser.add_mutually_exclusive_group(required=True)
    mode_group.add_argument("--write", action="store_true", help="Write/update generated documentation files.")
    mode_group.add_argument("--check", action="store_true", help="Check generated documentation files match SSOT.")
    return parser.parse_args()


def main() -> int:
    _audit_common.configure_utf8_stdio()
    arguments = parse_arguments()
    repo_root = arguments.repo.resolve()
    if arguments.write:
        written = sync_generated_docs(repo_root)
        print(f"[PASS] generate_docs --write updated {len(written)} file(s)")
        return 0
    drifted = check_up_to_date(repo_root)
    if drifted:
        for item in drifted:
            print(f"[generate-docs] ERROR: {item}", file=sys.stderr)
        return 1
    print("[PASS] generate_docs --check: all generated documentation is up to date")
    return 0


if __name__ == "__main__":
    sys.exit(main())
