#!/usr/bin/env python3
from __future__ import annotations

import argparse
import hashlib
import json
import re
import subprocess
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))
import _audit_common  # noqa: E402

GENERATED_BILINGUAL_CANONICALS = frozenset({"docs/reference-matrix.md"})
MARKER_GENERATED_CANONICALS = frozenset({"docs/README.md"})
ROOT_GOVERNANCE_DOCS = (
    "AGENTS.md",
    "GEMINI.md",
    "CONTRIBUTING.md",
    "SECURITY.md",
    "CODE_OF_CONDUCT.md",
    "CHANGELOG.md",
)
I18N_HEADER_RE = re.compile(
    r"<!--\s*gdpm:i18n\s+canonical=([^\s]+)\s+sha256=([0-9a-f]{16})\s*-->"
)
SCHEMA_TAG_RE = re.compile(r"<!--\s*gdpm:schema=([a-z0-9-]+)\s*-->")
FENCE_RE = re.compile(r"^\s*(`{3,}|~{3,})(.*)$")
HEADING_RE = re.compile(r"^(#{1,6})\s+(.+?)\s*#*$")
BQ_PREFIX_RE = re.compile(r"^(>+)(?:\s?(.*))?$")
CJK_RE = re.compile(r"[\u4e00-\u9fff]")
ERR_CODE_RE = re.compile(r"\bERR_[A-Z0-9_]+\b")
MCP_URI_RE = re.compile(r"gdpm://[a-z0-9/_-]+")
SCHEMA_FILE_RE = re.compile(r"schemas/v1/[a-z0-9-]+\.schema\.json")
MCP_TOOL_RE = re.compile(
    r"\bgdpm_(?:inspect|search|outdated|plan|apply|validate|schema|store_status|store_verify|gdx_run)\b"
)
TEST_RANGE_RE = re.compile(r"\bT1[–-]T(\d+)\b")


def normalize_lf(text: str) -> str:
    return text.replace("\r\n", "\n").replace("\r", "\n")


def compute_canonical_hash(text: str) -> str:
    normalized = normalize_lf(text).encode("utf-8")
    return hashlib.sha256(normalized).hexdigest()[:16]


def zh_mirror_path(canonical_rel: str) -> str:
    rel = canonical_rel.replace("\\", "/").lstrip("./")
    if rel == "README.md":
        return "README.zh-CN.md"
    if rel == "llms.txt":
        return "llms-zh.txt"
    if rel.startswith("docs/"):
        return f"docs/zh-CN/{rel[len('docs/'):]}"
    if rel.startswith("skills/gdpm/"):
        return f"docs/zh-CN/{rel}"
    if "/" not in rel and rel.endswith(".md"):
        return f"docs/zh-CN/{rel}"
    return f"docs/zh-CN/{rel}"


def discover_bilingual_pairs(repo_root: Path) -> list[dict[str, object]]:
    repo_root = repo_root.resolve()
    pairs: list[dict[str, object]] = []

    def add_pair(canonical_rel: str, category: str) -> None:
        if (repo_root / canonical_rel).is_file():
            pairs.append(
                {
                    "canonical": canonical_rel,
                    "zh_mirror": zh_mirror_path(canonical_rel),
                    "category": category,
                    "auto_generated": canonical_rel in GENERATED_BILINGUAL_CANONICALS,
                }
            )

    add_pair("README.md", "Overview")
    add_pair("docs/README.md", "Docs Hub")

    docs_dir = repo_root / "docs"
    if docs_dir.is_dir():
        for doc_path in sorted(docs_dir.glob("*.md")):
            if doc_path.name == "README.md":
                continue
            add_pair(f"docs/{doc_path.name}", "Specifications")

    adr_dir = docs_dir / "adr"
    if adr_dir.is_dir():
        for adr_path in sorted(adr_dir.glob("*.md")):
            add_pair(f"docs/adr/{adr_path.name}", "ADRs")

    add_pair("skills/gdpm/SKILL.md", "Agent Skill")
    refs_dir = repo_root / "skills" / "gdpm" / "references"
    if refs_dir.is_dir():
        for ref_path in sorted(refs_dir.glob("*.md")):
            add_pair(f"skills/gdpm/references/{ref_path.name}", "Agent Skill")

    for root_doc in ROOT_GOVERNANCE_DOCS:
        add_pair(root_doc, "Governance")

    return pairs


