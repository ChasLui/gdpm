from __future__ import annotations

import html
import posixpath
import urllib.parse
from pathlib import Path

import pages_i18n
from pages.markdown import GITHUB_REPO_URL, render_code_block, svg_icon

SCHEMA_CLI_FLAG_ALIASES = {"godot-lock": "lock"}


def locale_site_path(base_rel_path: str, locale: str) -> str:
    return base_rel_path if locale == "en" else f"{locale}/{base_rel_path}"


def root_prefix_for(site_rel_path: str) -> str:
    parent = posixpath.dirname(site_rel_path)
    if not parent or parent == ".":
        return ""
    depth = len([segment for segment in parent.split("/") if segment])
    return "../" * depth


def base_path_prefix(base_url: str) -> str:
    parsed = urllib.parse.urlparse(base_url.rstrip("/"))
    path = parsed.path.rstrip("/")
    return f"{path}/" if path else "/"


def build_sidebar_html(
    map_entries: list[tuple[str, str, str]],
    display_titles: dict[str, str],
    current_site_path: str,
    prefix: str,
    locale: str = "en",
) -> str:
    sections: dict[str, list[tuple[str, str]]] = {
        "Portal": [
            (pages_i18n.t(locale, "nav_home"), locale_site_path("index.html", locale)),
            (pages_i18n.t(locale, "nav_playground"), locale_site_path("playground/index.html", locale)),
            (pages_i18n.t(locale, "errors_title"), locale_site_path("errors/index.html", locale)),
            (pages_i18n.t(locale, "schemas_title"), locale_site_path("schemas/index.html", locale)),
        ]
    }
    for repo_rel, base_site_rel, category in map_entries:
        localized_site_rel = locale_site_path(base_site_rel, locale)
        label = display_titles.get(base_site_rel, Path(repo_rel).stem)
        sections.setdefault(category, []).append((label, localized_site_rel))

    parts: list[str] = ['<aside class="sidebar" id="sidebar" aria-label="Documentation navigation">']
    for section_title, items in sections.items():
        localized_section = pages_i18n.cat_label(locale, section_title)
        parts.append(
            f'<div class="sidebar-head"><p class="rail-title">{html.escape(localized_section)}</p>'
            f'<span class="sidebar-count">{len(items)}</span></div><ul>'
        )
        for label, target_site_path in items:
            active = ' class="active"' if target_site_path == current_site_path else ""
            parts.append(f'<li><a href="{html.escape(prefix + target_site_path, quote=True)}"{active}>{html.escape(label)}</a></li>')
        parts.append("</ul>")
    parts.append("</aside>")
    return "".join(parts)


