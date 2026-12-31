from __future__ import annotations

import html
import posixpath
import re
import urllib.parse
from pathlib import Path

import check_docs_engineering
import pages_i18n

GITHUB_REPO_URL = "https://github.com/ChasLui/gdpm"
STATIC_COPY_FILES = ("llms.txt", "llms-zh.txt", "LICENSE")

FENCE_PATTERN = re.compile(r"^(\s*)(`{3,}|~{3,})(.*)$")
HEADING_PATTERN = re.compile(r"^(#{1,6})\s+(.+?)\s*#*$")
ALERT_PATTERN = re.compile(r"^\[!(NOTE|TIP|IMPORTANT|WARNING|CAUTION)\]\s*(.*)$")
ORDERED_LIST_PATTERN = re.compile(r"^\d+\.\s+(.*)$")
UNORDERED_LIST_PATTERN = re.compile(r"^[-*+]\s+(.*)$")
HR_PATTERN = re.compile(r"^(?:-\s*){3,}$|^(?:\*\s*){3,}$|^(?:_\s*){3,}$")
HTML_COMMENT_PATTERN = re.compile(r"<!--[\s\S]*?-->")
TABLE_SEP_PATTERN = re.compile(r"^:?-{3,}:?$")
BADGE_ROW_PATTERN = re.compile(r"^(?:\[!\[[^\]]*\]\([^)]+\)\]\([^)]+\)\s*)+$")
PLACEHOLDER_REMNANT_RE = re.compile(r"\x00PH\d+\x00")
UNSAFE_SCHEME_RE = re.compile(r"^(?:javascript|data|vbscript):", re.IGNORECASE)
SCHEME_RE = re.compile(r"^[a-zA-Z][a-zA-Z0-9+.-]*:")
CONTROL_AND_WS_RE = re.compile(r"[\x00-\x20\x7f]+")

ICON_PATHS = {
    "search": '<circle cx="7" cy="7" r="4.5"/><path d="m10.5 10.5 3.5 3.5"/>',
    "sun": '<circle cx="8" cy="8" r="3"/><path d="M8 1.5v1.5M8 13v1.5M1.5 8H3M13 8h1.5M3.4 3.4l1.1 1.1M11.5 11.5l1.1 1.1M12.6 3.4l-1.1 1.1M4.5 11.5l-1.1 1.1"/>',
    "moon": '<path d="M13.2 10.4A5.5 5.5 0 0 1 5.6 2.8a5.5 5.5 0 1 0 7.6 7.6Z"/>',
    "copy": '<rect x="5.5" y="5.5" width="8" height="8" rx="1.5"/><path d="M3.5 10.5H3a1.5 1.5 0 0 1-1.5-1.5V3A1.5 1.5 0 0 1 3 1.5h6A1.5 1.5 0 0 1 10.5 3v.5"/>',
    "check": '<path d="m3 8.5 3.2 3.2L13 4.8"/>',
    "arrow-right": '<path d="M3 8h10M9 4l4 4-4 4"/>',
    "arrow-left": '<path d="M13 8H3M7 4 3 8l4 4"/>',
    "external": '<path d="M6.5 3.5h-3A1.5 1.5 0 0 0 2 5v7.5A1.5 1.5 0 0 0 3.5 14H11a1.5 1.5 0 0 0 1.5-1.5v-3M9.5 2H14v4.5M14 2 7.5 8.5"/>',
    "menu": '<path d="M2.5 4h11M2.5 8h11M2.5 12h11"/>',
    "close": '<path d="m4 4 8 8M12 4l-8 8"/>',
    "note": '<circle cx="8" cy="8" r="6"/><path d="M8 7.5v4M8 5h.01"/>',
    "tip": '<path d="M6 12h4M6.5 14h3M8 2a4 4 0 0 0-2.2 7.3c.5.4.7.9.7 1.5V11h3v-.2c0-.6.2-1.1.7-1.5A4 4 0 0 0 8 2Z"/>',
    "important": '<path d="M8 2.2 13.8 8 8 13.8 2.2 8 8 2.2Z"/><path d="M8 5.5v3.2M8 10.8h.01"/>',
    "warning": '<path d="M8 2.2 14.2 13H1.8L8 2.2Z"/><path d="M8 6.3v3.3M8 11.4h.01"/>',
    "caution": '<circle cx="8" cy="8" r="6"/><path d="m5.5 5.5 5 5M10.5 5.5l-5 5"/>',
    "download": '<path d="M8 2.5v8M4.8 7.3 8 10.5l3.2-3.2M2.5 13h11"/>',
    "link": '<path d="M6.8 9.2a2.8 2.8 0 0 0 4 0l2-2a2.8 2.8 0 0 0-4-4l-1 1M9.2 6.8a2.8 2.8 0 0 0-4 0l-2 2a2.8 2.8 0 0 0 4 4l1-1"/>',
}