def _strip_frontmatter_lines(lines: list[str]) -> tuple[list[str], int]:
    if not lines or lines[0].strip() != "---":
        return lines, 0
    for idx in range(1, len(lines)):
        if lines[idx].strip() == "---":
            return lines[idx + 1 :], idx + 1
    return lines, 0


def _strip_bq(line: str) -> str:
    match = BQ_PREFIX_RE.match(line)
    return (match.group(2) or "") if match else line


def _extract_structure(text: str) -> dict[str, object]:
    normalized = normalize_lf(text)
    body_lines, _offset = _strip_frontmatter_lines(normalized.splitlines())
    in_fence = False
    fence_char = ""
    fence_len = 0
    fence_lang = ""
    fence_buf: list[str] = []
    pending_schema_tag: str | None = None

    h1_count = 0
    h2_count = 0
    fence_langs: list[str] = []
    mermaid_types: list[str] = []
    schema_examples: list[tuple[str, str]] = []
    prose_parts: list[str] = []

    for raw_line in body_lines:
        body = _strip_bq(raw_line)
        fence_match = FENCE_RE.match(body)
        if fence_match:
            marker = fence_match.group(1)
            info = fence_match.group(2).strip()
            if not in_fence:
                if marker[0] == "`" and "`" in info:
                    prose_parts.append(body)
                    continue
                in_fence = True
                fence_char = marker[0]
                fence_len = len(marker)
                fence_lang = info.split()[0].lower() if info else ""
                fence_buf = []
                fence_langs.append(fence_lang)
            elif marker[0] == fence_char and len(marker) >= fence_len and not info:
                in_fence = False
                if fence_lang == "mermaid":
                    for mline in fence_buf:
                        stripped = mline.strip()
                        if stripped and not stripped.startswith("%%"):
                            mermaid_types.append(stripped.split()[0])
                            break
                elif fence_lang == "json" and pending_schema_tag and pending_schema_tag != "none":
                    payload = "\n".join(fence_buf)
                    try:
                        parsed = json.loads(payload)
                        canonical_json = json.dumps(parsed, sort_keys=True, ensure_ascii=False)
                    except json.JSONDecodeError:
                        canonical_json = payload.strip()
                    schema_examples.append((pending_schema_tag, canonical_json))
                pending_schema_tag = None
            continue

        if in_fence:
            fence_buf.append(body)
            continue

        tag_match = SCHEMA_TAG_RE.search(body)
        if tag_match:
            pending_schema_tag = tag_match.group(1)

        cleaned_prose = I18N_HEADER_RE.sub("", body)
        cleaned_prose = SCHEMA_TAG_RE.sub("", cleaned_prose)
        cleaned_prose = re.sub(r"`[^`]*`", "", cleaned_prose)
        cleaned_prose = cleaned_prose.replace("简体中文", "").replace("English", "")
        prose_parts.append(cleaned_prose)

        heading_match = HEADING_RE.match(body)
        if heading_match:
            level = len(heading_match.group(1))
            if level == 1:
                h1_count += 1
            elif level == 2:
                h2_count += 1

    prose_text = "\n".join(prose_parts)
    cjk_count = len(CJK_RE.findall(prose_text))

    return {
        "h1_count": h1_count,
        "h2_count": h2_count,
        "fence_langs": sorted(fence_langs),
        "fence_count": len(fence_langs),
        "mermaid_types": mermaid_types,
        "schema_examples": sorted(schema_examples),
        "cjk_count": cjk_count,
        "err_codes": sorted(set(ERR_CODE_RE.findall(normalized))),
        "mcp_uris": sorted(set(MCP_URI_RE.findall(normalized))),
        "schema_files": sorted(set(SCHEMA_FILE_RE.findall(normalized))),
        "mcp_tools": sorted(set(MCP_TOOL_RE.findall(normalized))),
        "test_ranges": sorted({int(m) for m in TEST_RANGE_RE.findall(normalized)}),
    }