def render_page_shell(
    title: str,
    body_html: str,
    site_rel_path: str,
    base_url: str,
    map_entries: list[tuple[str, str, str]],
    display_titles: dict[str, str],
    toc: list[tuple[int, str, str]] | None = None,
    description: str = "",
    full_width: bool = False,
    category: str = "",
    source_repo_rel: str = "",
    reading_minutes: int = 0,
    prev_page: tuple[str, str] | None = None,
    next_page: tuple[str, str] | None = None,
    extra_head_html: str = "",
    extra_scripts_html: str = "",
    locale: str = "en",
    base_rel_path: str | None = None,
    root_prefix_override: str | None = None,
) -> str:
    prefix = root_prefix_override if root_prefix_override is not None else root_prefix_for(site_rel_path)
    logical_rel = base_rel_path or site_rel_path
    en_site_rel = locale_site_path(logical_rel, "en")
    zh_site_rel = locale_site_path(logical_rel, "zh-CN")
    canonical_path = "" if site_rel_path == "index.html" else site_rel_path
    canonical_url = f"{base_url.rstrip('/')}/{canonical_path}"
    en_url = f"{base_url.rstrip('/')}/{'' if en_site_rel == 'index.html' else en_site_rel}"
    zh_url = f"{base_url.rstrip('/')}/{zh_site_rel}"
    desc = description or pages_i18n.t(locale, "site_desc")
    nav_items = (
        (pages_i18n.t(locale, "nav_overview"), locale_site_path("overview.html", locale)),
        (pages_i18n.t(locale, "nav_docs"), locale_site_path("docs/index.html", locale)),
        (pages_i18n.t(locale, "nav_playground"), locale_site_path("playground/index.html", locale)),
        (pages_i18n.t(locale, "nav_errors"), locale_site_path("errors/index.html", locale)),
        (pages_i18n.t(locale, "nav_schemas"), locale_site_path("schemas/index.html", locale)),
        (pages_i18n.t(locale, "nav_skill"), locale_site_path("skills/gdpm/index.html", locale)),
    )
    nav_html = "".join(
        f'<a href="{html.escape(prefix + path, quote=True)}" class="{"active" if path == site_rel_path else ""}">{html.escape(label)}</a>'
        for label, path in nav_items
    )
    en_active = ' class="active" aria-current="page"' if locale == "en" else ""
    zh_active = ' class="active" aria-current="page"' if locale == "zh-CN" else ""
    lang_switch_html = (
        '<div class="lang-switch" role="group" aria-label="Language switcher">'
        f'<a href="{html.escape(prefix + en_site_rel, quote=True)}" data-lang="en"{en_active}>EN</a>'
        f'<a href="{html.escape(prefix + zh_site_rel, quote=True)}" data-lang="zh-CN"{zh_active}>简中</a>'
        "</div>"
    )
    layout_class = "layout full-width" if full_width else "layout"
    sidebar_html = "" if full_width else build_sidebar_html(map_entries, display_titles, site_rel_path, prefix, locale)
    progress_html = "" if full_width else '<div class="read-progress" id="read-progress" aria-hidden="true"></div>'
    toc_html = ""
    if not full_width:
        if toc:
            toc_items = "".join(
                f'<li class="level-{level}"><a href="#{html.escape(slug, quote=True)}">{html.escape(label)}</a></li>'
                for level, label, slug in toc
            )
            toc_label = html.escape(pages_i18n.t(locale, "on_this_page"))
            toc_html = f'<nav class="toc" aria-label="{toc_label}"><p class="rail-title">{toc_label}</p><ul>{toc_items}</ul></nav>'
        else:
            res_label = html.escape(pages_i18n.t(locale, "resources"))
            llms_file = "llms-zh.txt" if locale == "zh-CN" else "llms.txt"
            toc_html = (
                f'<nav class="toc" aria-label="{res_label}"><p class="rail-title">{res_label}</p><ul>'
                f'<li><a href="{html.escape(prefix, quote=True)}{llms_file}">{llms_file}</a></li>'
                f'<li><a href="{html.escape(prefix, quote=True)}api/ssot.json">api/ssot.json</a></li>'
                f'<li><a href="{GITHUB_REPO_URL}" target="_blank" rel="noopener noreferrer">GitHub</a></li>'
                "</ul></nav>"
            )

    meta_bar_html = ""
    if not full_width and logical_rel != "index.html":
        crumbs = [
            f'<a href="{html.escape(prefix + locale_site_path("index.html", locale), quote=True)}">'
            f'{html.escape(pages_i18n.t(locale, "nav_home"))}</a>'
        ]
        if category:
            crumbs.append(f"<span>/</span><span>{html.escape(pages_i18n.cat_label(locale, category))}</span>")
        crumbs.append(f"<span>/</span><span>{html.escape(display_titles.get(logical_rel, title))}</span>")
        right_parts: list[str] = []
        if reading_minutes > 0:
            right_parts.append(f"<span>{html.escape(pages_i18n.t(locale, 'min_read', minutes=reading_minutes))}</span>")
        if source_repo_rel:
            right_parts.append(
                f'<a href="{GITHUB_REPO_URL}/blob/main/{html.escape(source_repo_rel, quote=True)}" target="_blank" rel="noopener noreferrer">'
                f'<span>{html.escape(pages_i18n.t(locale, "view_source"))}</span>{svg_icon("external")}</a>'
            )
        meta_bar_html = (
            f'<div class="meta-bar"><nav class="breadcrumbs" aria-label="Breadcrumb">{" ".join(crumbs)}</nav>'
            f'<div class="meta-right">{"".join(right_parts)}</div></div>'
        )

    pager_html = ""
    if prev_page or next_page:
        links: list[str] = []
        if prev_page:
            links.append(
                f'<a class="prev" href="{html.escape(prefix + prev_page[1], quote=True)}">'
                f'<small>{svg_icon("arrow-left")}<span>{html.escape(pages_i18n.t(locale, "previous"))}</span></small>'
                f"<strong>{html.escape(prev_page[0])}</strong></a>"
            )
        if next_page:
            links.append(
                f'<a class="next" href="{html.escape(prefix + next_page[1], quote=True)}">'
                f'<small><span>{html.escape(pages_i18n.t(locale, "next"))}</span>{svg_icon("arrow-right")}</small>'
                f"<strong>{html.escape(next_page[0])}</strong></a>"
            )
        pager_html = f'<nav class="pager" aria-label="Page pagination">{"".join(links)}</nav>'

    cat_buttons = "".join(
        f'<button type="button" class="cat-chip{" active" if val == "all" else ""}" data-cat="{val}">{html.escape(pages_i18n.t(locale, label_key))}</button>'
        for val, label_key in (
            ("all", "cat_all"),
            ("Specifications", "cat_specs"),
            ("Error Code", "cat_errors"),
            ("CLI Command", "cat_cli"),
            ("MCP Tool", "cat_mcp"),
            ("ADRs", "cat_adrs"),
            ("Agent Skill", "cat_skill"),
        )
    )
    search_index_rel = locale_site_path("search-index.json", locale)
    alternates_html = (
        f'<link rel="alternate" hreflang="en" href="{html.escape(en_url, quote=True)}">\n'
        f'  <link rel="alternate" hreflang="zh-CN" href="{html.escape(zh_url, quote=True)}">\n'
        f'  <link rel="alternate" hreflang="x-default" href="{html.escape(en_url, quote=True)}">'
    )

    escaped_prefix = html.escape(prefix, quote=True)
    return f"""<!DOCTYPE html>
<html lang="{locale}">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>{html.escape(title)} · gdpm</title>
  <meta name="description" content="{html.escape(desc, quote=True)}">
  <meta property="og:title" content="{html.escape(title, quote=True)} · gdpm">
  <meta property="og:description" content="{html.escape(desc, quote=True)}">
  <meta property="og:type" content="website">
  <meta property="og:url" content="{html.escape(canonical_url, quote=True)}">
  <link rel="canonical" href="{html.escape(canonical_url, quote=True)}">
  {alternates_html}
  <link rel="icon" type="image/svg+xml" href="{escaped_prefix}assets/favicon.svg">
  <link rel="preconnect" href="https://fonts.googleapis.com">
  <link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>
  <link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=JetBrains+Mono:wght@400;500;600&family=Schibsted+Grotesk:wght@400;500;600;700;800&display=swap">
  <link rel="stylesheet" href="{escaped_prefix}assets/site.css">
  {extra_head_html}
</head>
<body data-root-prefix="{escaped_prefix}" data-lang="{locale}" data-search-index="{html.escape(search_index_rel, quote=True)}" data-label-dark="{html.escape(pages_i18n.t(locale, 'theme_dark'), quote=True)}" data-label-light="{html.escape(pages_i18n.t(locale, 'theme_light'), quote=True)}" data-label-copied="{html.escape(pages_i18n.t(locale, 'copied'), quote=True)}" data-label-failed="{html.escape(pages_i18n.t(locale, 'copy_failed'), quote=True)}" data-label-empty="{html.escape(pages_i18n.t(locale, 'search_empty'), quote=True)}">
  <a class="skip-link" href="#main-content">{html.escape(pages_i18n.t(locale, "skip_to_content"))}</a>
  <header class="topbar">
    <div class="brand-group">
      <button type="button" class="btn menu-toggle" id="menu-toggle" aria-label="{html.escape(pages_i18n.t(locale, 'toggle_nav'), quote=True)}" aria-expanded="false">{svg_icon("menu")}</button>
      <a class="brand" href="{html.escape(prefix + locale_site_path('index.html', locale), quote=True)}"><img src="{escaped_prefix}assets/favicon.svg" alt="gdpm logo"><span>gdpm</span></a>
    </div>
    <nav class="top-links" aria-label="Primary">{nav_html}</nav>
    <div class="top-actions">
      {lang_switch_html}
      <button type="button" class="btn" id="search-open" aria-label="{html.escape(pages_i18n.t(locale, 'search_open_aria'), quote=True)}">{svg_icon("search")}<span>{html.escape(pages_i18n.t(locale, "search"))}</span><kbd>/</kbd></button>
      <button type="button" class="btn btn-quiet" id="theme-toggle" aria-label="{html.escape(pages_i18n.t(locale, 'theme_dark'), quote=True)}"><span class="theme-label">{html.escape(pages_i18n.t(locale, "theme_dark"))}</span></button>
      <a class="btn btn-quiet" href="{GITHUB_REPO_URL}" target="_blank" rel="noopener noreferrer">GitHub{svg_icon("external")}</a>
    </div>
  </header>
  {progress_html}
  <div class="{layout_class}">
    {sidebar_html}
    <main class="content" id="main-content">
      {meta_bar_html}
      <article class="doc-body">{body_html}</article>
      {pager_html}
    </main>
    {toc_html}
  </div>
  <footer class="footer">
    <div class="footer-inner">
      <span>{html.escape(pages_i18n.t(locale, "site_tagline"))}</span>
      <div class="footer-links">
        <a href="{escaped_prefix}{'llms-zh.txt' if locale == 'zh-CN' else 'llms.txt'}">{'llms-zh.txt' if locale == 'zh-CN' else 'llms.txt'}</a>
        <a href="{escaped_prefix}api/ssot.json">api/ssot.json</a>
        <a href="{html.escape(prefix + locale_site_path('schemas/index.html', locale), quote=True)}">{html.escape(pages_i18n.t(locale, "nav_schemas"))}</a>
        <a href="{html.escape(prefix + locale_site_path('errors/index.html', locale), quote=True)}">{html.escape(pages_i18n.t(locale, "nav_errors"))}</a>
        <a href="{escaped_prefix}LICENSE">{html.escape(pages_i18n.t(locale, "license"))}</a>
      </div>
    </div>
  </footer>
  <div class="search-backdrop" id="search-backdrop" role="dialog" aria-modal="true" aria-label="{html.escape(pages_i18n.t(locale, 'search_dialog_aria'), quote=True)}">
    <div class="search-modal">
      <div class="search-head">
        {svg_icon("search")}
        <input class="input" id="search-input" type="search" placeholder="{html.escape(pages_i18n.t(locale, 'search_placeholder'), quote=True)}">
        <button type="button" class="btn btn-quiet" id="search-close" aria-label="{html.escape(pages_i18n.t(locale, 'search_close_aria'), quote=True)}"><kbd>Esc</kbd></button>
      </div>
      <div class="search-cats">{cat_buttons}</div>
      <div class="search-results" id="search-results"></div>
      <div class="search-foot"><span>{html.escape(pages_i18n.t(locale, "search_hint_nav"))}</span><span>{html.escape(pages_i18n.t(locale, "search_hint_open"))}</span></div>
    </div>
  </div>
  <script src="{escaped_prefix}assets/site.js" defer></script>
  {extra_scripts_html}
</body>
</html>
"""