JSON_TOKEN_RE = re.compile(
    r'(?P<key>"(?:\\.|[^"\\])*"(?=\s*:))'
    r'|(?P<str>"(?:\\.|[^"\\])*")'
    r'|(?P<num>-?\d+(?:\.\d+)?(?:[eE][+-]?\d+)?)'
    r'|(?P<kw>\b(?:true|false|null)\b)'
)

BASH_TOKEN_RE = re.compile(
    r'(?P<cmt>#[^\n]*)'
    r'|(?P<str>"(?:\\.|[^"\\])*"|\'[^\']*\')'
    r'|(?P<var>\$\{?[A-Za-z_][A-Za-z0-9_]*\}?)'
    r'|(?P<flag>(?<=\s)--?[A-Za-z0-9][A-Za-z0-9_-]*)'
    r'|(?P<kw>\b(?:python3|cmake|ninja|godot|docker|git|gh|cd|mkdir|export|set|cp|tar|curl|npm|node|cargo|go|dotnet|gdpm|gdx)\b)'
)

YAML_TOKEN_RE = re.compile(
    r'(?P<cmt>#[^\n]*)'
    r'|(?P<str>"(?:\\.|[^"\\])*"|\'[^\']*\')'
    r'|(?P<key>^[ \t-]*(?:[A-Za-z0-9_.-]+)(?=\s*[:=]))'
    r'|(?P<kw>\b(?:true|false|null|yes|no)\b)'
    r'|(?P<num>(?<=[=:\s])-?\d+(?:\.\d+)?\b)',
    re.MULTILINE,
)

CODE_TOKEN_RE = re.compile(
    r'(?P<cmt>//[^\n]*|/\*[\s\S]*?\*/|#[^\n]*)'
    r'|(?P<str>"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|`[^`]*`)'
    r'|(?P<ann>@[A-Za-z_][A-Za-z0-9_]*)'
    r'|(?P<kw>\b(?:const|let|var|function|async|await|return|import|from|export|class|struct|enum|func|fn|pub|def|if|else|elif|for|while|match|try|catch|except|true|false|null|None|undefined|void|int|size_t|string|str|bool|auto|extends|namespace|using|public|private|static|readonly|package|new|in|not|and|or)\b)'
    r'|(?P<num>\b\d+(?:\.\d+)?\b)'
)


def svg_icon(name: str, extra_class: str = "") -> str:
    cls = f"icon {extra_class}".strip()
    body = ICON_PATHS.get(name, ICON_PATHS["note"])
    return (
        f'<svg class="{html.escape(cls, quote=True)}" viewBox="0 0 16 16" fill="none" stroke="currentColor" '
        f'stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">'
        f"{body}</svg>"
    )


def highlight_code(code_text: str, language: str) -> str:
    lang = language.strip().lower()
    if lang == "json":
        pattern = JSON_TOKEN_RE
    elif lang in ("bash", "sh", "shell", "zsh", "console"):
        pattern = BASH_TOKEN_RE
    elif lang in ("yaml", "yml", "toml"):
        pattern = YAML_TOKEN_RE
    elif lang in (
        "cpp", "c", "hpp", "h", "rust", "rs", "go", "csharp", "cs", "java",
        "ts", "typescript", "js", "javascript", "mjs", "python", "py", "gdscript", "gd",
    ):
        pattern = CODE_TOKEN_RE
    else:
        return html.escape(code_text)

    parts: list[str] = []
    cursor = 0
    for match in pattern.finditer(code_text):
        start, end = match.span()
        if start > cursor:
            parts.append(html.escape(code_text[cursor:start]))
        kind = match.lastgroup or ""
        token_text = html.escape(match.group(0))
        parts.append(f'<span class="tok-{kind}">{token_text}</span>' if kind else token_text)
        cursor = end
    if cursor < len(code_text):
        parts.append(html.escape(code_text[cursor:]))
    return "".join(parts)


