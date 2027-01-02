#!/usr/bin/env python3
import argparse
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))
import _audit_common  # noqa: E402

SCHEMA_SPECS = (
    ("godot", "godot.schema.json"),
    ("lock", "godot-lock.schema.json"),
    ("registry-index", "registry-index.schema.json"),
    ("registry-package", "registry-package.schema.json"),
    ("cli-envelope", "cli-envelope.schema.json"),
    ("mcp-plan", "mcp-plan.schema.json"),
    ("cas-project-refs", "cas-project-refs.schema.json"),
)


def render_embedded_schemas_header(repo_root: Path) -> str:
    schemas_dir = repo_root / "schemas" / "v1"
    lines = [
        "#pragma once",
        "#include <array>",
        "#include <string>",
        "",
        "namespace gdpm {",
        "",
        "struct EmbeddedSchema {",
        "    const char* key;",
        "    const char* filename;",
        "    const char* content;",
        "};",
        "",
        f"inline const std::array<EmbeddedSchema, {len(SCHEMA_SPECS)}>& embedded_schemas() {{",
        f"    static constexpr std::array<EmbeddedSchema, {len(SCHEMA_SPECS)}> kSchemas = {{{{",
    ]
    for key, filename in SCHEMA_SPECS:
        schema_path = schemas_dir / filename
        raw_text = schema_path.read_text(encoding="utf-8")
        if ")GDPM_SCHEMA" in raw_text:
            raise RuntimeError(f"Schema {filename} contains raw string delimiter ')GDPM_SCHEMA'")
        lines.append(f'        {{"{key}", "{filename}", R"GDPM_SCHEMA({raw_text})GDPM_SCHEMA"}},')
    lines.extend(
        [
            "    }};",
            "    return kSchemas;",
            "}",
            "",
            "inline const EmbeddedSchema* find_embedded_schema(const std::string& key) {",
            "    for (const auto& entry : embedded_schemas()) {",
            "        if (key == entry.key) return &entry;",
            "    }",
            "    return nullptr;",
            "}",
            "",
            "}",
            "",
        ]
    )
    return "\n".join(lines)


def check_up_to_date(repo_root: Path) -> list[str]:
    header_path = repo_root / "core_cpp" / "src" / "embedded_schemas.hpp"
    expected = render_embedded_schemas_header(repo_root)
    if not header_path.is_file():
        return [f"{header_path}: missing (run 'python3 scripts/sync_embedded_schemas.py --write')"]
    actual = header_path.read_text(encoding="utf-8")
    if actual != expected:
        return ["core_cpp/src/embedded_schemas.hpp: out of sync with schemas/v1/*.schema.json (run 'python3 scripts/sync_embedded_schemas.py --write')"]
    return []


def sync_embedded_schemas(repo_root: Path) -> bool:
    header_path = repo_root / "core_cpp" / "src" / "embedded_schemas.hpp"
    expected = render_embedded_schemas_header(repo_root)
    actual = header_path.read_text(encoding="utf-8") if header_path.is_file() else ""
    if actual == expected:
        return False
    header_path.write_text(expected, encoding="utf-8", newline="\n")
    return True


def main() -> int:
    _audit_common.configure_utf8_stdio()
    repo_default = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description="Synchronize verbatim schemas/v1/*.schema.json into core_cpp/src/embedded_schemas.hpp.")
    parser.add_argument("--repo", type=Path, default=repo_default)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--write", action="store_true")
    mode.add_argument("--check", action="store_true")
    args = parser.parse_args()

    if args.write:
        changed = sync_embedded_schemas(args.repo.resolve())
        print("[PASS] sync_embedded_schemas --write" + (" (updated)" if changed else " (already up to date)"))
        return 0
    drift = check_up_to_date(args.repo.resolve())
    if drift:
        for item in drift:
            print(item, file=sys.stderr)
        return 1
    print("[PASS] sync_embedded_schemas --check (7/7 schemas verbatim)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