def audit_pair(
    canonical_rel: str,
    zh_rel: str,
    en_text: str,
    zh_text: str,
    auto_generated: bool = False,
    check_hash: bool = True,
) -> list[str]:
    violations: list[str] = []
    if check_hash and not auto_generated:
        header_match = I18N_HEADER_RE.search(zh_text)
        expected_hash = compute_canonical_hash(en_text)
        if not header_match:
            violations.append(
                f"{zh_rel}: missing <!-- gdpm:i18n canonical={canonical_rel} sha256={expected_hash} --> header"
            )
        else:
            rec_canonical = header_match.group(1)
            rec_hash = header_match.group(2)
            if rec_canonical != canonical_rel:
                violations.append(
                    f"{zh_rel}: i18n header canonical mismatch (got '{rec_canonical}', expected '{canonical_rel}')"
                )
            if rec_hash != expected_hash:
                violations.append(
                    f"{zh_rel}: stale translation (recorded sha256={rec_hash}, expected {expected_hash} for {canonical_rel}; update translation then run 'python3 scripts/sync_i18n_docs.py --stamp {canonical_rel}')"
                )

    en_info = _extract_structure(en_text)
    zh_info = _extract_structure(zh_text)

    if int(en_info["cjk_count"]) > 20:
        violations.append(
            f"{canonical_rel}: EN canonical contains {en_info['cjk_count']} CJK prose chars (max 20)"
        )
    if int(zh_info["cjk_count"]) < 25:
        violations.append(
            f"{zh_rel}: zh-CN mirror contains only {zh_info['cjk_count']} CJK prose chars (min 25; untranslated?)"
        )

    if en_info["h1_count"] != 1 or zh_info["h1_count"] != 1:
        violations.append(
            f"{canonical_rel} <-> {zh_rel}: H1 count mismatch (en={en_info['h1_count']}, zh={zh_info['h1_count']})"
        )
    if en_info["h2_count"] != zh_info["h2_count"]:
        violations.append(
            f"{canonical_rel} <-> {zh_rel}: H2 section count mismatch (en={en_info['h2_count']}, zh={zh_info['h2_count']})"
        )
    if en_info["fence_langs"] != zh_info["fence_langs"]:
        violations.append(
            f"{canonical_rel} <-> {zh_rel}: fenced code block mismatch (en={en_info['fence_langs']}, zh={zh_info['fence_langs']})"
        )
    if en_info["mermaid_types"] != zh_info["mermaid_types"]:
        violations.append(
            f"{canonical_rel} <-> {zh_rel}: Mermaid diagram mismatch (en={en_info['mermaid_types']}, zh={zh_info['mermaid_types']})"
        )
    if en_info["schema_examples"] != zh_info["schema_examples"]:
        en_tags = [item[0] for item in en_info["schema_examples"]]
        zh_tags = [item[0] for item in zh_info["schema_examples"]]
        violations.append(
            f"{canonical_rel} <-> {zh_rel}: tagged JSON schema examples diverged (en_tags={en_tags}, zh_tags={zh_tags})"
        )

    for key, label in (
        ("err_codes", "ERR_* codes"),
        ("mcp_uris", "gdpm:// URIs"),
        ("schema_files", "schemas/v1/*.schema.json refs"),
        ("mcp_tools", "MCP tool names"),
        ("test_ranges", "T1-T<N> test ranges"),
    ):
        if en_info[key] != zh_info[key]:
            violations.append(
                f"{canonical_rel} <-> {zh_rel}: {label} mismatch (en={en_info[key]}, zh={zh_info[key]})"
            )

    return violations