def strip_frontmatter(text: str) -> str:
    lines = text.splitlines()
    if not lines or lines[0].strip() != "---":
        return text
    for idx in range(1, len(lines)):
        if lines[idx].strip() == "---":
            return "\n".join(lines[idx + 1 :])
    return text


def estimate_reading_minutes(raw_markdown: str) -> int:
    body = strip_frontmatter(raw_markdown)
    cjk_chars = len(re.findall(r"[\u4e00-\u9fff]", body))
    latin_words = len(re.findall(r"[A-Za-z0-9_]+", body))
    return max(1, round((cjk_chars / 320.0) + (latin_words / 220.0)))


def extract_display_title(raw_markdown: str, fallback: str) -> str:
    body = strip_frontmatter(raw_markdown)
    in_fence = False
    fence_char = ""
    fence_len = 0
    for line in body.splitlines():
        fm = FENCE_PATTERN.match(line)
        if fm:
            marker = fm.group(2)
            info = fm.group(3)
            if not in_fence:
                if marker[0] == "`" and "`" in info:
                    continue
                in_fence = True
                fence_char = marker[0]
                fence_len = len(marker)
            elif marker[0] == fence_char and len(marker) >= fence_len and not info.strip():
                in_fence = False
            continue
        if in_fence:
            continue
        match = HEADING_PATTERN.match(line)
        if match and len(match.group(1)) == 1:
            clean = re.sub(r"`([^`]*)`", r"\1", match.group(2).strip())
            clean = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", clean)
            if len(clean) > 42:
                return clean.split("（", 1)[0].split("(", 1)[0].strip() or clean[:42]
            return clean
    return fallback


def is_safe_href(raw_target: str) -> bool:
    stripped = CONTROL_AND_WS_RE.sub("", html.unescape(raw_target))
    if not stripped:
        return True
    if UNSAFE_SCHEME_RE.match(stripped):
        return False
    if SCHEME_RE.match(stripped):
        return stripped.lower().startswith(("http://", "https://", "mailto:"))
    return True


def rewrite_link_target(
    raw_target: str,
    source_md: Path,
    current_site_path: str,
    repo_root: Path,
    repo_to_site: dict[str, str],
) -> str:
    target = raw_target.replace("\x00", "").strip()
    if not target:
        return ""
    if not is_safe_href(target):
        return "#"
    target_lower = target.lower()
    if target.startswith("#") or target_lower.startswith(("http://", "https://", "mailto:")):
        return target
    if "#" in target:
        path_part, fragment = target.split("#", 1)
        frag_suffix = f"#{fragment}"
    else:
        path_part, frag_suffix = target, ""
    if not path_part:
        return frag_suffix
    resolved = (source_md.parent / urllib.parse.unquote(path_part)).resolve()
    current_dir = posixpath.dirname(current_site_path) or "."
    try:
        repo_rel = resolved.relative_to(repo_root.resolve()).as_posix()
    except ValueError:
        return "#"
    if repo_rel in repo_to_site:
        return f"{posixpath.relpath(repo_to_site[repo_rel], current_dir)}{frag_suffix}"
    if repo_rel in STATIC_COPY_FILES or repo_rel.startswith("schemas/v1/"):
        return f"{posixpath.relpath(repo_rel, current_dir)}{frag_suffix}"
    if resolved.is_dir():
        return f"{GITHUB_REPO_URL}/tree/main/{repo_rel}{frag_suffix}"
    return f"{GITHUB_REPO_URL}/blob/main/{repo_rel}{frag_suffix}"


def _restore_placeholders(escaped: str, placeholders: dict[str, str]) -> str:
    items = list(reversed(list(placeholders.items())))
    for _ in range(8):
        changed = False
        for token, fragment in items:
            if token in escaped:
                escaped = escaped.replace(token, fragment)
                changed = True
        if not changed or not PLACEHOLDER_REMNANT_RE.search(escaped):
            break
    return escaped