def render_landing_body(ssot: dict[str, object], locale: str = "en") -> str:
    inv = ssot["invariants"]
    assert isinstance(inv, dict)
    is_zh = locale == "zh-CN"
    surfaces = [
        ("cli", "原生 CLI" if is_zh else "Native CLI", "零运行时 C++20 单文件二进制" if is_zh else "Zero-runtime C++20 single binary", "bash", "gdpm init\ngdpm search --tag 3d --json\ngdpm add beehave --json\ngdpm ci-install\ngdpm store verify --json"),
        ("gdx", "gdx 运行器" if is_zh else "gdx Runner", "三级临时工具执行器" if is_zh else "3-tier ephemeral tool execution", "bash", "gdx --version\ngdx gdpm-fmt -- --check addons/my_game"),
        ("mcp", "MCP 服务端" if is_zh else "MCP Server", "stdio JSON-RPC 2.0 · 默认 --read-only" if is_zh else "stdio JSON-RPC 2.0 · --read-only default", "bash", "python3 scripts/gdpm_mcp_launcher.py --project . --read-only"),
        ("python", "Python SDK", "基于 7 导出 libgdpm_core C ABI 的 ctypes" if is_zh else "ctypes over 7-export libgdpm_core C ABI", "python", 'from gdpm import GdpmClient\nclient = GdpmClient()\nplan = client.plan_install(".")\nprint(plan)'),
        ("nodejs", "Node.js SDK", "面向原生内核 / CLI 的 ESM 封装" if is_zh else "ESM wrapper over native core / CLI", "ts", 'import { GdpmClient } from "./bindings/nodejs/index.mjs";\nconst client = new GdpmClient();\nconst result = await client.validateMany(["godot.json"]);'),
        ("rust", "Rust Crate", "安全 FFI 封装 (bindings/rust/)" if is_zh else "Safe FFI wrapper (bindings/rust/)", "rust", 'use gdpm::GdpmClient;\nlet client = GdpmClient::new()?;\nlet status = client.validate_many(&["godot.json"])?;'),
        ("go", "Go Module", "cgo + wazero 双后端 (bindings/go/)" if is_zh else "cgo + wazero dual backend (bindings/go/)", "go", 'client, err := gdpm.NewClient()\nplan, err := client.PlanInstall(".")'),
        ("csharp", "C# .NET 10", "面向 Godot_mono 的 P/Invoke 绑定" if is_zh else "P/Invoke bindings for Godot_mono", "csharp", 'using Gdpm.Bindings;\nusing var client = new GdpmClient();\nvar outJson = client.ExportPrepare(checkOnly: true);'),
        ("gdext", "GDExtension", "进程内 C++20 插件桥接" if is_zh else "In-process C++20 addon bridge", "ini", '[configuration]\nentry_symbol = "gdpm_library_init"\ncompatibility_minimum = "4.7"'),
        ("wasm", "WASM / OPFS", "浏览器 VFS + OPFS 与沙箱编译目标" if is_zh else "Browser VFS + OPFS & sandboxed core target", "bash", "python3 scripts/build_wasm.py --out build/wasm\nnode tests/test_wasm_runtime.mjs build/wasm"),
        ("gdscript", "纯 GDScript" if is_zh else "Pure GDScript", "零二进制 Godot 4.7.2 兜底实现" if is_zh else "Zero-binary Godot 4.7.2 fallback", "bash", "godot --headless --script addons/gdpm/cli.gd -- --help"),
        ("docker", "Docker OCI", "非 root 多阶段 slim 与 Godot CI 镜像" if is_zh else "Non-root multi-stage slim & Godot CI images", "bash", "docker build -f docker/slim.Dockerfile -t gdpm:slim .\ndocker run --rm gdpm:slim --version"),
    ]
    nav_buttons = "".join(
        f'<button type="button" class="surface-btn{" active" if idx == 0 else ""}" '
        f'role="tab" aria-selected="{"true" if idx == 0 else "false"}" data-surface="{key}">'
        f"<span>{html.escape(label)}</span></button>"
        for idx, (key, label, _layer, _lang, _code) in enumerate(surfaces)
    )
    panels = "".join(
        f'<div class="surface-panel{" active" if idx == 0 else ""}" data-panel="{key}">'
        f'<div class="surface-meta"><strong>{html.escape(label)}</strong>'
        f'<span class="surface-layer">{html.escape(layer)}</span></div>'
        f"{render_code_block(code, lang, locale)}</div>"
        for idx, (key, label, layer, lang, code) in enumerate(surfaces)
    )

    verify_cmd = "python3 scripts/verify_local.py"
    prefix = "../" if locale != "en" else ""
    copy_txt = html.escape(pages_i18n.t(locale, "copy"))
    return f"""
<section class="masthead">
  <div>
    <h1>gdpm &amp; gdx</h1>
    <p class="masthead-lead">{html.escape(pages_i18n.t(locale, "home_lead"))}</p>
    <div class="masthead-actions">
      <a class="btn btn-primary" href="playground/index.html"><span>{html.escape(pages_i18n.t(locale, "home_cta_playground"))}</span>{svg_icon("arrow-right")}</a>
      <a class="btn" href="docs/index.html">{html.escape(pages_i18n.t(locale, "home_cta_docs"))}</a>
      <a class="btn" href="errors/index.html">{html.escape(pages_i18n.t(locale, "home_cta_errors"))}</a>
      <a class="btn" href="schemas/index.html">{html.escape(pages_i18n.t(locale, "home_cta_schemas"))}</a>
    </div>
    <div class="cmd-strip">
      <code>{html.escape(verify_cmd)}</code>
      <button type="button" class="copy-btn" data-copy-text="{html.escape(verify_cmd, quote=True)}">{svg_icon("copy")}<span class="copy-label">{copy_txt}</span></button>
    </div>
  </div>
  <dl class="ledger" aria-label="{html.escape(pages_i18n.t(locale, 'ledger_aria'), quote=True)}">
    <div class="ledger-row"><dt>{html.escape(pages_i18n.t(locale, "ledger_core"))}</dt><dd>{html.escape(pages_i18n.t(locale, "ledger_core_val"))}</dd></div>
    <div class="ledger-row"><dt>{html.escape(pages_i18n.t(locale, "ledger_cabi"))}</dt><dd>{html.escape(pages_i18n.t(locale, "ledger_cabi_val", n=inv["c_abi_exports"]))}</dd></div>
    <div class="ledger-row"><dt>{html.escape(pages_i18n.t(locale, "ledger_schemas"))}</dt><dd>{html.escape(pages_i18n.t(locale, "ledger_schemas_val", n=inv["schemas"]))}</dd></div>
    <div class="ledger-row"><dt>{html.escape(pages_i18n.t(locale, "ledger_errors"))}</dt><dd>{html.escape(pages_i18n.t(locale, "ledger_errors_val", n=inv["error_codes"]))}</dd></div>
    <div class="ledger-row"><dt>{html.escape(pages_i18n.t(locale, "ledger_mcp"))}</dt><dd>{html.escape(pages_i18n.t(locale, "ledger_mcp_val", tools=inv["mcp_tools"], res=inv["mcp_resources"], prompts=inv["mcp_prompts"]))}</dd></div>
    <div class="ledger-row"><dt>{html.escape(pages_i18n.t(locale, "ledger_harnesses"))}</dt><dd>{html.escape(pages_i18n.t(locale, "ledger_harnesses_val", n=inv["harnesses"]))}</dd></div>
    <div class="ledger-row"><dt>{html.escape(pages_i18n.t(locale, "ledger_latency"))}</dt><dd>BM-01 ≤ 50ms · BM-02 ≤ 80ms</dd></div>
    <div class="ledger-row"><dt>{html.escape(pages_i18n.t(locale, "ledger_verify"))}</dt><dd>{html.escape(pages_i18n.t(locale, "ledger_verify_val", n=inv["tests"]))}</dd></div>
  </dl>
</section>

<section class="portal-section">
  <div class="section-head">
    <h2>{html.escape(pages_i18n.t(locale, "matrix_title"))}</h2>
    <p>{html.escape(pages_i18n.t(locale, "matrix_desc"))}</p>
  </div>
  <div class="surface-matrix" data-surface-matrix="entrypoints">
    <div class="surface-nav" role="tablist" aria-label="{html.escape(pages_i18n.t(locale, 'matrix_aria'), quote=True)}">{nav_buttons}</div>
    <div class="surface-pane">{panels}</div>
  </div>
</section>

<section class="portal-section">
  <div class="section-head">
    <h2>{html.escape(pages_i18n.t(locale, "roles_title"))}</h2>
    <p>{html.escape(pages_i18n.t(locale, "roles_desc"))}</p>
  </div>
  <div class="role-list">
    <div class="role-row">
      <h3>{pages_i18n.t(locale, "role_dev_title")}</h3>
      <p>{pages_i18n.t(locale, "role_dev_desc")}</p>
      <div class="role-links"><a href="docs/manifests-and-resolution.html">{pages_i18n.t(locale, "role_dev_l1")}</a><a href="docs/cli-and-ci.html">{pages_i18n.t(locale, "role_dev_l2")}</a><a href="docs/gdx-runner.html">{pages_i18n.t(locale, "role_dev_l3")}</a></div>
    </div>
    <div class="role-row">
      <h3>{pages_i18n.t(locale, "role_core_title")}</h3>
      <p>{pages_i18n.t(locale, "role_core_desc")}</p>
      <div class="role-links"><a href="docs/architecture.html">{pages_i18n.t(locale, "role_core_l1")}</a><a href="docs/storage-and-linking.html">{pages_i18n.t(locale, "role_core_l2")}</a><a href="docs/adr/0001-single-core-eleven-entrypoints.html">{pages_i18n.t(locale, "role_core_l3")}</a></div>
    </div>
    <div class="role-row">
      <h3>{pages_i18n.t(locale, "role_agent_title")}</h3>
      <p>{pages_i18n.t(locale, "role_agent_desc")}</p>
      <div class="role-links"><a href="docs/agent-integration.html">{pages_i18n.t(locale, "role_agent_l1")}</a><a href="skills/gdpm/index.html">{pages_i18n.t(locale, "role_agent_l2")}</a><a href="errors/index.html">{pages_i18n.t(locale, "role_agent_l3")}</a></div>
    </div>
    <div class="role-row">
      <h3>{pages_i18n.t(locale, "role_sec_title")}</h3>
      <p>{pages_i18n.t(locale, "role_sec_desc")}</p>
      <div class="role-links"><a href="docs/security-and-roadmap.html">{pages_i18n.t(locale, "role_sec_l1")}</a><a href="docs/testing-and-verification.html">{pages_i18n.t(locale, "role_sec_l2")}</a><a href="SECURITY.html">{pages_i18n.t(locale, "role_sec_l3")}</a></div>
    </div>
  </div>
</section>

<section class="portal-section">
  <div class="section-head">
    <h2>{html.escape(pages_i18n.t(locale, "machine_title"))}</h2>
    <p>{html.escape(pages_i18n.t(locale, "machine_desc"))}</p>
  </div>
  <div class="resource-strip">
    <a class="resource-link" href="{prefix}api/ssot.json"><strong>{html.escape(pages_i18n.t(locale, "res_ssot"))}</strong><span>api/ssot.json</span></a>
    <a class="resource-link" href="{locale_site_path('search-index.json', locale) if locale == 'en' else 'search-index.json'}"><strong>{html.escape(pages_i18n.t(locale, "res_search"))}</strong><span>{locale_site_path('search-index.json', locale)}</span></a>
    <a class="resource-link" href="{prefix}{'llms-zh.txt' if locale == 'zh-CN' else 'llms.txt'}"><strong>{html.escape(pages_i18n.t(locale, "res_llms"))}</strong><span>{'llms-zh.txt' if locale == 'zh-CN' else 'llms.txt'}</span></a>
    <a class="resource-link" href="schemas/index.html"><strong>{html.escape(pages_i18n.t(locale, "res_schemas"))}</strong><span>schemas/v1/</span></a>
    <a class="resource-link" href="docs/reference-matrix.html"><strong>{html.escape(pages_i18n.t(locale, "res_matrix"))}</strong><span>docs/reference-matrix.html</span></a>
  </div>
</section>
"""