def _read_staged_files(repo_root: Path) -> set[str]:
    proc = subprocess.run(
        ["git", "diff", "--cached", "--name-only", "-z"],
        cwd=repo_root,
        capture_output=True,
        check=False,
    )
    if proc.returncode != 0:
        return set()
    return {
        raw.decode("utf-8", errors="surrogateescape").replace("\\", "/")
        for raw in proc.stdout.split(b"\x00")
        if raw
    }


def _read_staged_text(repo_root: Path, rel_path: str) -> str | None:
    proc = subprocess.run(
        ["git", "cat-file", "blob", f":0:{rel_path}"],
        cwd=repo_root,
        capture_output=True,
        check=False,
    )
    if proc.returncode != 0:
        return None
    return proc.stdout.decode("utf-8", errors="replace")


def _normalize_filter_path(repo_root: Path, raw_path: str) -> str:
    candidate = Path(raw_path)
    if candidate.is_absolute():
        try:
            return candidate.resolve().relative_to(repo_root.resolve()).as_posix()
        except ValueError:
            return raw_path.replace("\\", "/")
    return raw_path.replace("\\", "/").lstrip("./")


def audit_repository(
    repo_root: Path,
    files: list[str] | None = None,
    staged: bool = False,
) -> list[str]:
    repo_root = repo_root.resolve()
    pairs = discover_bilingual_pairs(repo_root)
    pair_by_canonical = {str(p["canonical"]): p for p in pairs}
    pair_by_zh = {str(p["zh_mirror"]): p for p in pairs}
    violations: list[str] = []

    if staged:
        staged_set = _read_staged_files(repo_root)
        touched_canonicals: set[str] = set()
        for rel in staged_set:
            if rel in pair_by_canonical:
                touched_canonicals.add(rel)
            elif rel in pair_by_zh:
                touched_canonicals.add(str(pair_by_zh[rel]["canonical"]))
        for canonical_rel in sorted(touched_canonicals):
            pair = pair_by_canonical[canonical_rel]
            zh_rel = str(pair["zh_mirror"])
            en_text = _read_staged_text(repo_root, canonical_rel) if canonical_rel in staged_set else None
            if en_text is None:
                en_path = repo_root / canonical_rel
                if en_path.is_file():
                    en_text = en_path.read_text(encoding="utf-8")
            zh_text = _read_staged_text(repo_root, zh_rel) if zh_rel in staged_set else None
            if zh_text is None:
                zh_path = repo_root / zh_rel
                if zh_path.is_file():
                    zh_text = zh_path.read_text(encoding="utf-8")
            if en_text is None:
                violations.append(f"{canonical_rel}: missing canonical source file")
                continue
            if zh_text is None:
                violations.append(f"{zh_rel}: missing zh-CN mirror for staged {canonical_rel}")
                continue
            violations.extend(
                audit_pair(
                    canonical_rel,
                    zh_rel,
                    en_text,
                    zh_text,
                    auto_generated=bool(pair["auto_generated"]),
                )
            )
        return violations

    selected_canonicals: set[str] | None = None
    if files:
        selected_canonicals = set()
        for raw in files:
            norm = _normalize_filter_path(repo_root, raw)
            if norm in pair_by_canonical:
                selected_canonicals.add(norm)
            elif norm in pair_by_zh:
                selected_canonicals.add(str(pair_by_zh[norm]["canonical"]))
            else:
                violations.append(f"{norm}: path is not part of any registered bilingual pair")

    for pair in pairs:
        canonical_rel = str(pair["canonical"])
        if selected_canonicals is not None and canonical_rel not in selected_canonicals:
            continue
        zh_rel = str(pair["zh_mirror"])
        en_path = repo_root / canonical_rel
        zh_path = repo_root / zh_rel
        if not zh_path.is_file():
            violations.append(f"{zh_rel}: missing zh-CN mirror for {canonical_rel}")
            continue
        en_text = en_path.read_text(encoding="utf-8")
        zh_text = zh_path.read_text(encoding="utf-8")
        violations.extend(
            audit_pair(
                canonical_rel,
                zh_rel,
                en_text,
                zh_text,
                auto_generated=bool(pair["auto_generated"]),
            )
        )

    if selected_canonicals is None:
        known_zh_mirrors = {str(pair["zh_mirror"]) for pair in pairs}
        zh_root = repo_root / "docs" / "zh-CN"
        if zh_root.is_dir():
            for md_path in sorted(zh_root.rglob("*.md")):
                rel_md = md_path.relative_to(repo_root).as_posix()
                if rel_md not in known_zh_mirrors:
                    violations.append(f"{rel_md}: orphan zh-CN mirror with no canonical EN counterpart")

    return violations