def _replace_balanced_links(
    text: str,
    is_image: bool,
    replacer,
) -> str:
    out: list[str] = []
    idx = 0
    length = len(text)
    while idx < length:
        if is_image and text[idx] == "!" and idx + 1 < length and text[idx + 1] == "[":
            label_start = idx + 2
        elif not is_image and text[idx] == "[":
            label_start = idx + 1
        else:
            out.append(text[idx])
            idx += 1
            continue
        bracket_depth = 1
        pos = label_start
        while pos < length and bracket_depth > 0:
            if text[pos] == "[":
                bracket_depth += 1
            elif text[pos] == "]":
                bracket_depth -= 1
            pos += 1
        if bracket_depth != 0 or pos >= length or text[pos] != "(":
            out.append(text[idx])
            idx += 1
            continue
        label = text[label_start : pos - 1]
        paren_depth = 1
        target_start = pos + 1
        pos = target_start
        while pos < length and paren_depth > 0:
            if text[pos] == "(":
                paren_depth += 1
            elif text[pos] == ")":
                paren_depth -= 1
            pos += 1
        if paren_depth != 0:
            out.append(text[idx])
            idx += 1
            continue
        target = text[target_start : pos - 1]
        out.append(replacer(label, target))
        idx = pos
    return "".join(out)


def render_inline_markdown(
    raw_text: str,
    source_md: Path,
    current_site_path: str,
    repo_root: Path,
    repo_to_site: dict[str, str],
) -> str:
    text = HTML_COMMENT_PATTERN.sub("", raw_text.replace("\x00", ""))
    placeholders: dict[str, str] = {}

    def stash(html_fragment: str) -> str:
        token = f"\x00PH{len(placeholders)}\x00"
        placeholders[token] = html_fragment
        return token

    def replace_code(match: re.Match[str]) -> str:
        return stash(f"<code>{html.escape(match.group(1))}</code>")

    text = re.sub(r"`([^`]+)`", replace_code, text)

    def handle_image(raw_alt: str, raw_src: str) -> str:
        if PLACEHOLDER_REMNANT_RE.search(raw_src) or PLACEHOLDER_REMNANT_RE.search(raw_alt):
            return html.escape(raw_alt)
        alt_text = html.escape(raw_alt, quote=True)
        src = rewrite_link_target(raw_src, source_md, current_site_path, repo_root, repo_to_site)
        if src == "#":
            return alt_text
        return stash(f'<img src="{html.escape(src, quote=True)}" alt="{alt_text}" loading="lazy">')

    text = _replace_balanced_links(text, True, handle_image)

    def handle_link(raw_label: str, raw_href: str) -> str:
        if PLACEHOLDER_REMNANT_RE.search(raw_href):
            return html.escape(raw_label)
        label = render_inline_markdown(raw_label, source_md, current_site_path, repo_root, repo_to_site)
        href = rewrite_link_target(raw_href, source_md, current_site_path, repo_root, repo_to_site)
        external = href.lower().startswith(("http://", "https://"))
        extra = ' target="_blank" rel="noopener noreferrer"' if external else ""
        return stash(f'<a href="{html.escape(href, quote=True)}"{extra}>{label}</a>')

    text = _replace_balanced_links(text, False, handle_link)

    escaped = html.escape(text)
    escaped = re.sub(r"\*\*([^*]+)\*\*", r"<strong>\1</strong>", escaped)
    escaped = re.sub(r"(?<!\*)\*([^*]+)\*(?!\*)", r"<em>\1</em>", escaped)
    return _restore_placeholders(escaped, placeholders)


def split_table_row(row_line: str) -> list[str]:
    stripped = row_line.strip()
    if stripped.startswith("|"):
        stripped = stripped[1:]
    if stripped.endswith("|") and not stripped.endswith(r"\|"):
        stripped = stripped[:-1]
    cells: list[str] = []
    current: list[str] = []
    in_code = False
    idx = 0
    while idx < len(stripped):
        char = stripped[idx]
        if char == "`":
            in_code = not in_code
            current.append(char)
            idx += 1
            continue
        if not in_code and char == "\\" and idx + 1 < len(stripped) and stripped[idx + 1] == "|":
            current.append("|")
            idx += 2
            continue
        if not in_code and char == "|":
            cells.append("".join(current).strip())
            current = []
            idx += 1
            continue
        current.append(char)
        idx += 1
    cells.append("".join(current).strip())
    return cells


def _is_valid_table_sep(header_cells: list[str], sep_cells: list[str]) -> bool:
    if not sep_cells or len(sep_cells) != len(header_cells):
        return False
    return all(bool(TABLE_SEP_PATTERN.fullmatch(cell.strip())) for cell in sep_cells)