def render_errors_body(ssot: dict[str, object], locale: str = "en") -> str:
    error_codes = ssot["error_codes"]
    assert isinstance(error_codes, list)
    safe_count = sum(1 for entry in error_codes if entry["safe_auto"])
    manual_count = len(error_codes) - safe_count
    exit_codes = sorted({int(entry["exit_code"]) for entry in error_codes})
    exit_options = "".join(
        f'<option value="{code}">{html.escape(pages_i18n.t(locale, "errors_exit_option", code=code))}</option>'
        for code in exit_codes
    )
    copy_txt = html.escape(pages_i18n.t(locale, "copy"))
    rows: list[str] = []
    for entry in error_codes:
        code = str(entry["code"])
        is_auto = "true" if entry["safe_auto"] else "false"
        badge_cls = "badge-ok" if entry["safe_auto"] else "badge-manual"
        badge_txt = "safe_auto" if entry["safe_auto"] else "manual"
        raw_cmd = str(entry["command"]) if entry["command"] else ""
        desc_text = (
            pages_i18n.ERROR_DESCRIPTIONS_ZH.get(code, str(entry["description"]))
            if locale == "zh-CN"
            else str(entry["description"])
        )
        if raw_cmd:
            cmd_html = (
                f'<span class="inline-cmd"><code>{html.escape(raw_cmd)}</code>'
                f'<button type="button" class="copy-btn" data-copy-text="{html.escape(raw_cmd, quote=True)}" '
                f'aria-label="Copy remediation command for {html.escape(code, quote=True)}">'
                f'{svg_icon("copy")}<span class="copy-label">{copy_txt}</span></button></span>'
            )
        else:
            cmd_html = "-"
        rows.append(
            f'<tr id="{html.escape(code, quote=True)}" data-auto="{is_auto}" data-exit="{entry["exit_code"]}">'
            f'<td><a class="err-code-link" href="#{html.escape(code, quote=True)}"><code>{html.escape(code)}</code></a></td>'
            f'<td>{entry["exit_code"]}</td>'
            f'<td><code>{html.escape(str(entry["action"]))}</code></td>'
            f'<td><span class="badge {badge_cls}">{badge_txt}</span></td>'
            f'<td>{html.escape(desc_text)}</td>'
            f"<td>{cmd_html}</td>"
            "</tr>"
        )
    return f"""
<h1>{html.escape(pages_i18n.t(locale, "errors_title"))}</h1>
<p>{pages_i18n.t(locale, "errors_lead")}</p>
<div class="summary-strip">
  <span><strong>{len(error_codes)}</strong>{html.escape(pages_i18n.t(locale, "errors_total"))}</span>
  <span><strong>{safe_count}</strong>safe_auto</span>
  <span><strong>{manual_count}</strong>manual</span>
  <span><strong>{len(exit_codes)}</strong>{html.escape(pages_i18n.t(locale, "errors_exit_codes"))} ({", ".join(str(c) for c in exit_codes)})</span>
</div>
<div class="filter-bar">
  <div class="seg-group" role="group" aria-label="Filter by remediation mode">
    <button type="button" class="seg-btn active" data-auto-filter="all">{html.escape(pages_i18n.t(locale, "cat_all"))}</button>
    <button type="button" class="seg-btn" data-auto-filter="true">safe_auto</button>
    <button type="button" class="seg-btn" data-auto-filter="false">manual</button>
  </div>
  <input class="input" id="error-filter-input" type="search" placeholder="{html.escape(pages_i18n.t(locale, 'errors_filter_placeholder'), quote=True)}">
  <select class="btn" id="error-filter-exit" aria-label="{html.escape(pages_i18n.t(locale, 'errors_filter_all_exits'), quote=True)}">
    <option value="all">{html.escape(pages_i18n.t(locale, "errors_filter_all_exits"))}</option>
    {exit_options}
  </select>
  <span class="badge" id="error-count">{len(error_codes)} / {len(error_codes)}</span>
</div>
<div class="table-wrap">
  <table id="error-table">
    <thead><tr><th>{html.escape(pages_i18n.t(locale, "errors_col_code"))}</th><th>{html.escape(pages_i18n.t(locale, "errors_col_exit"))}</th><th>{html.escape(pages_i18n.t(locale, "errors_col_action"))}</th><th>{html.escape(pages_i18n.t(locale, "errors_col_mode"))}</th><th>{html.escape(pages_i18n.t(locale, "errors_col_desc"))}</th><th>{html.escape(pages_i18n.t(locale, "errors_col_cmd"))}</th></tr></thead>
    <tbody>
      {"".join(rows)}
      <tr id="error-empty-row" style="display:none"><td colspan="6">{html.escape(pages_i18n.t(locale, "errors_empty"))} <button type="button" class="btn" id="error-reset" style="margin-left:0.5rem">{html.escape(pages_i18n.t(locale, "errors_reset"))}</button></td></tr>
    </tbody>
  </table>
</div>
"""