def _insert_or_update_i18n_header(zh_text: str, canonical_rel: str, sha16: str) -> str:
    header_line = f"<!-- gdpm:i18n canonical={canonical_rel} sha256={sha16} -->"
    normalized = normalize_lf(zh_text)
    if I18N_HEADER_RE.search(normalized):
        return I18N_HEADER_RE.sub(header_line, normalized, count=1)

    lines = normalized.splitlines()
    prefix_end = 0
    if lines and lines[0].strip() == "---":
        for idx in range(1, len(lines)):
            if lines[idx].strip() == "---":
                prefix_end = idx + 1
                break

    for idx in range(prefix_end, len(lines)):
        if lines[idx].startswith("# "):
            insert_at = idx + 1
            if insert_at < len(lines) and lines[insert_at].strip() == "":
                insert_at += 1
                new_lines = lines[:insert_at] + [header_line, ""] + lines[insert_at:]
            else:
                new_lines = lines[:insert_at] + ["", header_line, ""] + lines[insert_at:]
            return "\n".join(new_lines).rstrip("\n") + "\n"

    return "\n".join([header_line, ""] + lines).rstrip("\n") + "\n"


def stamp_pair(repo_root: Path, canonical_rel: str) -> tuple[bool, list[str]]:
    repo_root = repo_root.resolve()
    pairs = discover_bilingual_pairs(repo_root)
    pair_map = {str(p["canonical"]): p for p in pairs}
    norm = _normalize_filter_path(repo_root, canonical_rel)
    if norm not in pair_map:
        for p in pairs:
            if p["zh_mirror"] == norm:
                norm = str(p["canonical"])
                break
    if norm not in pair_map:
        return False, [f"{canonical_rel}: unknown bilingual canonical path"]
    pair = pair_map[norm]
    if bool(pair["auto_generated"]):
        return True, []
    zh_rel = str(pair["zh_mirror"])
    en_path = repo_root / norm
    zh_path = repo_root / zh_rel
    if not zh_path.is_file():
        return False, [f"{zh_rel}: missing zh-CN mirror for {norm}"]

    en_text = en_path.read_text(encoding="utf-8")
    zh_text = zh_path.read_text(encoding="utf-8")
    parity_errors = audit_pair(norm, zh_rel, en_text, zh_text, auto_generated=False, check_hash=False)
    if parity_errors:
        return False, parity_errors

    new_hash = compute_canonical_hash(en_text)
    updated_zh = _insert_or_update_i18n_header(zh_text, norm, new_hash)
    zh_path.write_text(updated_zh, encoding="utf-8", newline="\n")
    return True, []