def render_code_block(code_text: str, language: str, locale: str = "en") -> str:
    lang = language.strip().lower()
    if lang == "mermaid":
        return f'<pre class="mermaid">{html.escape(code_text)}</pre>'
    lang_label = html.escape(lang or "text", quote=True)
    highlighted = highlight_code(code_text, lang)
    copy_label = html.escape(pages_i18n.t(locale, "copy"))
    return (
        '<div class="code-wrap">'
        f'<div class="code-bar"><span class="code-lang">{lang_label}</span>'
        f'<button type="button" class="copy-btn">{svg_icon("copy")}<span class="copy-label">{copy_label}</span></button></div>'
        f'<pre><code class="language-{lang_label}">{highlighted}</code></pre>'
        "</div>"
    )


def convert_markdown_to_html(
    markdown_text: str,
    source_md: Path,
    current_site_path: str,
    repo_root: Path,
    repo_to_site: dict[str, str],
    locale: str = "en",
    _shared_slug_counts: dict[str, int] | None = None,
) -> tuple[str, str, list[tuple[int, str, str]], str]:
    body_text = strip_frontmatter(markdown_text)
    lines = body_text.splitlines()
    blocks: list[str] = []
    toc: list[tuple[int, str, str]] = []
    slug_counts: dict[str, int] = _shared_slug_counts if _shared_slug_counts is not None else {}
    title = source_md.stem
    summary = ""
    found_title = False

    def unique_slug(raw_heading: str) -> str:
        base = check_docs_engineering.compute_github_slug(raw_heading) or "section"
        count = slug_counts.get(base, 0)
        slug_counts[base] = count + 1
        return base if count == 0 else f"{base}-{count}"

    idx = 0
    while idx < len(lines):
        line = lines[idx]
        stripped = line.strip()
        if not stripped or HTML_COMMENT_PATTERN.fullmatch(stripped):
            idx += 1
            continue
        fence_match = FENCE_PATTERN.match(line)
        if fence_match and not (fence_match.group(2)[0] == "`" and "`" in fence_match.group(3)):
            marker = fence_match.group(2)
            fence_char = marker[0]
            fence_len = len(marker)
            info = fence_match.group(3).strip().split()[0] if fence_match.group(3).strip() else ""
            code_lines: list[str] = []
            idx += 1
            while idx < len(lines):
                close_match = FENCE_PATTERN.match(lines[idx])
                if (
                    close_match
                    and close_match.group(2)[0] == fence_char
                    and len(close_match.group(2)) >= fence_len
                    and not close_match.group(3).strip()
                ):
                    idx += 1
                    break
                code_lines.append(lines[idx])
                idx += 1
            blocks.append(render_code_block("\n".join(code_lines), info, locale))
            continue

        heading_match = HEADING_PATTERN.match(line)
        if heading_match:
            level = len(heading_match.group(1))
            heading_raw = heading_match.group(2).strip()
            plain_heading = re.sub(r"`([^`]*)`", r"\1", heading_raw)
            plain_heading = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", plain_heading)
            slug = unique_slug(heading_raw)
            heading_html = render_inline_markdown(heading_raw, source_md, current_site_path, repo_root, repo_to_site)
            if level == 1 and not found_title:
                title = plain_heading
                found_title = True
            anchor_html = ""
            if level in (2, 3):
                toc.append((level, plain_heading, slug))
                anchor_html = (
                    f'<a class="heading-anchor" href="#{html.escape(slug, quote=True)}" '
                    f'aria-label="Copy link to section">{svg_icon("link")}</a>'
                )
            blocks.append(f'<h{level} id="{html.escape(slug, quote=True)}">{heading_html}{anchor_html}</h{level}>')
            idx += 1
            continue

        if HR_PATTERN.fullmatch(stripped):
            blocks.append("<hr>")
            idx += 1
            continue

        if stripped.startswith(">"):
            quote_lines: list[str] = []
            while idx < len(lines) and lines[idx].strip().startswith(">"):
                raw_q = lines[idx].lstrip()[1:]
                if raw_q.startswith(" "):
                    raw_q = raw_q[1:]
                quote_lines.append(raw_q)
                idx += 1
            first_q = quote_lines[0].strip() if quote_lines else ""
            alert_match = ALERT_PATTERN.match(first_q)
            if alert_match:
                alert_kind = alert_match.group(1).lower()
                inner_lines = ([alert_match.group(2)] if alert_match.group(2) else []) + quote_lines[1:]
                inner_html, _, _, _ = convert_markdown_to_html(
                    "\n".join(inner_lines), source_md, current_site_path, repo_root, repo_to_site, locale, slug_counts
                )
                blocks.append(
                    f'<div class="alert alert-{alert_kind}">'
                    f'<div class="alert-title">{svg_icon(alert_kind)}<span>{alert_kind.upper()}</span></div>'
                    f"{inner_html}</div>"
                )
            else:
                inner_html, _, _, _ = convert_markdown_to_html(
                    "\n".join(quote_lines), source_md, current_site_path, repo_root, repo_to_site, locale, slug_counts
                )
                blocks.append(f"<blockquote>{inner_html}</blockquote>")
            continue

        if "|" in line and idx + 1 < len(lines):
            header_cells = split_table_row(line)
            sep_cells = split_table_row(lines[idx + 1])
            if _is_valid_table_sep(header_cells, sep_cells):
                alignments: list[str] = []
                for cell in sep_cells:
                    c = cell.strip()
                    if c.startswith(":") and c.endswith(":"):
                        alignments.append("center")
                    elif c.endswith(":"):
                        alignments.append("right")
                    else:
                        alignments.append("left")
                thead_parts = []
                for col_idx, cell in enumerate(header_cells):
                    align = alignments[col_idx] if col_idx < len(alignments) else "left"
                    rendered = render_inline_markdown(cell, source_md, current_site_path, repo_root, repo_to_site)
                    thead_parts.append(f'<th style="text-align:{align}">{rendered}</th>')
                idx += 2
                tbody_rows = []
                while idx < len(lines) and lines[idx].strip() and "|" in lines[idx]:
                    row_cells = split_table_row(lines[idx])
                    td_parts = []
                    for col_idx, cell in enumerate(row_cells):
                        align = alignments[col_idx] if col_idx < len(alignments) else "left"
                        rendered = render_inline_markdown(cell, source_md, current_site_path, repo_root, repo_to_site)
                        td_parts.append(f'<td style="text-align:{align}">{rendered}</td>')
                    tbody_rows.append("<tr>" + "".join(td_parts) + "</tr>")
                    idx += 1
                blocks.append(
                    '<div class="table-wrap"><table>'
                    f'<thead><tr>{"".join(thead_parts)}</tr></thead>'
                    f'<tbody>{"".join(tbody_rows)}</tbody>'
                    "</table></div>"
                )
                continue

        ul_match = UNORDERED_LIST_PATTERN.match(stripped)
        ol_match = ORDERED_LIST_PATTERN.match(stripped)
        if ul_match or ol_match:
            tag = "ul" if ul_match else "ol"
            items: list[str] = []
            while idx < len(lines):
                curr = lines[idx].strip()
                item_match = UNORDERED_LIST_PATTERN.match(curr) if tag == "ul" else ORDERED_LIST_PATTERN.match(curr)
                if not item_match:
                    break
                items.append(
                    "<li>"
                    + render_inline_markdown(item_match.group(1), source_md, current_site_path, repo_root, repo_to_site)
                    + "</li>"
                )
                idx += 1
            blocks.append(f"<{tag}>{''.join(items)}</{tag}>")
            continue

        para_lines: list[str] = []
        while idx < len(lines):
            curr = lines[idx]
            curr_stripped = curr.strip()
            if (
                not curr_stripped
                or FENCE_PATTERN.match(curr)
                or HEADING_PATTERN.match(curr)
                or curr_stripped.startswith(">")
                or UNORDERED_LIST_PATTERN.match(curr_stripped)
                or ORDERED_LIST_PATTERN.match(curr_stripped)
                or HR_PATTERN.fullmatch(curr_stripped)
                or HTML_COMMENT_PATTERN.fullmatch(curr_stripped)
            ):
                break
            if "|" in curr and idx + 1 < len(lines):
                next_hdr = split_table_row(curr)
                next_sep = split_table_row(lines[idx + 1])
                if _is_valid_table_sep(next_hdr, next_sep):
                    break
            para_lines.append(curr_stripped)
            idx += 1
        joined = " ".join(para_lines)
        is_badge_row = bool(BADGE_ROW_PATTERN.fullmatch(joined))
        if not summary and joined and not is_badge_row:
            clean_summary = re.sub(r"`([^`]*)`", r"\1", joined)
            clean_summary = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", clean_summary)
            summary = clean_summary[:180]
        cls_attr = ' class="badge-row"' if is_badge_row else ""
        blocks.append(
            f"<p{cls_attr}>"
            + render_inline_markdown(joined, source_md, current_site_path, repo_root, repo_to_site)
            + "</p>"
        )

    return title, "\n".join(blocks), toc, summary