def render_schemas_body(ssot: dict[str, object], repo_root: Path, locale: str = "en", prefix: str = "../") -> str:
    schemas = ssot["schemas"]
    assert isinstance(schemas, list)
    items: list[str] = []
    for schema in schemas:
        filename = str(schema["filename"])
        target = str(schema["target"])
        cli_target = SCHEMA_CLI_FLAG_ALIASES.get(target, target)
        strict = not bool(schema["additional_properties"])
        strict_badge = (
            f'<span class="badge badge-strict">{html.escape(pages_i18n.t(locale, "schemas_strict"))}</span>'
            if strict
            else f'<span class="badge">{html.escape(pages_i18n.t(locale, "schemas_extensible"))}</span>'
        )
        req_html = " ".join(f"<code>{html.escape(str(field))}</code>" for field in schema["required"])
        validate_cmd = f"gdpm validate --schema {cli_target} <file.json> --json"
        raw_schema = (repo_root / "schemas" / "v1" / filename).read_text(encoding="utf-8")
        schema_id = str(schema["id"])
        schema_title = (
            pages_i18n.SCHEMA_TITLES_ZH.get(target, str(schema["title"]))
            if locale == "zh-CN"
            else str(schema["title"])
        )
        items.append(
            f'<section class="schema-item" id="{html.escape(target, quote=True)}">'
            f'<div class="schema-head"><h2>{html.escape(filename)}</h2>{strict_badge}</div>'
            f"<p>{html.escape(schema_title)}</p>"
            f'<div class="schema-meta">'
            f'<span><strong>$id:</strong> <code>{html.escape(schema_id)}</code></span>'
            f'<button type="button" class="copy-btn" data-copy-text="{html.escape(schema_id, quote=True)}">{svg_icon("copy")}<span class="copy-label">{html.escape(pages_i18n.t(locale, "schemas_copy_id"))}</span></button>'
            "</div>"
            f'<div class="schema-req"><strong>{html.escape(pages_i18n.t(locale, "schemas_required"))}</strong> {req_html}</div>'
            f'<div class="schema-actions">'
            f'<a class="btn btn-primary" href="{html.escape(prefix, quote=True)}schemas/v1/{html.escape(filename, quote=True)}">{svg_icon("download")}<span>{html.escape(pages_i18n.t(locale, "schemas_download"))}</span></a>'
            f'<button type="button" class="btn" data-copy-text="{html.escape(validate_cmd, quote=True)}">{svg_icon("copy")}<span class="copy-label">{html.escape(pages_i18n.t(locale, "schemas_copy_cmd"))}</span></button>'
            "</div>"
            f'<details class="schema-viewer"><summary>{html.escape(pages_i18n.t(locale, "schemas_inspect"))}</summary>{render_code_block(raw_schema, "json", locale)}</details>'
            "</section>"
        )
    return f"""
<h1>{html.escape(pages_i18n.t(locale, "schemas_title"))}</h1>
<p>{pages_i18n.t(locale, "schemas_lead")}</p>
<div class="schema-list">{"".join(items)}</div>
"""