def build_status_report(repo_root: Path) -> dict[str, object]:
    repo_root = repo_root.resolve()
    pairs = discover_bilingual_pairs(repo_root)
    items: list[dict[str, object]] = []
    ok_count = 0
    for pair in pairs:
        canonical_rel = str(pair["canonical"])
        zh_rel = str(pair["zh_mirror"])
        auto_gen = bool(pair["auto_generated"])
        en_path = repo_root / canonical_rel
        zh_path = repo_root / zh_rel
        en_text = en_path.read_text(encoding="utf-8")
        if not zh_path.is_file():
            items.append(
                {
                    "canonical": canonical_rel,
                    "zh_mirror": zh_rel,
                    "category": pair["category"],
                    "auto_generated": auto_gen,
                    "status": "missing",
                    "errors": [f"{zh_rel}: missing zh-CN mirror"],
                }
            )
            continue
        zh_text = zh_path.read_text(encoding="utf-8")
        errs = audit_pair(canonical_rel, zh_rel, en_text, zh_text, auto_generated=auto_gen)
        status = "ok" if not errs else "drift"
        if not errs:
            ok_count += 1
        items.append(
            {
                "canonical": canonical_rel,
                "zh_mirror": zh_rel,
                "category": pair["category"],
                "auto_generated": auto_gen,
                "canonical_sha256": compute_canonical_hash(en_text),
                "status": status,
                "errors": errs,
            }
        )
    return {
        "ok": ok_count == len(pairs),
        "total_pairs": len(pairs),
        "synced_pairs": ok_count,
        "pairs": items,
    }


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Bilingual documentation SSOT and anti-split-brain gate.")
    parser.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--status", action="store_true", help="Report bilingual sync status.")
    parser.add_argument("--json", action="store_true", help="Emit JSON for --status.")
    parser.add_argument("--check", action="store_true", help="Verify bilingual parity and source hashes.")
    parser.add_argument("--staged", action="store_true", help="Check only pairs touched in git index.")
    parser.add_argument("--files", nargs="*", default=None, help="Restrict --check to specified paths.")
    parser.add_argument("--stamp", nargs="*", default=None, help="Stamp i18n headers for specified canonical paths.")
    parser.add_argument("--all", action="store_true", help="Stamp all non-generated bilingual pairs.")
    return parser.parse_args()


def main() -> int:
    _audit_common.configure_utf8_stdio()
    args = parse_args()
    repo_root = args.repo.resolve()

    if args.status:
        report = build_status_report(repo_root)
        if args.json:
            print(json.dumps(report, indent=2, ensure_ascii=False))
        else:
            print(f"Bilingual pairs: {report['synced_pairs']}/{report['total_pairs']} synced")
            for item in report["pairs"]:
                print(f"  [{item['status'].upper():7s}] {item['canonical']} <-> {item['zh_mirror']}")
        return 0 if bool(report["ok"]) else 1

    if args.stamp is not None or args.all:
        targets = (
            [str(p["canonical"]) for p in discover_bilingual_pairs(repo_root) if not p["auto_generated"]]
            if args.all
            else list(args.stamp or [])
        )
        if not targets:
            print("[i18n-docs] ERROR: specify --all or one or more canonical paths for --stamp", file=sys.stderr)
            return 2
        failures: list[str] = []
        stamped = 0
        for target in targets:
            ok, errs = stamp_pair(repo_root, target)
            if not ok:
                failures.extend(errs)
            else:
                stamped += 1
        if failures:
            for item in failures:
                print(f"[i18n-docs] ERROR: {item}", file=sys.stderr)
            return 1
        print(f"[PASS] Stamped {stamped} bilingual documentation pair(s)")
        return 0

    violations = audit_repository(repo_root, files=args.files, staged=args.staged)
    if violations:
        for item in violations:
            print(f"[i18n-docs] ERROR: {item}", file=sys.stderr)
        return 1
    scope = "staged pairs" if args.staged else (f"{len(args.files)} selected path(s)" if args.files else f"{len(discover_bilingual_pairs(repo_root))} pairs")
    print(f"[PASS] Bilingual documentation parity verified ({scope})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