def render_playground_body(ssot: dict[str, object], locale: str = "en", prefix: str = "../") -> str:
    inv = ssot["invariants"]
    assert isinstance(inv, dict)
    worker_url = "./worker.js" if locale == "en" else f"{prefix}playground/worker.js"
    return f"""
<div class="pg-wrap" id="pg-root" data-worker-url="{html.escape(worker_url, quote=True)}">
  <header class="pg-header">
    <div>
      <h1>{html.escape(pages_i18n.t(locale, "pg_title"))}</h1>
      <p>{pages_i18n.t(locale, "pg_lead")}</p>
    </div>
    <div class="pg-status-row">
      <span class="pg-status-badge" id="pg-status" data-state="loading" role="status" aria-live="polite">
        <span class="pg-status-dot" aria-hidden="true"></span>
        <span id="pg-status-text">{html.escape(pages_i18n.t(locale, "pg_status_init"))}</span>
      </span>
      <span class="pg-status-badge" id="pg-vfs-status" data-state="loading">
        <span class="pg-status-dot" aria-hidden="true"></span>
        <span id="pg-vfs-status-text">{html.escape(pages_i18n.t(locale, "pg_vfs_probing"))}</span>
      </span>
      <a class="btn btn-quiet" href="../errors/index.html">{html.escape(pages_i18n.t(locale, "home_cta_errors"))}</a>
    </div>
  </header>

  <div class="pg-toolbar">
    <div class="pg-field">
      <label for="pg-scenario">{html.escape(pages_i18n.t(locale, "pg_scenario"))}</label>
      <select class="pg-select" id="pg-scenario"></select>
    </div>
    <div class="pg-field">
      <label for="pg-host-godot">{html.escape(pages_i18n.t(locale, "pg_host_godot"))}</label>
      <input class="pg-select" id="pg-host-godot" type="text" value="4.7.2" size="7" aria-label="{html.escape(pages_i18n.t(locale, 'pg_host_godot'), quote=True)}">
    </div>
    <div class="pg-field">
      <label for="pg-host-flavor">{html.escape(pages_i18n.t(locale, "pg_flavor"))}</label>
      <select class="pg-select" id="pg-host-flavor">
        <option value="standard">standard</option>
        <option value="mono">mono</option>
      </select>
    </div>
    <div class="pg-field">
      <label for="pg-vfs-backend">{html.escape(pages_i18n.t(locale, "pg_vfs"))}</label>
      <select class="pg-select" id="pg-vfs-backend">
        <option value="opfs">{html.escape(pages_i18n.t(locale, "pg_vfs_opfs"))}</option>
        <option value="memfs">{html.escape(pages_i18n.t(locale, "pg_vfs_memfs"))}</option>
      </select>
    </div>
    <div class="pg-toolbar-spacer"></div>
    <button type="button" class="pg-mini-btn" id="pg-vfs-sync">{html.escape(pages_i18n.t(locale, "pg_sync_opfs"))}</button>
    <button type="button" class="pg-mini-btn" id="pg-vfs-clear">{html.escape(pages_i18n.t(locale, "pg_clear_opfs"))}</button>
    <button type="button" class="pg-mini-btn" id="pg-tamper-cas">{html.escape(pages_i18n.t(locale, "pg_tamper"))}</button>
    <button type="button" class="pg-mini-btn" id="pg-share">{html.escape(pages_i18n.t(locale, "pg_share"))}</button>
    <button type="button" class="pg-mini-btn" id="pg-reset">{html.escape(pages_i18n.t(locale, "pg_reset"))}</button>
  </div>

  <div class="pg-banner" id="pg-banner" role="alert"></div>

  <section class="pg-grid" aria-label="Interactive WASM workbench">
    <div class="pg-panel pg-files-panel">
      <div class="pg-panel-head">
        <p class="pg-panel-title">{html.escape(pages_i18n.t(locale, "pg_files_title"))}</p>
        <div class="pg-panel-actions">
          <button type="button" class="pg-mini-btn" id="pg-new-file">{html.escape(pages_i18n.t(locale, "pg_new_file"))}</button>
        </div>
      </div>
      <div class="pg-file-tree" id="pg-file-tree"></div>
    </div>

    <div class="pg-panel">
      <div class="pg-panel-head">
        <p class="pg-panel-title">{html.escape(pages_i18n.t(locale, "pg_editor_title"))}</p>
        <div class="pg-panel-actions">
          <button type="button" class="pg-mini-btn" id="pg-save-file">{html.escape(pages_i18n.t(locale, "pg_save"))}</button>
          <button type="button" class="pg-mini-btn" id="pg-delete-file">{html.escape(pages_i18n.t(locale, "pg_delete"))}</button>
        </div>
      </div>
      <div class="pg-editor-meta">
        <span id="pg-editor-path">/workspace/godot.json</span>
        <span id="pg-editor-size">0B</span>
      </div>
      <textarea class="pg-textarea" id="pg-editor" spellcheck="false" aria-label="{html.escape(pages_i18n.t(locale, 'pg_editor_title'), quote=True)}"></textarea>
    </div>

    <div class="pg-panel">
      <div class="pg-panel-head">
        <p class="pg-panel-title">{html.escape(pages_i18n.t(locale, "pg_output_title"))}</p>
        <div class="pg-tab-bar" role="tablist" aria-label="Output views">
          <button type="button" class="pg-tab active" data-pg-tab="summary" role="tab" aria-selected="true">{html.escape(pages_i18n.t(locale, "pg_tab_summary"))}</button>
          <button type="button" class="pg-tab" data-pg-tab="json" role="tab" aria-selected="false">{html.escape(pages_i18n.t(locale, "pg_tab_json"))}</button>
          <button type="button" class="pg-tab" data-pg-tab="history" role="tab" aria-selected="false">{html.escape(pages_i18n.t(locale, "pg_tab_history"))}</button>
          <button type="button" class="pg-tab" data-pg-tab="vfs" role="tab" aria-selected="false">{html.escape(pages_i18n.t(locale, "pg_tab_vfs"))}</button>
        </div>
      </div>
      <div class="pg-output-meta" id="pg-output-meta">
        <span class="badge">{html.escape(pages_i18n.t(locale, "pg_waiting"))}</span>
      </div>
      <div class="pg-out-pane active" role="tabpanel" data-pg-pane="summary" id="pg-summary-output"></div>
      <div class="pg-out-pane" role="tabpanel" data-pg-pane="json">
        <div style="display:flex;justify-content:flex-end;margin-bottom:0.5rem">
          <button type="button" class="pg-mini-btn" id="pg-copy-json">{html.escape(pages_i18n.t(locale, "pg_copy_json"))}</button>
        </div>
        <pre class="pg-json-pre" id="pg-json-output"></pre>
      </div>
      <div class="pg-out-pane" role="tabpanel" data-pg-pane="history" id="pg-history-output"></div>
      <div class="pg-out-pane" role="tabpanel" data-pg-pane="vfs" id="pg-vfs-output"></div>
    </div>
  </section>

  <section class="pg-cmd-bar" aria-label="Command runner">
    <div class="pg-cmd-row">
      <input class="pg-cmd-input" id="pg-cmd-input" type="text" value="gdpm install" spellcheck="false" aria-label="gdpm or gdx command">
      <button type="button" class="btn btn-primary" id="pg-run-btn">{html.escape(pages_i18n.t(locale, "pg_run"))}</button>
      <button type="button" class="btn" id="pg-mode-toggle">{html.escape(pages_i18n.t(locale, "pg_raw_json"))}</button>
    </div>
    <div class="pg-quick-cmds" id="pg-quick-cmds"></div>
    <div class="pg-raw-wrap" id="pg-raw-wrap">
      <textarea class="pg-raw-json" id="pg-raw-json" spellcheck="false" aria-label="Raw JSON request payload"></textarea>
    </div>
  </section>

  <section class="pg-notes-section" aria-label="Sandbox notes">
    <h2>{html.escape(pages_i18n.t(locale, "pg_notes_title"))}</h2>
    <div class="pg-notes">
      <div class="pg-note-item">
        <h3>{html.escape(pages_i18n.t(locale, "pg_note1_title"))}</h3>
        <p>{pages_i18n.t(locale, "pg_note1_body", schemas=inv["schemas"], errors=inv["error_codes"])}</p>
      </div>
      <div class="pg-note-item">
        <h3>{html.escape(pages_i18n.t(locale, "pg_note2_title"))}</h3>
        <p>{pages_i18n.t(locale, "pg_note2_body")}</p>
      </div>
      <div class="pg-note-item">
        <h3>{html.escape(pages_i18n.t(locale, "pg_note3_title"))}</h3>
        <p>{pages_i18n.t(locale, "pg_note3_body")}</p>
      </div>
    </div>
  </section>
</div>
"""


def render_404_body(locale: str = "en", prefix: str = "") -> str:
    escaped_prefix = html.escape(prefix, quote=True)
    home_rel = locale_site_path("index.html", locale)
    docs_rel = locale_site_path("docs/index.html", locale)
    err_rel = locale_site_path("errors/index.html", locale)
    return f"""
<section class="not-found">
  <h1>{html.escape(pages_i18n.t(locale, "not_found_title"))}</h1>
  <p>{html.escape(pages_i18n.t(locale, "not_found_body"))}</p>
  <div class="masthead-actions">
    <a class="btn btn-primary" href="{escaped_prefix}{home_rel}">{html.escape(pages_i18n.t(locale, "not_found_home"))}</a>
    <a class="btn" href="{escaped_prefix}{docs_rel}">{html.escape(pages_i18n.t(locale, "home_cta_docs"))}</a>
    <a class="btn" href="{escaped_prefix}{err_rel}">{html.escape(pages_i18n.t(locale, "home_cta_errors"))}</a>
  </div>
</section>
"""
