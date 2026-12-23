#!/usr/bin/env python3
import argparse
import html
import json
import posixpath
import re
import shutil
import sys
import urllib.parse
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))
import check_docs_engineering  # noqa: E402
import doctor_agents  # noqa: E402
import generate_docs  # noqa: E402

GITHUB_REPO_URL = "https://github.com/ChasLui/gdpm"
DEFAULT_BASE_URL = "https://chaslui.github.io/gdpm"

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
    "assets/site.css",
    "assets/site.js",
    "assets/favicon.svg",
)

PLAYGROUND_STATIC_FILES = ("playground.css", "playground.js", "opfs-vfs.js", "worker.js")
WASM_MAGIC = b"\x00asm\x01\x00\x00\x00"

STATIC_COPY_FILES = ("llms.txt", "LICENSE")

PERSONAL_PATH_PATTERN = re.compile("/" + "Users/(?!dev/)[A-Za-z0-9._-]+")
SECRET_PATTERN = re.compile(
    "("
    + "|".join(
        [
            "ghp" + r"_[A-Za-z0-9]{16,}",
            "gho" + r"_[A-Za-z0-9]{16,}",
            "github" + r"_pat_[A-Za-z0-9_]{16,}",
            "sk" + r"-[A-Za-z0-9]{20,}",
            "AK" + r"IA[0-9A-Z]{16}",
            "-----BEGIN (?:RSA |EC |OPENSSH |DSA )?PRIVATE KEY-----",
        ]
    )
    + ")"
)
ALLOWED_DUMMY_TOKENS = re.compile(r"^(?:ghp_x+|ghp_dummy_token_for_test)$")
HTML_REF_PATTERN = re.compile(r'\b(?:href|src)="([^"]+)"')
HTML_ID_PATTERN = re.compile(r'\bid="([^"]+)"')
FENCE_PATTERN = re.compile(r"^(\s*)(`{3,}|~{3,})(.*)$")
HEADING_PATTERN = re.compile(r"^(#{1,6})\s+(.+?)\s*#*$")
ALERT_PATTERN = re.compile(r"^\[!(NOTE|TIP|IMPORTANT|WARNING|CAUTION)\]\s*(.*)$")
ORDERED_LIST_PATTERN = re.compile(r"^\d+\.\s+(.*)$")
UNORDERED_LIST_PATTERN = re.compile(r"^[-*+]\s+(.*)$")
HR_PATTERN = re.compile(r"^(?:-\s*){3,}$|^(?:\*\s*){3,}$|^(?:_\s*){3,}$")
HTML_COMMENT_PATTERN = re.compile(r"<!--[^>]*-->")
TABLE_SEP_PATTERN = re.compile(r"^:?-{3,}:?$")
BADGE_ROW_PATTERN = re.compile(r"^(?:\[!\[[^\]]*\]\([^)]+\)\]\([^)]+\)\s*)+$")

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
    r'|(?P<kw>\b(?:const|let|var|function|async|await|return|import|from|export|class|struct|enum|func|fn|pub|def|if|else|elif|for|while|match|try|catch|except|true|false|null|None|undefined|void|int|size_t|string|str|bool|auto|extends|var|namespace|using|public|private|static|readonly|package|new|in|not|and|or)\b)'
    r'|(?P<num>\b\d+(?:\.\d+)?\b)'
)

FAVICON_SVG = """<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64" width="64" height="64">
  <rect width="64" height="64" rx="14" fill="#141619"/>
  <path d="M32 12 49 22v20L32 52 15 42V22L32 12Z" fill="none" stroke="#68b0f0" stroke-width="3.5" stroke-linejoin="round"/>
  <path d="M32 12v20l17-10M32 32 15 22M32 32v20" fill="none" stroke="#34d399" stroke-width="2.5" stroke-linejoin="round"/>
  <circle cx="32" cy="32" r="3.5" fill="#eceef2"/>
</svg>
"""

SITE_CSS = """:root {
  color-scheme: light dark;
  --bg: #f8f9fb;
  --bg-rail: #f0f3f7;
  --bg-surface: #ffffff;
  --code-bg: #f3f5f8;
  --text: #0f1722;
  --text-muted: #4b5563;
  --border: #d8dee6;
  --border-strong: #bcc5d1;
  --accent: #185a94;
  --accent-hover: #0f4473;
  --accent-tint: rgba(24, 90, 148, 0.08);
  --ok: #0d7358;
  --ok-tint: rgba(13, 115, 88, 0.08);
  --warn: #9a5209;
  --warn-tint: rgba(154, 82, 9, 0.08);
  --danger: #b42318;
  --danger-tint: rgba(180, 35, 24, 0.08);
  --important: #5b3ea8;
  --important-tint: rgba(91, 62, 168, 0.08);
  --tok-cmt: #667085;
  --tok-str: #0d7358;
  --tok-kw: #1c5d99;
  --tok-key: #5b3ea8;
  --tok-num: #9a5209;
  --tok-flag: #0f6270;
  --tok-var: #b42318;
  --tok-ann: #5b3ea8;
  --overlay-shadow: 0 24px 64px rgba(20, 22, 25, 0.18);
  --font-sans: "Schibsted Grotesk", -apple-system, BlinkMacSystemFont, "PingFang SC", "Noto Sans SC", "Hiragino Sans GB", "Microsoft YaHei", sans-serif;
  --font-mono: "JetBrains Mono", ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace;
  --sidebar-w: 268px;
  --toc-w: 228px;
  --header-h: 56px;
}

:root[data-theme="dark"] {
  --bg: #0f1114;
  --bg-rail: #15181d;
  --bg-surface: #1a1e24;
  --code-bg: #13161b;
  --text: #eceef2;
  --text-muted: #9aa3b2;
  --border: #262c36;
  --border-strong: #37404e;
  --accent: #68b0f0;
  --accent-hover: #8ac2f5;
  --accent-tint: rgba(104, 176, 240, 0.12);
  --ok: #34d399;
  --ok-tint: rgba(52, 211, 153, 0.10);
  --warn: #f59e0b;
  --warn-tint: rgba(245, 158, 11, 0.10);
  --danger: #f87171;
  --danger-tint: rgba(248, 113, 113, 0.10);
  --important: #c084fc;
  --important-tint: rgba(192, 132, 252, 0.10);
  --tok-cmt: #7d8594;
  --tok-str: #6ee7b7;
  --tok-kw: #68b0f0;
  --tok-key: #d8b4fe;
  --tok-num: #fbbf24;
  --tok-flag: #67e8f9;
  --tok-var: #fca5a5;
  --tok-ann: #d8b4fe;
  --overlay-shadow: 0 24px 64px rgba(0, 0, 0, 0.56);
}

*, *::before, *::after { box-sizing: border-box; }
html { scroll-behavior: smooth; scrollbar-color: var(--border-strong) transparent; }
body {
  margin: 0;
  font-family: var(--font-sans);
  background: var(--bg);
  color: var(--text);
  line-height: 1.68;
  font-size: 15px;
  -webkit-font-smoothing: antialiased;
  caret-color: var(--accent);
}
::selection { background: var(--accent-tint); color: var(--text); }
:focus-visible { outline: 2px solid var(--accent); outline-offset: 2px; border-radius: 4px; }

::-webkit-scrollbar { width: 8px; height: 8px; }
::-webkit-scrollbar-track { background: transparent; }
::-webkit-scrollbar-thumb { background: var(--border-strong); border-radius: 4px; }
::-webkit-scrollbar-thumb:hover { background: var(--text-muted); }

a { color: var(--accent); text-decoration: none; text-underline-offset: 0.18em; }
.doc-body a:not(.btn):hover, .breadcrumbs a:hover, .footer a:hover, .role-links a:hover { color: var(--accent-hover); text-decoration: underline; }
code, pre, kbd { font-family: var(--font-mono); }

.icon { width: 15px; height: 15px; flex: 0 0 auto; display: inline-block; vertical-align: middle; }
.skip-link {
  position: absolute;
  left: -9999px;
  top: 0;
  z-index: 100;
  background: var(--accent);
  color: var(--bg);
  padding: 0.5rem 0.9rem;
  font-weight: 600;
}
.skip-link:focus { left: 0.75rem; top: 0.75rem; text-decoration: none; }

.topbar {
  position: sticky;
  top: 0;
  z-index: 40;
  height: var(--header-h);
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 1rem;
  padding: 0 1.25rem;
  background: var(--bg);
  border-bottom: 1px solid var(--border);
}
.read-progress {
  position: fixed;
  top: var(--header-h);
  left: 0;
  height: 2px;
  width: 0%;
  background: var(--accent);
  z-index: 41;
  transition: width 80ms linear;
  pointer-events: none;
}
.brand-group { display: flex; align-items: center; gap: 0.6rem; }
.brand {
  display: inline-flex;
  align-items: center;
  gap: 0.55rem;
  font-weight: 700;
  font-size: 0.98rem;
  letter-spacing: -0.02em;
  color: var(--text);
  white-space: nowrap;
}
.brand:hover { text-decoration: none; color: var(--text); }
.brand img { width: 24px; height: 24px; border-radius: 6px; }
.top-links { display: flex; align-items: center; gap: 1.15rem; font-size: 0.88rem; }
.top-links a {
  color: var(--text-muted);
  font-weight: 500;
  white-space: nowrap;
  padding: 0.25rem 0;
  border-bottom: 1px solid transparent;
}
.top-links a:hover { color: var(--text); text-decoration: none; }
.top-links a.active { color: var(--text); border-bottom-color: var(--accent); }
.top-actions { display: flex; align-items: center; gap: 0.45rem; }

.btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  gap: 0.4rem;
  border: 1px solid var(--border);
  background: var(--bg-surface);
  color: var(--text);
  padding: 0.38rem 0.72rem;
  border-radius: 8px;
  font-family: var(--font-sans);
  font-size: 0.84rem;
  font-weight: 500;
  line-height: 1.25;
  cursor: pointer;
  white-space: nowrap;
  transition: border-color 160ms ease, background-color 160ms ease, color 160ms ease;
}
.btn:hover { border-color: var(--border-strong); color: var(--text); text-decoration: none; }
.btn-primary, a.btn-primary { background: var(--accent); border-color: var(--accent); color: #ffffff; }
:root[data-theme="dark"] .btn-primary, :root[data-theme="dark"] a.btn-primary { color: #0b0d10; }
.btn-primary:hover, a.btn-primary:hover { background: var(--accent-hover); border-color: var(--accent-hover); color: #ffffff; text-decoration: none; }
:root[data-theme="dark"] .btn-primary:hover, :root[data-theme="dark"] a.btn-primary:hover { color: #0b0d10; }
.btn-quiet { background: transparent; border-color: transparent; color: var(--text-muted); }
.btn-quiet:hover { border-color: var(--border); background: var(--bg-rail); color: var(--text); }
.menu-toggle { display: none; }
kbd {
  font-size: 0.78rem;
  padding: 0.08rem 0.34rem;
  border: 1px solid var(--border);
  border-radius: 4px;
  background: var(--bg-rail);
  color: var(--text-muted);
}

.layout {
  display: grid;
  grid-template-columns: var(--sidebar-w) minmax(0, 1fr) var(--toc-w);
  max-width: 1480px;
  margin: 0 auto;
  min-height: calc(100vh - var(--header-h));
}
.layout.full-width { grid-template-columns: minmax(0, 1fr); max-width: 1180px; }

.sidebar {
  position: sticky;
  top: var(--header-h);
  height: calc(100vh - var(--header-h));
  overflow-y: auto;
  padding: 1.25rem 0.9rem 2.5rem;
  border-right: 1px solid var(--border);
  background: var(--bg-rail);
  font-size: 0.85rem;
}
.sidebar-head {
  display: flex;
  align-items: center;
  justify-content: space-between;
  margin: 1.1rem 0.45rem 0.35rem;
}
.sidebar-head:first-child { margin-top: 0.1rem; }
.sidebar .rail-title {
  margin: 0;
  font-size: 0.78rem;
  font-weight: 600;
  letter-spacing: 0.04em;
  text-transform: uppercase;
  color: var(--text-muted);
}
.sidebar-count {
  font-family: var(--font-mono);
  font-size: 0.78rem;
  color: var(--text-muted);
  font-variant-numeric: tabular-nums;
}
.sidebar ul { list-style: none; margin: 0; padding: 0; }
.sidebar li a {
  display: block;
  padding: 0.3rem 0.55rem;
  border-radius: 6px;
  color: var(--text-muted);
  line-height: 1.4;
  transition: background-color 140ms ease, color 140ms ease;
}
.sidebar li a:hover { background: var(--accent-tint); color: var(--text); text-decoration: none; }
.sidebar li a.active {
  background: var(--accent-tint);
  color: var(--accent);
  font-weight: 600;
  text-decoration: none;
}

.content { padding: 2rem 2.6rem 4rem; min-width: 0; }
.layout.full-width .content { padding: 2.5rem 2rem 4.5rem; }

.meta-bar {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  justify-content: space-between;
  gap: 0.65rem;
  padding-bottom: 0.9rem;
  margin-bottom: 1.5rem;
  border-bottom: 1px solid var(--border);
  font-size: 0.81rem;
  color: var(--text-muted);
}
.breadcrumbs { display: flex; flex-wrap: wrap; align-items: center; gap: 0.35rem; }
.breadcrumbs a { color: var(--text-muted); }
.breadcrumbs a:hover { color: var(--text); }
.meta-right { display: flex; align-items: center; gap: 0.9rem; font-variant-numeric: tabular-nums; }
.meta-right a { display: inline-flex; align-items: center; gap: 0.3rem; color: var(--text-muted); }
.meta-right a:hover { color: var(--text); }

.toc {
  position: sticky;
  top: var(--header-h);
  height: calc(100vh - var(--header-h));
  overflow-y: auto;
  padding: 2rem 1rem 2rem 1.15rem;
  border-left: 1px solid var(--border);
  font-size: 0.8rem;
}
.toc .rail-title {
  margin: 0 0 0.7rem;
  font-size: 0.78rem;
  font-weight: 600;
  letter-spacing: 0.04em;
  text-transform: uppercase;
  color: var(--text-muted);
}
.toc ul { list-style: none; margin: 0; padding: 0; }
.toc li { margin: 0.25rem 0; }
.toc li.level-3 { padding-left: 0.75rem; }
.toc li a {
  display: block;
  padding: 0.16rem 0.4rem;
  border-radius: 5px;
  color: var(--text-muted);
  line-height: 1.4;
  transition: color 140ms ease, background-color 140ms ease;
}
.toc li a:hover { color: var(--text); text-decoration: none; }
.toc li a.active { color: var(--accent); background: var(--accent-tint); font-weight: 600; }

.doc-body h1 {
  font-size: 2.05rem;
  font-weight: 700;
  letter-spacing: -0.025em;
  line-height: 1.18;
  margin: 0 0 1.1rem;
  text-wrap: balance;
}
.doc-body h2 {
  position: relative;
  font-size: 1.38rem;
  font-weight: 650;
  letter-spacing: -0.018em;
  line-height: 1.28;
  margin: 2.55rem 0 0.85rem;
  padding-bottom: 0.42rem;
  border-bottom: 1px solid var(--border);
  text-wrap: balance;
}
.doc-body h3 {
  position: relative;
  font-size: 1.1rem;
  font-weight: 600;
  letter-spacing: -0.01em;
  line-height: 1.35;
  margin: 1.8rem 0 0.6rem;
  text-wrap: balance;
}
.doc-body p, .doc-body ul, .doc-body ol, .doc-body blockquote { max-width: 68ch; }
.doc-body p { margin: 0.85rem 0; }
.doc-body ul, .doc-body ol { padding-left: 1.35rem; margin: 0.75rem 0; }
.doc-body li { margin: 0.28rem 0; }
.doc-body hr { border: 0; border-top: 1px solid var(--border); margin: 2.2rem 0; }
.doc-body img { max-width: 100%; height: auto; border-radius: 6px; }
.doc-body .badge-row { display: flex; flex-wrap: wrap; gap: 0.45rem; align-items: center; max-width: none; }
.doc-body .badge-row img { border-radius: 4px; }
.doc-body p code, .doc-body li code, .doc-body td code {
  background: var(--code-bg);
  border: 1px solid var(--border);
  padding: 0.08rem 0.34rem;
  border-radius: 5px;
  font-size: 0.84em;
}
.heading-anchor {
  margin-left: 0.42rem;
  color: var(--text-muted);
  opacity: 0;
  font-weight: 400;
  display: inline-flex;
  align-items: center;
  vertical-align: middle;
  transition: opacity 150ms ease, color 150ms ease;
}
.doc-body h2:hover .heading-anchor,
.doc-body h3:hover .heading-anchor,
.heading-anchor:focus-visible { opacity: 1; text-decoration: none; color: var(--accent); }

.code-wrap {
  margin: 1.15rem 0;
  border: 1px solid var(--border);
  border-radius: 10px;
  background: var(--code-bg);
  overflow: hidden;
}
.code-bar {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 0.44rem 0.85rem;
  border-bottom: 1px solid var(--border);
  background: var(--bg-rail);
  font-size: 0.78rem;
}
.code-lang {
  font-family: var(--font-mono);
  text-transform: uppercase;
  letter-spacing: 0.04em;
  color: var(--text-muted);
}
.copy-btn {
  display: inline-flex;
  align-items: center;
  gap: 0.3rem;
  border: 1px solid transparent;
  background: transparent;
  color: var(--text-muted);
  font-family: var(--font-sans);
  font-size: 0.75rem;
  padding: 0.16rem 0.46rem;
  border-radius: 5px;
  cursor: pointer;
  transition: background-color 140ms ease, color 140ms ease, border-color 140ms ease;
}
.copy-btn:hover { color: var(--text); border-color: var(--border-strong); background: var(--bg-surface); }
.copy-btn.copied { color: var(--ok); }
.code-wrap pre {
  margin: 0;
  padding: 0.95rem 1.05rem;
  overflow-x: auto;
  font-size: 0.84rem;
  line-height: 1.6;
}
.tok-cmt { color: var(--tok-cmt); font-style: italic; }
.tok-str { color: var(--tok-str); }
.tok-kw { color: var(--tok-kw); font-weight: 600; }
.tok-key { color: var(--tok-key); }
.tok-num { color: var(--tok-num); font-variant-numeric: tabular-nums; }
.tok-flag { color: var(--tok-flag); }
.tok-var { color: var(--tok-var); }
.tok-ann { color: var(--tok-ann); }

pre.mermaid {
  background: var(--bg-surface);
  border: 1px solid var(--border);
  border-radius: 10px;
  padding: 1.25rem;
  margin: 1.25rem 0;
  overflow-x: auto;
  text-align: center;
}

.table-wrap {
  overflow-x: auto;
  margin: 1.25rem 0;
}
table {
  width: 100%;
  border-collapse: collapse;
  font-size: 0.88rem;
  font-variant-numeric: tabular-nums;
  border-top: 1px solid var(--border-strong);
  border-bottom: 1px solid var(--border);
}
th, td {
  text-align: left;
  padding: 0.68rem 0.85rem;
  border-bottom: 1px solid var(--border);
  vertical-align: top;
}
tbody tr:last-child td { border-bottom: 0; }
th {
  background: var(--bg-rail);
  font-weight: 600;
  font-size: 0.8rem;
  letter-spacing: 0.02em;
  color: var(--text-muted);
  white-space: nowrap;
}
tbody tr:hover { background: var(--accent-tint); }
tbody tr:target { background: var(--accent-tint); outline: 1px solid var(--accent); outline-offset: -1px; }

blockquote {
  margin: 1.15rem 0;
  padding: 0.75rem 1rem;
  border: 1px solid var(--border);
  background: var(--bg-rail);
  border-radius: 8px;
}
blockquote p:first-child { margin-top: 0; }
blockquote p:last-child { margin-bottom: 0; }

.alert {
  max-width: 68ch;
  border: 1px solid var(--border);
  border-radius: 10px;
  padding: 0.85rem 1rem;
  margin: 1.2rem 0;
}
.alert p:last-child { margin-bottom: 0; }
.alert-title {
  display: flex;
  align-items: center;
  gap: 0.42rem;
  font-weight: 700;
  font-size: 0.78rem;
  letter-spacing: 0.04em;
  margin-bottom: 0.25rem;
}
.alert-note { background: var(--accent-tint); }
.alert-note .alert-title { color: var(--accent); }
.alert-tip { background: var(--ok-tint); }
.alert-tip .alert-title { color: var(--ok); }
.alert-important { background: var(--important-tint); }
.alert-important .alert-title { color: var(--important); }
.alert-warning { background: var(--warn-tint); }
.alert-warning .alert-title { color: var(--warn); }
.alert-caution { background: var(--danger-tint); }
.alert-caution .alert-title { color: var(--danger); }

.masthead {
  display: grid;
  grid-template-columns: minmax(0, 1.32fr) minmax(0, 1fr);
  gap: 3rem;
  align-items: start;
  padding: 2rem 0 2.75rem;
  border-bottom: 1px solid var(--border);
}
.masthead h1 {
  font-size: clamp(2.5rem, 4.8vw, 3.85rem);
  font-weight: 700;
  letter-spacing: -0.032em;
  line-height: 1.05;
  margin: 0 0 1.05rem;
}
.masthead-lead {
  font-size: 1.12rem;
  line-height: 1.58;
  color: var(--text-muted);
  max-width: 48ch;
  margin: 0 0 1.5rem;
}
.masthead-actions { display: flex; flex-wrap: wrap; gap: 0.6rem; align-items: center; margin-bottom: 1.35rem; }
.cmd-strip {
  display: inline-flex;
  align-items: center;
  gap: 0.75rem;
  max-width: 100%;
  padding: 0.5rem 0.6rem 0.5rem 0.9rem;
  border: 1px solid var(--border);
  border-radius: 8px;
  background: var(--code-bg);
  font-family: var(--font-mono);
  font-size: 0.82rem;
}
.cmd-strip code { overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }

.ledger {
  border-top: 1px solid var(--border-strong);
  margin: 0;
  font-variant-numeric: tabular-nums;
}
.ledger-row {
  display: grid;
  grid-template-columns: 120px minmax(0, 1fr);
  gap: 0.75rem;
  padding: 0.62rem 0;
  border-bottom: 1px solid var(--border);
  font-size: 0.86rem;
  align-items: baseline;
}
.ledger-row dt { color: var(--text-muted); font-weight: 500; }
.ledger-row dd { margin: 0; font-family: var(--font-mono); font-size: 0.83rem; color: var(--text); text-align: right; }

.portal-section { padding: 2.75rem 0; border-bottom: 1px solid var(--border); }
.portal-section:last-child { border-bottom: 0; padding-bottom: 1rem; }
.section-head {
  display: flex;
  flex-wrap: wrap;
  align-items: baseline;
  justify-content: space-between;
  gap: 0.75rem;
  margin-bottom: 1.35rem;
}
.section-head h2 { margin: 0; border: 0; padding: 0; font-size: 1.48rem; letter-spacing: -0.02em; }
.section-head p { margin: 0; color: var(--text-muted); font-size: 0.92rem; max-width: 56ch; }

.surface-matrix {
  display: grid;
  grid-template-columns: 240px minmax(0, 1fr);
  border: 1px solid var(--border);
  border-radius: 12px;
  overflow: hidden;
  background: var(--bg-surface);
}
.surface-nav {
  display: flex;
  flex-direction: column;
  border-right: 1px solid var(--border);
  background: var(--bg-rail);
  padding: 0.45rem;
}
.surface-btn {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 0.5rem;
  width: 100%;
  border: 0;
  background: transparent;
  color: var(--text-muted);
  font-family: var(--font-sans);
  font-size: 0.85rem;
  font-weight: 500;
  padding: 0.46rem 0.68rem;
  border-radius: 6px;
  cursor: pointer;
  text-align: left;
  transition: background-color 140ms ease, color 140ms ease;
}
.surface-btn:hover { background: var(--accent-tint); color: var(--text); }
.surface-btn.active { background: var(--bg-surface); color: var(--accent); font-weight: 600; }
.surface-pane { padding: 1.25rem 1.4rem; min-width: 0; }
.surface-panel { display: none; }
.surface-panel.active { display: block; }
.surface-meta {
  display: flex;
  flex-wrap: wrap;
  align-items: baseline;
  justify-content: space-between;
  gap: 0.5rem;
  margin-bottom: 0.85rem;
}
.surface-meta strong { font-size: 1.02rem; }
.surface-layer { font-family: var(--font-mono); font-size: 0.78rem; color: var(--text-muted); }

.role-list { border-top: 1px solid var(--border); }
.role-row {
  display: grid;
  grid-template-columns: 220px minmax(0, 1fr) auto;
  gap: 1.25rem;
  align-items: baseline;
  padding: 1.15rem 0;
  border-bottom: 1px solid var(--border);
}
.role-row h3 { margin: 0; font-size: 1.02rem; }
.role-row p { margin: 0; color: var(--text-muted); font-size: 0.9rem; max-width: none; }
.role-links { display: flex; flex-wrap: wrap; gap: 0.7rem; font-size: 0.84rem; justify-content: flex-end; }

.resource-strip {
  display: grid;
  grid-template-columns: repeat(5, minmax(0, 1fr));
  gap: 0;
  border: 1px solid var(--border);
  border-radius: 10px;
  overflow: hidden;
  background: var(--bg-surface);
}
.resource-link {
  display: flex;
  flex-direction: column;
  gap: 0.2rem;
  padding: 0.95rem 1rem;
  border-right: 1px solid var(--border);
  color: var(--text);
  transition: background-color 140ms ease;
}
.resource-link:last-child { border-right: 0; }
.resource-link:hover { background: var(--accent-tint); text-decoration: none; }
.resource-link strong { font-size: 0.9rem; }
.resource-link span { font-family: var(--font-mono); font-size: 0.78rem; color: var(--text-muted); }

.pager {
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 1rem;
  margin-top: 3rem;
  padding-top: 1.5rem;
  border-top: 1px solid var(--border);
}
.pager a {
  display: flex;
  flex-direction: column;
  gap: 0.25rem;
  padding: 0.85rem 1rem;
  border: 1px solid var(--border);
  border-radius: 10px;
  color: var(--text);
  transition: border-color 140ms ease, background-color 140ms ease;
}
.pager a:hover { border-color: var(--accent); background: var(--accent-tint); text-decoration: none; }
.pager a.next { text-align: right; grid-column: 2; align-items: flex-end; }
.pager small {
  display: inline-flex;
  align-items: center;
  gap: 0.3rem;
  font-size: 0.78rem;
  color: var(--text-muted);
}
.pager strong { font-size: 0.92rem; }

.summary-strip {
  display: flex;
  flex-wrap: wrap;
  gap: 1.5rem;
  padding: 0.85rem 0;
  margin: 0.75rem 0 1.2rem;
  border-top: 1px solid var(--border);
  border-bottom: 1px solid var(--border);
  font-size: 0.86rem;
  font-variant-numeric: tabular-nums;
}
.summary-strip span strong { font-family: var(--font-mono); margin-right: 0.3rem; }

.filter-bar { display: flex; flex-wrap: wrap; gap: 0.6rem; margin: 1rem 0 1.15rem; align-items: center; }
.seg-group {
  display: inline-flex;
  border: 1px solid var(--border);
  border-radius: 8px;
  overflow: hidden;
  background: var(--bg-rail);
}
.seg-btn {
  border: 0;
  background: transparent;
  color: var(--text-muted);
  font-family: var(--font-sans);
  font-size: 0.82rem;
  font-weight: 500;
  padding: 0.42rem 0.72rem;
  cursor: pointer;
}
.seg-btn.active { background: var(--bg-surface); color: var(--accent); font-weight: 600; }
.input {
  flex: 1 1 240px;
  padding: 0.46rem 0.78rem;
  border-radius: 8px;
  border: 1px solid var(--border);
  background: var(--bg-surface);
  color: var(--text);
  font-family: var(--font-sans);
  font-size: 0.88rem;
}
.input::placeholder { color: var(--text-muted); }
.badge {
  display: inline-flex;
  align-items: center;
  padding: 0.16rem 0.54rem;
  border-radius: 999px;
  font-family: var(--font-mono);
  font-size: 0.78rem;
  font-weight: 600;
  border: 1px solid var(--border);
  white-space: nowrap;
}
.badge-ok { color: var(--ok); background: var(--ok-tint); border-color: transparent; }
.badge-manual { color: var(--warn); background: var(--warn-tint); border-color: transparent; }
.badge-strict { color: var(--accent); background: var(--accent-tint); border-color: transparent; }

.inline-cmd { display: inline-flex; align-items: center; gap: 0.35rem; }
.err-code-link { color: var(--text); font-weight: 600; }
.err-code-link:hover { color: var(--accent); }

.schema-list { border-top: 1px solid var(--border); margin-top: 1.5rem; }
.schema-item { padding: 1.65rem 0; border-bottom: 1px solid var(--border); }
.schema-head {
  display: flex;
  flex-wrap: wrap;
  align-items: baseline;
  justify-content: space-between;
  gap: 0.75rem;
  margin-bottom: 0.5rem;
}
.schema-head h2 { margin: 0; border: 0; padding: 0; font-size: 1.24rem; font-family: var(--font-mono); }
.schema-meta { display: flex; flex-wrap: wrap; gap: 0.9rem; font-size: 0.84rem; color: var(--text-muted); margin: 0.5rem 0 0.85rem; }
.schema-req { display: flex; flex-wrap: wrap; gap: 0.35rem; margin: 0.65rem 0 0.95rem; align-items: center; font-size: 0.82rem; color: var(--text-muted); }
.schema-actions { display: flex; flex-wrap: wrap; gap: 0.6rem; align-items: center; }
details.schema-viewer { margin-top: 0.9rem; }
details.schema-viewer summary {
  display: inline-flex;
  align-items: center;
  gap: 0.4rem;
  cursor: pointer;
  font-size: 0.84rem;
  font-weight: 600;
  color: var(--accent);
  padding: 0.25rem 0;
}

.not-found { max-width: 56ch; padding: 4.5rem 0; }
.not-found h1 { font-size: 3rem; letter-spacing: -0.03em; margin: 0 0 0.75rem; }
.not-found p { color: var(--text-muted); margin: 0 0 1.5rem; font-size: 1.04rem; }

.search-backdrop {
  position: fixed;
  inset: 0;
  z-index: 80;
  background: rgba(10, 12, 16, 0.58);
  display: none;
  align-items: flex-start;
  justify-content: center;
  padding: 9vh 1rem 1rem;
}
.search-backdrop.open { display: flex; }
.search-modal {
  width: min(700px, 100%);
  background: var(--bg-surface);
  border: 1px solid var(--border);
  border-radius: 14px;
  box-shadow: var(--overlay-shadow);
  overflow: hidden;
}
.search-head { padding: 0.75rem; border-bottom: 1px solid var(--border); display: flex; gap: 0.5rem; align-items: center; }
.search-cats {
  display: flex;
  flex-wrap: wrap;
  gap: 0.35rem;
  padding: 0.5rem 0.75rem;
  border-bottom: 1px solid var(--border);
  background: var(--bg-rail);
}
.cat-chip {
  border: 1px solid var(--border);
  background: var(--bg-surface);
  color: var(--text-muted);
  font-family: var(--font-sans);
  font-size: 0.78rem;
  padding: 0.22rem 0.58rem;
  border-radius: 999px;
  cursor: pointer;
}
.cat-chip.active { background: var(--accent); border-color: var(--accent); color: #ffffff; }
:root[data-theme="dark"] .cat-chip.active { color: #0b0d10; }
.search-results { max-height: 52vh; overflow-y: auto; padding: 0.45rem; }
.search-item {
  display: block;
  padding: 0.55rem 0.75rem;
  border-radius: 8px;
  color: var(--text);
}
.search-item:hover, .search-item.active { background: var(--accent-tint); text-decoration: none; }
.search-item-head { display: flex; justify-content: space-between; gap: 0.75rem; align-items: baseline; }
.search-item-cat { font-family: var(--font-mono); font-size: 0.78rem; color: var(--text-muted); }
.search-item small { display: block; color: var(--text-muted); font-size: 0.82rem; margin-top: 0.12rem; }
.search-item mark { background: var(--warn-tint); color: var(--text); border-radius: 2px; padding: 0 1px; }
.search-foot {
  display: flex;
  justify-content: space-between;
  padding: 0.5rem 0.85rem;
  border-top: 1px solid var(--border);
  font-size: 0.78rem;
  color: var(--text-muted);
  background: var(--bg-rail);
}

.footer {
  border-top: 1px solid var(--border);
  padding: 1.5rem 2rem;
  color: var(--text-muted);
  font-size: 0.82rem;
  background: var(--bg-rail);
}
.footer-inner {
  max-width: 1180px;
  margin: 0 auto;
  display: flex;
  flex-wrap: wrap;
  justify-content: space-between;
  gap: 0.75rem;
}
.footer-links { display: flex; flex-wrap: wrap; gap: 1rem; }

@media (max-width: 1140px) {
  .layout { grid-template-columns: var(--sidebar-w) minmax(0, 1fr); }
  .toc { display: none; }
  .resource-strip { grid-template-columns: repeat(2, minmax(0, 1fr)); }
  .resource-link { border-bottom: 1px solid var(--border); }
}
@media (max-width: 860px) {
  .masthead { grid-template-columns: minmax(0, 1fr); gap: 2rem; padding-top: 1rem; }
  .surface-matrix { grid-template-columns: minmax(0, 1fr); }
  .surface-nav { flex-direction: row; overflow-x: auto; border-right: 0; border-bottom: 1px solid var(--border); }
  .surface-btn { width: auto; white-space: nowrap; }
  .role-row { grid-template-columns: minmax(0, 1fr); gap: 0.45rem; }
  .role-links { justify-content: flex-start; }
  .pager { grid-template-columns: minmax(0, 1fr); }
  .pager a.next { grid-column: 1; text-align: left; align-items: flex-start; }
  .layout { grid-template-columns: minmax(0, 1fr); }
  .sidebar {
    display: none;
    position: fixed;
    inset: var(--header-h) auto 0 0;
    width: 286px;
    z-index: 50;
    box-shadow: var(--overlay-shadow);
  }
  .sidebar.open { display: block; }
  .menu-toggle { display: inline-flex; }
  .top-links { display: none; }
  .content, .layout.full-width .content { padding: 1.4rem 1rem 3rem; }
  .resource-strip { grid-template-columns: minmax(0, 1fr); }
  .resource-link { border-right: 0; }
}
@media (prefers-reduced-motion: reduce) {
  html { scroll-behavior: auto; }
  *, *::before, *::after { transition-duration: 0.01ms !important; animation-duration: 0.01ms !important; }
}
"""

SITE_JS = """(function () {
  const root = document.documentElement;
  const savedTheme = localStorage.getItem("gdpm-theme");
  if (savedTheme === "light" || savedTheme === "dark") {
    root.setAttribute("data-theme", savedTheme);
  } else if (window.matchMedia && window.matchMedia("(prefers-color-scheme: dark)").matches) {
    root.setAttribute("data-theme", "dark");
  } else {
    root.setAttribute("data-theme", "light");
  }

  const themeBtn = document.getElementById("theme-toggle");
  const syncThemeBtn = () => {
    if (!themeBtn) return;
    const isDark = root.getAttribute("data-theme") === "dark";
    const label = themeBtn.querySelector(".theme-label");
    if (label) label.textContent = isDark ? "Light" : "Dark";
    themeBtn.setAttribute("aria-label", isDark ? "Switch to light theme" : "Switch to dark theme");
  };
  syncThemeBtn();
  if (themeBtn) {
    themeBtn.addEventListener("click", () => {
      const next = root.getAttribute("data-theme") === "dark" ? "light" : "dark";
      root.setAttribute("data-theme", next);
      localStorage.setItem("gdpm-theme", next);
      syncThemeBtn();
    });
  }

  const menuBtn = document.getElementById("menu-toggle");
  const sidebar = document.getElementById("sidebar");
  if (menuBtn && sidebar) {
    menuBtn.addEventListener("click", () => {
      const open = sidebar.classList.toggle("open");
      menuBtn.setAttribute("aria-expanded", open ? "true" : "false");
    });
  }

  const copyText = async (text, btn) => {
    try {
      await navigator.clipboard.writeText(text);
      btn.classList.add("copied");
      const label = btn.querySelector(".copy-label");
      const prev = label ? label.textContent : null;
      if (label) label.textContent = "Copied";
      setTimeout(() => {
        btn.classList.remove("copied");
        if (label && prev) label.textContent = prev;
      }, 1400);
    } catch {
      const label = btn.querySelector(".copy-label");
      if (label) label.textContent = "Failed";
    }
  };

  document.querySelectorAll("[data-copy-text]").forEach((btn) => {
    btn.addEventListener("click", () => {
      copyText(btn.getAttribute("data-copy-text") || "", btn);
    });
  });

  document.querySelectorAll(".copy-btn").forEach((btn) => {
    if (btn.hasAttribute("data-copy-text")) return;
    btn.addEventListener("click", () => {
      const pre = btn.closest(".code-wrap")?.querySelector("pre");
      if (pre) copyText(pre.textContent || "", btn);
    });
  });

  document.querySelectorAll(".heading-anchor").forEach((anchor) => {
    anchor.addEventListener("click", (e) => {
      const href = anchor.getAttribute("href");
      if (!href || !href.startsWith("#")) return;
      e.preventDefault();
      history.replaceState(null, "", href);
      const url = window.location.href;
      if (navigator.clipboard) navigator.clipboard.writeText(url).catch(() => {});
    });
  });

  const progress = document.getElementById("read-progress");
  if (progress) {
    const updateProgress = () => {
      const scrollTop = window.scrollY || document.documentElement.scrollTop;
      const docHeight = document.documentElement.scrollHeight - window.innerHeight;
      const pct = docHeight > 0 ? Math.min(100, Math.max(0, (scrollTop / docHeight) * 100)) : 0;
      progress.style.width = `${pct.toFixed(1)}%`;
    };
    window.addEventListener("scroll", updateProgress, { passive: true });
    updateProgress();
  }

  const tocLinks = Array.from(document.querySelectorAll(".toc a[href^='#']"));
  if (tocLinks.length && "IntersectionObserver" in window) {
    const headingMap = new Map();
    tocLinks.forEach((link) => {
      const id = decodeURIComponent(link.getAttribute("href").slice(1));
      const el = document.getElementById(id);
      if (el) headingMap.set(el, link);
    });
    const observer = new IntersectionObserver((entries) => {
      entries.forEach((entry) => {
        if (entry.isIntersecting) {
          tocLinks.forEach((l) => l.classList.remove("active"));
          const matched = headingMap.get(entry.target);
          if (matched) matched.classList.add("active");
        }
      });
    }, { rootMargin: "-72px 0px -70% 0px", threshold: 0 });
    headingMap.forEach((_link, el) => observer.observe(el));
  }

  document.querySelectorAll("[data-surface-matrix]").forEach((matrix) => {
    const buttons = matrix.querySelectorAll(".surface-btn");
    const panels = matrix.querySelectorAll(".surface-panel");
    buttons.forEach((btn) => {
      btn.addEventListener("click", () => {
        const target = btn.getAttribute("data-surface");
        buttons.forEach((b) => {
          const active = b === btn;
          b.classList.toggle("active", active);
          b.setAttribute("aria-selected", active ? "true" : "false");
        });
        panels.forEach((p) => p.classList.toggle("active", p.getAttribute("data-panel") === target));
      });
    });
  });

  const errorInput = document.getElementById("error-filter-input");
  if (errorInput) {
    const segButtons = Array.from(document.querySelectorAll("[data-auto-filter]"));
    const errorExit = document.getElementById("error-filter-exit");
    const resetBtn = document.getElementById("error-reset");
    const emptyRow = document.getElementById("error-empty-row");
    const rows = Array.from(document.querySelectorAll("#error-table tbody tr[data-auto]"));
    let autoMode = "all";

    const applyFilter = () => {
      const q = (errorInput.value || "").trim().toLowerCase();
      const exitMode = errorExit ? errorExit.value : "all";
      let visible = 0;
      rows.forEach((row) => {
        const text = (row.textContent || "").toLowerCase();
        const isAuto = row.getAttribute("data-auto");
        const exitCode = row.getAttribute("data-exit");
        const match =
          (!q || text.includes(q)) &&
          (autoMode === "all" || isAuto === autoMode) &&
          (exitMode === "all" || exitCode === exitMode);
        row.style.display = match ? "" : "none";
        if (match) visible += 1;
      });
      const counter = document.getElementById("error-count");
      if (counter) counter.textContent = `${visible} / ${rows.length}`;
      if (emptyRow) emptyRow.style.display = visible === 0 ? "" : "none";
    };

    segButtons.forEach((btn) => {
      btn.addEventListener("click", () => {
        autoMode = btn.getAttribute("data-auto-filter") || "all";
        segButtons.forEach((b) => b.classList.toggle("active", b === btn));
        applyFilter();
      });
    });
    errorInput.addEventListener("input", applyFilter);
    if (errorExit) errorExit.addEventListener("change", applyFilter);
    if (resetBtn) {
      resetBtn.addEventListener("click", () => {
        errorInput.value = "";
        autoMode = "all";
        if (errorExit) errorExit.value = "all";
        segButtons.forEach((b) => b.classList.toggle("active", b.getAttribute("data-auto-filter") === "all"));
        applyFilter();
      });
    }
    applyFilter();
  }

  const backdrop = document.getElementById("search-backdrop");
  const searchInput = document.getElementById("search-input");
  const searchResults = document.getElementById("search-results");
  const searchOpen = document.getElementById("search-open");
  const searchClose = document.getElementById("search-close");
  const catChips = Array.from(document.querySelectorAll(".cat-chip"));
  const sitePrefix = document.body.getAttribute("data-root-prefix") || "";
  let searchIndex = null;
  let activeCategory = "all";
  let activeResultIndex = -1;

  const ensureIndex = async () => {
    if (searchIndex) return searchIndex;
    const resp = await fetch(`${sitePrefix}search-index.json`);
    searchIndex = await resp.json();
    return searchIndex;
  };

  const appendHighlighted = (container, text, query) => {
    if (!query) {
      container.textContent = text;
      return;
    }
    const lower = text.toLowerCase();
    let cursor = 0;
    while (cursor < text.length) {
      const idx = lower.indexOf(query, cursor);
      if (idx === -1) {
        container.appendChild(document.createTextNode(text.slice(cursor)));
        break;
      }
      if (idx > cursor) container.appendChild(document.createTextNode(text.slice(cursor, idx)));
      const mark = document.createElement("mark");
      mark.textContent = text.slice(idx, idx + query.length);
      container.appendChild(mark);
      cursor = idx + query.length;
    }
  };

  const syncActiveItem = () => {
    if (!searchResults) return;
    const items = Array.from(searchResults.querySelectorAll("a.search-item"));
    items.forEach((el, idx) => {
      const selected = idx === activeResultIndex;
      el.classList.toggle("active", selected);
      if (selected) el.scrollIntoView({ block: "nearest" });
    });
  };

  const renderSearch = async () => {
    if (!searchResults || !searchInput) return;
    const items = await ensureIndex();
    const q = searchInput.value.trim().toLowerCase();
    const matched = items.filter((entry) => {
      if (activeCategory !== "all" && entry.category !== activeCategory) return false;
      if (!q) return true;
      const hay = `${entry.title} ${entry.category} ${entry.summary} ${(entry.keywords || []).join(" ")}`.toLowerCase();
      return hay.includes(q);
    }).slice(0, 24);
    searchResults.textContent = "";
    activeResultIndex = matched.length ? 0 : -1;
    if (!matched.length) {
      const empty = document.createElement("div");
      empty.className = "search-item";
      empty.textContent = "No matching entries.";
      searchResults.appendChild(empty);
      return;
    }
    matched.forEach((entry, idx) => {
      const a = document.createElement("a");
      a.className = idx === 0 ? "search-item active" : "search-item";
      a.href = `${sitePrefix}${entry.path}`;
      const head = document.createElement("div");
      head.className = "search-item-head";
      const strong = document.createElement("strong");
      appendHighlighted(strong, entry.title, q);
      const cat = document.createElement("span");
      cat.className = "search-item-cat";
      cat.textContent = entry.category;
      head.appendChild(strong);
      head.appendChild(cat);
      const small = document.createElement("small");
      appendHighlighted(small, entry.summary || entry.path, q);
      a.appendChild(head);
      a.appendChild(small);
      searchResults.appendChild(a);
    });
  };

  const openSearch = () => {
    if (!backdrop || !searchInput) return;
    backdrop.classList.add("open");
    searchInput.focus();
    renderSearch().catch(() => {});
  };
  const closeSearch = () => {
    if (backdrop) backdrop.classList.remove("open");
  };
  if (searchOpen) searchOpen.addEventListener("click", openSearch);
  if (searchClose) searchClose.addEventListener("click", closeSearch);
  if (backdrop) backdrop.addEventListener("click", (e) => { if (e.target === backdrop) closeSearch(); });
  if (searchInput) {
    searchInput.addEventListener("input", () => { renderSearch().catch(() => {}); });
    searchInput.addEventListener("keydown", (e) => {
      const items = searchResults ? Array.from(searchResults.querySelectorAll("a.search-item")) : [];
      if (e.key === "ArrowDown" && items.length) {
        e.preventDefault();
        activeResultIndex = (activeResultIndex + 1) % items.length;
        syncActiveItem();
      } else if (e.key === "ArrowUp" && items.length) {
        e.preventDefault();
        activeResultIndex = (activeResultIndex - 1 + items.length) % items.length;
        syncActiveItem();
      } else if (e.key === "Enter" && activeResultIndex >= 0 && items[activeResultIndex]) {
        e.preventDefault();
        window.location.href = items[activeResultIndex].href;
      }
    });
  }
  catChips.forEach((chip) => {
    chip.addEventListener("click", () => {
      activeCategory = chip.getAttribute("data-cat") || "all";
      catChips.forEach((c) => c.classList.toggle("active", c === chip));
      renderSearch().catch(() => {});
    });
  });
  document.addEventListener("keydown", (e) => {
    if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === "k") {
      e.preventDefault();
      openSearch();
    } else if (e.key === "/" && !["INPUT", "TEXTAREA", "SELECT"].includes((document.activeElement || {}).tagName)) {
      e.preventDefault();
      openSearch();
    } else if (e.key === "Escape") {
      closeSearch();
    }
  });

  if (document.querySelector("pre.mermaid")) {
    import("https://cdn.jsdelivr.net/npm/mermaid@11/dist/mermaid.esm.min.mjs")
      .then((mod) => {
        const theme = root.getAttribute("data-theme") === "dark" ? "dark" : "neutral";
        mod.default.initialize({ startOnLoad: true, securityLevel: "strict", theme });
      })
      .catch(() => {});
  }
})();
"""


def svg_icon(name: str, extra_class: str = "") -> str:
    cls = f"icon {extra_class}".strip()
    body = ICON_PATHS.get(name, ICON_PATHS["note"])
    return (
        f'<svg class="{cls}" viewBox="0 0 16 16" fill="none" stroke="currentColor" '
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
        if kind:
            parts.append(f'<span class="tok-{kind}">{token_text}</span>')
        else:
            parts.append(token_text)
        cursor = end
    if cursor < len(code_text):
        parts.append(html.escape(code_text[cursor:]))
    return "".join(parts)


def estimate_reading_minutes(raw_markdown: str) -> int:
    body = strip_frontmatter(raw_markdown)
    cjk_chars = len(re.findall(r"[\u4e00-\u9fff]", body))
    latin_words = len(re.findall(r"[A-Za-z0-9_]+", body))
    minutes = max(1, round((cjk_chars / 320.0) + (latin_words / 220.0)))
    return minutes


def extract_display_title(raw_markdown: str, fallback: str) -> str:
    body = strip_frontmatter(raw_markdown)
    for line in body.splitlines():
        match = HEADING_PATTERN.match(line)
        if match and len(match.group(1)) == 1:
            clean = re.sub(r"`([^`]*)`", r"\1", match.group(2).strip())
            clean = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", clean)
            if len(clean) > 42:
                return clean.split("（", 1)[0].split("(", 1)[0].strip() or clean[:42]
            return clean
    return fallback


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


def root_prefix_for(site_rel_path: str) -> str:
    parent = posixpath.dirname(site_rel_path)
    if not parent or parent == ".":
        return ""
    depth = len([segment for segment in parent.split("/") if segment])
    return "../" * depth


def strip_frontmatter(text: str) -> str:
    lines = text.splitlines()
    if not lines or lines[0].strip() != "---":
        return text
    for idx in range(1, len(lines)):
        if lines[idx].strip() == "---":
            return "\n".join(lines[idx + 1 :])
    return text


def rewrite_link_target(
    raw_target: str,
    source_md: Path,
    current_site_path: str,
    repo_root: Path,
    repo_to_site: dict[str, str],
) -> str:
    target = raw_target.strip()
    if not target or target.startswith(("#", "http://", "https://", "mailto:", "data:", "javascript:")):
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
        return target
    if repo_rel in repo_to_site:
        rel_href = posixpath.relpath(repo_to_site[repo_rel], current_dir)
        return f"{rel_href}{frag_suffix}"
    if repo_rel in STATIC_COPY_FILES or repo_rel.startswith("schemas/v1/"):
        rel_href = posixpath.relpath(repo_rel, current_dir)
        return f"{rel_href}{frag_suffix}"
    if resolved.is_dir():
        return f"{GITHUB_REPO_URL}/tree/main/{repo_rel}{frag_suffix}"
    return f"{GITHUB_REPO_URL}/blob/main/{repo_rel}{frag_suffix}"


def render_inline_markdown(
    raw_text: str,
    source_md: Path,
    current_site_path: str,
    repo_root: Path,
    repo_to_site: dict[str, str],
) -> str:
    text = HTML_COMMENT_PATTERN.sub("", raw_text)
    placeholders: dict[str, str] = {}

    def stash(html_fragment: str) -> str:
        token = f"\x00PH{len(placeholders)}\x00"
        placeholders[token] = html_fragment
        return token

    def replace_code(match: re.Match[str]) -> str:
        return stash(f"<code>{html.escape(match.group(1))}</code>")

    text = re.sub(r"`([^`]+)`", replace_code, text)

    def replace_image(match: re.Match[str]) -> str:
        alt_text = html.escape(match.group(1))
        src = rewrite_link_target(match.group(2), source_md, current_site_path, repo_root, repo_to_site)
        return stash(f'<img src="{html.escape(src, quote=True)}" alt="{alt_text}" loading="lazy">')

    text = re.sub(r"!\[([^\]]*)\]\(([^)]+)\)", replace_image, text)

    def replace_link(match: re.Match[str]) -> str:
        label = render_inline_markdown(match.group(1), source_md, current_site_path, repo_root, repo_to_site)
        href = rewrite_link_target(match.group(2), source_md, current_site_path, repo_root, repo_to_site)
        external = href.startswith(("http://", "https://"))
        extra = ' target="_blank" rel="noopener noreferrer"' if external else ""
        return stash(f'<a href="{html.escape(href, quote=True)}"{extra}>{label}</a>')

    text = re.sub(r"\[([^\]]+)\]\(([^)]+)\)", replace_link, text)

    escaped = html.escape(text)
    escaped = re.sub(r"\*\*([^*]+)\*\*", r"<strong>\1</strong>", escaped)
    escaped = re.sub(r"(?<!\*)\*([^*]+)\*(?!\*)", r"<em>\1</em>", escaped)
    for token, fragment in placeholders.items():
        escaped = escaped.replace(token, fragment)
    return escaped


def split_table_row(row_line: str) -> list[str]:
    stripped = row_line.strip()
    if stripped.startswith("|"):
        stripped = stripped[1:]
    if stripped.endswith("|") and not stripped.endswith(r"\|"):
        stripped = stripped[:-1]
    cells: list[str] = []
    current: list[str] = []
    idx = 0
    while idx < len(stripped):
        char = stripped[idx]
        if char == "\\" and idx + 1 < len(stripped) and stripped[idx + 1] == "|":
            current.append("|")
            idx += 2
            continue
        if char == "|":
            cells.append("".join(current).strip())
            current = []
            idx += 1
            continue
        current.append(char)
        idx += 1
    cells.append("".join(current).strip())
    return cells


def render_code_block(code_text: str, language: str) -> str:
    lang = language.strip().lower()
    if lang == "mermaid":
        return f'<pre class="mermaid">{html.escape(code_text)}</pre>'
    lang_label = html.escape(lang or "text")
    highlighted = highlight_code(code_text, lang)
    return (
        '<div class="code-wrap">'
        f'<div class="code-bar"><span class="code-lang">{lang_label}</span>'
        f'<button type="button" class="copy-btn">{svg_icon("copy")}<span class="copy-label">Copy</span></button></div>'
        f'<pre><code class="language-{lang_label}">{highlighted}</code></pre>'
        "</div>"
    )


def convert_markdown_to_html(
    markdown_text: str,
    source_md: Path,
    current_site_path: str,
    repo_root: Path,
    repo_to_site: dict[str, str],
) -> tuple[str, str, list[tuple[int, str, str]], str]:
    body_text = strip_frontmatter(markdown_text)
    lines = body_text.splitlines()
    blocks: list[str] = []
    toc: list[tuple[int, str, str]] = []
    slug_counts: dict[str, int] = {}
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
        if fence_match:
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
            blocks.append(render_code_block("\n".join(code_lines), info))
            continue

        heading_match = HEADING_PATTERN.match(line)
        if heading_match:
            level = len(heading_match.group(1))
            heading_raw = heading_match.group(2).strip()
            slug = unique_slug(heading_raw)
            heading_html = render_inline_markdown(heading_raw, source_md, current_site_path, repo_root, repo_to_site)
            if level == 1 and not found_title:
                title = re.sub(r"`([^`]*)`", r"\1", heading_raw)
                title = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", title)
                found_title = True
            anchor_html = ""
            if level in (2, 3):
                toc.append((level, heading_raw, slug))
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
                    "\n".join(inner_lines), source_md, current_site_path, repo_root, repo_to_site
                )
                blocks.append(
                    f'<div class="alert alert-{alert_kind}">'
                    f'<div class="alert-title">{svg_icon(alert_kind)}<span>{alert_kind.upper()}</span></div>'
                    f"{inner_html}</div>"
                )
            else:
                inner_html, _, _, _ = convert_markdown_to_html(
                    "\n".join(quote_lines), source_md, current_site_path, repo_root, repo_to_site
                )
                blocks.append(f"<blockquote>{inner_html}</blockquote>")
            continue

        if "|" in line and idx + 1 < len(lines):
            sep_cells = split_table_row(lines[idx + 1])
            if sep_cells and all(TABLE_SEP_PATTERN.fullmatch(cell.strip()) for cell in sep_cells if cell.strip()):
                header_cells = split_table_row(line)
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
                next_sep = split_table_row(lines[idx + 1])
                if next_sep and all(TABLE_SEP_PATTERN.fullmatch(cell.strip()) for cell in next_sep if cell.strip()):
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


def build_sidebar_html(
    map_entries: list[tuple[str, str, str]],
    display_titles: dict[str, str],
    current_site_path: str,
    prefix: str,
) -> str:
    sections: dict[str, list[tuple[str, str]]] = {
        "Portal": [
            ("Home", "index.html"),
            ("Playground", "playground/index.html"),
            ("Error Explorer", "errors/index.html"),
            ("Schema Browser", "schemas/index.html"),
        ]
    }
    for repo_rel, site_rel, category in map_entries:
        label = display_titles.get(site_rel, Path(repo_rel).stem)
        sections.setdefault(category, []).append((label, site_rel))

    parts: list[str] = ['<aside class="sidebar" id="sidebar" aria-label="Documentation navigation">']
    for section_title, items in sections.items():
        parts.append(
            f'<div class="sidebar-head"><p class="rail-title">{html.escape(section_title)}</p>'
            f'<span class="sidebar-count">{len(items)}</span></div><ul>'
        )
        for label, target_site_path in items:
            active = ' class="active"' if target_site_path == current_site_path else ""
            parts.append(f'<li><a href="{prefix}{target_site_path}"{active}>{html.escape(label)}</a></li>')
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
) -> str:
    prefix = root_prefix_for(site_rel_path)
    canonical_path = "" if site_rel_path == "index.html" else site_rel_path
    canonical_url = f"{base_url.rstrip('/')}/{canonical_path}"
    desc = description or "gdpm & gdx: Zero-dependency C++20 native package manager and ephemeral tool runner for Godot 4.7.2."
    nav_items = (
        ("Overview", "overview.html"),
        ("Docs", "docs/index.html"),
        ("Playground", "playground/index.html"),
        ("Errors", "errors/index.html"),
        ("Schemas", "schemas/index.html"),
        ("Skill", "skills/gdpm/index.html"),
    )
    nav_html = "".join(
        f'<a href="{prefix}{path}" class="{"active" if path == site_rel_path else ""}">{label}</a>'
        for label, path in nav_items
    )
    layout_class = "layout full-width" if full_width else "layout"
    sidebar_html = "" if full_width else build_sidebar_html(map_entries, display_titles, site_rel_path, prefix)
    progress_html = "" if full_width else '<div class="read-progress" id="read-progress" aria-hidden="true"></div>'
    toc_html = ""
    if not full_width:
        if toc:
            toc_items = "".join(
                f'<li class="level-{level}"><a href="#{html.escape(slug, quote=True)}">{html.escape(label)}</a></li>'
                for level, label, slug in toc
            )
            toc_html = f'<nav class="toc" aria-label="On this page"><p class="rail-title">On this page</p><ul>{toc_items}</ul></nav>'
        else:
            toc_html = (
                '<nav class="toc" aria-label="Resources"><p class="rail-title">Resources</p><ul>'
                f'<li><a href="{prefix}llms.txt">llms.txt</a></li>'
                f'<li><a href="{prefix}api/ssot.json">api/ssot.json</a></li>'
                f'<li><a href="{GITHUB_REPO_URL}" target="_blank" rel="noopener noreferrer">GitHub</a></li>'
                "</ul></nav>"
            )

    meta_bar_html = ""
    if not full_width and site_rel_path != "index.html":
        crumbs = [f'<a href="{prefix}index.html">Home</a>']
        if category:
            crumbs.append(f"<span>/</span><span>{html.escape(category)}</span>")
        crumbs.append(f"<span>/</span><span>{html.escape(display_titles.get(site_rel_path, title))}</span>")
        right_parts: list[str] = []
        if reading_minutes > 0:
            right_parts.append(f"<span>{reading_minutes} min read</span>")
        if source_repo_rel:
            right_parts.append(
                f'<a href="{GITHUB_REPO_URL}/blob/main/{source_repo_rel}" target="_blank" rel="noopener noreferrer">'
                f'<span>View source</span>{svg_icon("external")}</a>'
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
                f'<a class="prev" href="{prefix}{prev_page[1]}">'
                f'<small>{svg_icon("arrow-left")}<span>Previous</span></small>'
                f"<strong>{html.escape(prev_page[0])}</strong></a>"
            )
        if next_page:
            links.append(
                f'<a class="next" href="{prefix}{next_page[1]}">'
                f'<small><span>Next</span>{svg_icon("arrow-right")}</small>'
                f"<strong>{html.escape(next_page[0])}</strong></a>"
            )
        pager_html = f'<nav class="pager" aria-label="Page pagination">{"".join(links)}</nav>'

    cat_buttons = "".join(
        f'<button type="button" class="cat-chip{" active" if val == "all" else ""}" data-cat="{val}">{label}</button>'
        for val, label in (
            ("all", "All"),
            ("Specifications", "Specs"),
            ("Error Code", "Errors"),
            ("CLI Command", "CLI"),
            ("MCP Tool", "MCP"),
            ("ADRs", "ADRs"),
            ("Agent Skill", "Skill"),
        )
    )

    return f"""<!DOCTYPE html>
<html lang="en">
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
  <link rel="icon" type="image/svg+xml" href="{prefix}assets/favicon.svg">
  <link rel="preconnect" href="https://fonts.googleapis.com">
  <link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>
  <link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=JetBrains+Mono:wght@400;500;600&family=Schibsted+Grotesk:wght@400;500;600;700;800&display=swap">
  <link rel="stylesheet" href="{prefix}assets/site.css">
  {extra_head_html}
</head>
<body data-root-prefix="{prefix}">
  <a class="skip-link" href="#main-content">Skip to content</a>
  <header class="topbar">
    <div class="brand-group">
      <button type="button" class="btn menu-toggle" id="menu-toggle" aria-label="Toggle navigation" aria-expanded="false">{svg_icon("menu")}</button>
      <a class="brand" href="{prefix}index.html"><img src="{prefix}assets/favicon.svg" alt="gdpm logo"><span>gdpm</span></a>
    </div>
    <nav class="top-links" aria-label="Primary">{nav_html}</nav>
    <div class="top-actions">
      <button type="button" class="btn" id="search-open" aria-label="Open search">{svg_icon("search")}<span>Search</span><kbd>/</kbd></button>
      <button type="button" class="btn btn-quiet" id="theme-toggle" aria-label="Toggle color theme"><span class="theme-label">Dark</span></button>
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
      <span>gdpm &amp; gdx for Godot 4.7.2 · Deterministic SSOT documentation</span>
      <div class="footer-links">
        <a href="{prefix}llms.txt">llms.txt</a>
        <a href="{prefix}api/ssot.json">api/ssot.json</a>
        <a href="{prefix}schemas/index.html">Schemas</a>
        <a href="{prefix}errors/index.html">Errors</a>
        <a href="{prefix}LICENSE">MIT License</a>
      </div>
    </div>
  </footer>
  <div class="search-backdrop" id="search-backdrop" role="dialog" aria-modal="true" aria-label="Search documentation">
    <div class="search-modal">
      <div class="search-head">
        {svg_icon("search")}
        <input class="input" id="search-input" type="search" placeholder="Search docs, ERR_* codes, CLI commands, MCP tools...">
        <button type="button" class="btn btn-quiet" id="search-close" aria-label="Close search"><kbd>Esc</kbd></button>
      </div>
      <div class="search-cats">{cat_buttons}</div>
      <div class="search-results" id="search-results"></div>
      <div class="search-foot"><span>Arrow keys to navigate · Enter to open</span><span>Press / or ⌘K anytime</span></div>
    </div>
  </div>
  <script src="{prefix}assets/site.js" defer></script>
  {extra_scripts_html}
</body>
</html>
"""


def build_ssot_payload(repo_root: Path, base_url: str) -> dict[str, object]:
    schemas = generate_docs.parse_schemas(repo_root)
    c_exports = generate_docs.parse_c_abi_exports(repo_root)
    error_codes = generate_docs.parse_error_catalog(repo_root)
    mcp_surface = generate_docs.parse_mcp_surface(repo_root)
    cli_commands = generate_docs.parse_cli_commands(repo_root)
    test_suites = generate_docs.extract_test_suites(repo_root)
    total_tests = sum(int(suite["count"]) for suite in test_suites)
    harnesses = sorted(doctor_agents.HARNESS_SPECS.keys())
    return {
        "project": "gdpm",
        "base_url": base_url.rstrip("/"),
        "repository": GITHUB_REPO_URL,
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


def render_landing_body(ssot: dict[str, object]) -> str:
    inv = ssot["invariants"]
    assert isinstance(inv, dict)
    surfaces = [
        ("cli", "Native CLI", "Zero-runtime C++20 single binary", "bash", "gdpm init --template addon\ngdpm add @godot/ui@^2.1.0 --json\ngdpm install --ci\ngdpm store verify --json"),
        ("gdx", "gdx Runner", "3-tier ephemeral tool execution", "bash", "gdx --version\ngdx @tools/format -- --check addons/my_game"),
        ("mcp", "MCP Server", "stdio JSON-RPC 2.0 · --read-only default", "bash", "python3 scripts/gdpm_mcp_launcher.py --project . --read-only"),
        ("python", "Python SDK", "ctypes over 7-export libgdpm_core C ABI", "python", 'from gdpm import GdpmClient\nclient = GdpmClient()\nplan = client.plan_install(".")\nprint(plan)'),
        ("nodejs", "Node.js SDK", "ESM wrapper over native core / CLI", "ts", 'import { GdpmClient } from "./bindings/nodejs/index.mjs";\nconst client = new GdpmClient();\nconst result = await client.validateMany(["godot.json"]);'),
        ("rust", "Rust Crate", "Safe FFI wrapper (bindings/rust/)", "rust", 'use gdpm::GdpmClient;\nlet client = GdpmClient::new()?;\nlet status = client.validate_many(&["godot.json"])?;'),
        ("go", "Go Module", "cgo + wazero dual backend (bindings/go/)", "go", 'client, err := gdpm.NewClient()\nplan, err := client.PlanInstall(".")'),
        ("csharp", "C# .NET 10", "P/Invoke bindings for Godot_mono", "csharp", 'using Gdpm.Bindings;\nusing var client = new GdpmClient();\nvar outJson = client.ExportPrepare(checkOnly: true);'),
        ("gdext", "GDExtension", "In-process C++20 addon bridge", "ini", '[configuration]\nentry_symbol = "gdpm_library_init"\ncompatibility_minimum = "4.7"'),
        ("wasm", "WASM / WASI", "Browser & sandboxed core compilation target", "bash", "python3 scripts/build_wasm.py --out build/wasm\nnode tests/test_wasm_runtime.mjs build/wasm"),
        ("gdscript", "Pure GDScript", "Zero-binary Godot 4.7.2 fallback", "bash", "godot --headless --script addons/gdpm/cli/gdpm_cli.gd -- --help"),
        ("docker", "Docker OCI", "Non-root multi-stage slim & Godot CI images", "bash", "docker build -f docker/slim.Dockerfile -t gdpm:slim .\ndocker run --rm gdpm:slim --version"),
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
        f"{render_code_block(code, lang)}</div>"
        for idx, (key, label, layer, lang, code) in enumerate(surfaces)
    )

    verify_cmd = "python3 scripts/verify_local.py"
    return f"""
<section class="masthead">
  <div>
    <h1>gdpm &amp; gdx</h1>
    <p class="masthead-lead">Zero-dependency C++20 native package manager, volume-sharded SHA-256 CAS deduplication engine, and ephemeral tool runner for Godot 4.7.2, unified across eleven runtime surfaces from one deterministic SSOT.</p>
    <div class="masthead-actions">
      <a class="btn btn-primary" href="playground/index.html"><span>Try WASM Playground</span>{svg_icon("arrow-right")}</a>
      <a class="btn" href="docs/index.html">Documentation Hub</a>
      <a class="btn" href="errors/index.html">Error Explorer</a>
      <a class="btn" href="schemas/index.html">Schema Browser</a>
    </div>
    <div class="cmd-strip">
      <code>{html.escape(verify_cmd)}</code>
      <button type="button" class="copy-btn" data-copy-text="{html.escape(verify_cmd, quote=True)}">{svg_icon("copy")}<span class="copy-label">Copy</span></button>
    </div>
  </div>
  <dl class="ledger" aria-label="Verified specification invariants">
    <div class="ledger-row"><dt>Core Engine</dt><dd>C++20 · 0 runtime deps</dd></div>
    <div class="ledger-row"><dt>C ABI Surface</dt><dd>{inv["c_abi_exports"]} exported functions</dd></div>
    <div class="ledger-row"><dt>JSON Schemas</dt><dd>{inv["schemas"]} · Draft 2020-12</dd></div>
    <div class="ledger-row"><dt>Canonical Errors</dt><dd>{inv["error_codes"]} ERR_* codes</dd></div>
    <div class="ledger-row"><dt>MCP Protocol</dt><dd>{inv["mcp_tools"]} tools · {inv["mcp_resources"]} res · {inv["mcp_prompts"]} prompts</dd></div>
    <div class="ledger-row"><dt>Agent Harnesses</dt><dd>{inv["harnesses"]} configured platforms</dd></div>
    <div class="ledger-row"><dt>Latency Budgets</dt><dd>BM-01 ≤ 50ms · BM-02 ≤ 80ms</dd></div>
    <div class="ledger-row"><dt>Verification</dt><dd>T1–T{inv["tests"]} (Release + ASan)</dd></div>
  </dl>
</section>

<section class="portal-section">
  <div class="section-head">
    <h2>One core, every entrypoint</h2>
    <p>Inspect how the same lockfile, schema validators, and CAS storage contract surface across native binaries, Godot runtimes, SDKs, MCP, and containers.</p>
  </div>
  <div class="surface-matrix" data-surface-matrix="entrypoints">
    <div class="surface-nav" role="tablist" aria-label="Entrypoint surfaces">{nav_buttons}</div>
    <div class="surface-pane">{panels}</div>
  </div>
</section>

<section class="portal-section">
  <div class="section-head">
    <h2>Reading index by role</h2>
    <p>Follow the shortest path to the specification that answers your task.</p>
  </div>
  <div class="role-list">
    <div class="role-row">
      <h3>Godot Developer</h3>
      <p>Declarative <code>godot.json</code> manifests, deterministic lockfiles, CAS linking, and ephemeral <code>gdx</code> execution.</p>
      <div class="role-links"><a href="docs/manifests-and-resolution.html">Manifests</a><a href="docs/cli-and-ci.html">CLI &amp; CI</a><a href="docs/gdx-runner.html">gdx Runner</a></div>
    </div>
    <div class="role-row">
      <h3>Core &amp; Binding Engineer</h3>
      <p>Zero-dependency C++20 kernel, 7-export C ABI, storage deduplication, performance budgets, and ADRs.</p>
      <div class="role-links"><a href="docs/architecture.html">Architecture</a><a href="docs/storage-and-linking.html">Storage</a><a href="docs/adr/0001-single-core-eleven-entrypoints.html">ADRs</a></div>
    </div>
    <div class="role-row">
      <h3>AI Agent &amp; MCP Integrator</h3>
      <p>Read-only MCP defaults, single-use TOCTOU <code>plan_hash</code>, 8-harness setups, and Code Mode recipes.</p>
      <div class="role-links"><a href="docs/agent-integration.html">Agent Spec</a><a href="skills/gdpm/index.html">Skill</a><a href="errors/index.html">Errors</a></div>
    </div>
    <div class="role-row">
      <h3>Security &amp; CI Maintainer</h3>
      <p>ZIP traversal defenses, <code>is_link()</code> guards, secret redaction, and SHA-pinned Node-24 workflows.</p>
      <div class="role-links"><a href="docs/security-and-roadmap.html">Security</a><a href="docs/testing-and-verification.html">Verification</a><a href="SECURITY.html">Policy</a></div>
    </div>
  </div>
</section>

<section class="portal-section">
  <div class="section-head">
    <h2>Machine-readable index</h2>
    <p>Direct endpoints for automation, CI checks, and LLM context loaders.</p>
  </div>
  <div class="resource-strip">
    <a class="resource-link" href="api/ssot.json"><strong>SSOT API</strong><span>api/ssot.json</span></a>
    <a class="resource-link" href="search-index.json"><strong>Search Index</strong><span>search-index.json</span></a>
    <a class="resource-link" href="llms.txt"><strong>LLM Manifest</strong><span>llms.txt</span></a>
    <a class="resource-link" href="schemas/index.html"><strong>JSON Schemas</strong><span>schemas/v1/</span></a>
    <a class="resource-link" href="docs/reference-matrix.html"><strong>Reference Matrix</strong><span>docs/reference-matrix.html</span></a>
  </div>
</section>
"""


def render_errors_body(ssot: dict[str, object]) -> str:
    error_codes = ssot["error_codes"]
    assert isinstance(error_codes, list)
    safe_count = sum(1 for entry in error_codes if entry["safe_auto"])
    manual_count = len(error_codes) - safe_count
    exit_codes = sorted({int(entry["exit_code"]) for entry in error_codes})
    exit_options = "".join(f'<option value="{code}">Exit {code}</option>' for code in exit_codes)
    rows: list[str] = []
    for entry in error_codes:
        code = str(entry["code"])
        is_auto = "true" if entry["safe_auto"] else "false"
        badge_cls = "badge-ok" if entry["safe_auto"] else "badge-manual"
        badge_txt = "safe_auto" if entry["safe_auto"] else "manual"
        raw_cmd = str(entry["command"]) if entry["command"] else ""
        if raw_cmd:
            cmd_html = (
                f'<span class="inline-cmd"><code>{html.escape(raw_cmd)}</code>'
                f'<button type="button" class="copy-btn" data-copy-text="{html.escape(raw_cmd, quote=True)}" '
                f'aria-label="Copy remediation command for {html.escape(code, quote=True)}">'
                f'{svg_icon("copy")}<span class="copy-label">Copy</span></button></span>'
            )
        else:
            cmd_html = "-"
        rows.append(
            f'<tr id="{html.escape(code, quote=True)}" data-auto="{is_auto}" data-exit="{entry["exit_code"]}">'
            f'<td><a class="err-code-link" href="#{html.escape(code, quote=True)}"><code>{html.escape(code)}</code></a></td>'
            f'<td>{entry["exit_code"]}</td>'
            f'<td><code>{html.escape(str(entry["action"]))}</code></td>'
            f'<td><span class="badge {badge_cls}">{badge_txt}</span></td>'
            f'<td>{html.escape(str(entry["description"]))}</td>'
            f"<td>{cmd_html}</td>"
            "</tr>"
        )
    return f"""
<h1>Canonical Error Explorer</h1>
<p>Every canonical <code>ERR_*</code> code emitted by <code>libgdpm_core</code>, extracted directly from <code>core_cpp/src/agent_support.hpp</code> with stable anchor permalinks.</p>
<div class="summary-strip">
  <span><strong>{len(error_codes)}</strong>Total codes</span>
  <span><strong>{safe_count}</strong>safe_auto</span>
  <span><strong>{manual_count}</strong>manual</span>
  <span><strong>{len(exit_codes)}</strong>Exit codes ({", ".join(str(c) for c in exit_codes)})</span>
</div>
<div class="filter-bar">
  <div class="seg-group" role="group" aria-label="Filter by remediation mode">
    <button type="button" class="seg-btn active" data-auto-filter="all">All</button>
    <button type="button" class="seg-btn" data-auto-filter="true">safe_auto</button>
    <button type="button" class="seg-btn" data-auto-filter="false">manual</button>
  </div>
  <input class="input" id="error-filter-input" type="search" placeholder="Filter by code, action, description, or command...">
  <select class="btn" id="error-filter-exit" aria-label="Filter by exit code">
    <option value="all">All exit codes</option>
    {exit_options}
  </select>
  <span class="badge" id="error-count">{len(error_codes)} / {len(error_codes)}</span>
</div>
<div class="table-wrap">
  <table id="error-table">
    <thead><tr><th>Code</th><th>Exit</th><th>Action</th><th>Mode</th><th>Description</th><th>Recommended Command</th></tr></thead>
    <tbody>
      {"".join(rows)}
      <tr id="error-empty-row" style="display:none"><td colspan="6">No error codes match the current filter. <button type="button" class="btn" id="error-reset" style="margin-left:0.5rem">Reset filters</button></td></tr>
    </tbody>
  </table>
</div>
"""


def render_schemas_body(ssot: dict[str, object], repo_root: Path) -> str:
    schemas = ssot["schemas"]
    assert isinstance(schemas, list)
    items: list[str] = []
    for schema in schemas:
        filename = str(schema["filename"])
        target = str(schema["target"])
        strict = not bool(schema["additional_properties"])
        strict_badge = '<span class="badge badge-strict">Strict · additionalProperties: false</span>' if strict else '<span class="badge">Extensible</span>'
        req_html = " ".join(f"<code>{html.escape(str(field))}</code>" for field in schema["required"])
        validate_cmd = f"gdpm validate --schema {target} <file.json> --json"
        raw_schema = (repo_root / "schemas" / "v1" / filename).read_text(encoding="utf-8")
        schema_id = str(schema["id"])
        items.append(
            f'<section class="schema-item" id="{html.escape(target, quote=True)}">'
            f'<div class="schema-head"><h2>{html.escape(filename)}</h2>{strict_badge}</div>'
            f"<p>{html.escape(str(schema['title']))}</p>"
            f'<div class="schema-meta">'
            f'<span><strong>$id:</strong> <code>{html.escape(schema_id)}</code></span>'
            f'<button type="button" class="copy-btn" data-copy-text="{html.escape(schema_id, quote=True)}">{svg_icon("copy")}<span class="copy-label">Copy $id</span></button>'
            "</div>"
            f'<div class="schema-req"><strong>Required:</strong> {req_html}</div>'
            f'<div class="schema-actions">'
            f'<a class="btn btn-primary" href="../schemas/v1/{html.escape(filename, quote=True)}">{svg_icon("download")}<span>Download JSON</span></a>'
            f'<button type="button" class="btn" data-copy-text="{html.escape(validate_cmd, quote=True)}">{svg_icon("copy")}<span class="copy-label">Copy validate command</span></button>'
            "</div>"
            f'<details class="schema-viewer"><summary>Inspect JSON Schema</summary>{render_code_block(raw_schema, "json")}</details>'
            "</section>"
        )
    return f"""
<h1>JSON Schema Browser</h1>
<p>Verbatim-mirrored Draft 2020-12 contracts from <code>schemas/v1/</code> used identically by native CLI validators, MCP envelopes, GDScript fallback, and language SDKs.</p>
<div class="schema-list">{"".join(items)}</div>
"""


def render_playground_body(ssot: dict[str, object]) -> str:
    inv = ssot["invariants"]
    assert isinstance(inv, dict)
    return f"""
<div class="pg-wrap">
  <header class="pg-header">
    <div>
      <h1>WASM Playground</h1>
      <p>Run the real C++20 <code>libgdpm_core</code> engine directly in your browser via single-threaded WebAssembly inside a Web Worker with a mounted <code>VFS + OPFS</code> filesystem that persists <code>/workspace</code> and <code>/store</code> CAS across reloads.</p>
    </div>
    <div class="pg-status-row">
      <span class="pg-status-badge" id="pg-status" data-state="loading" role="status" aria-live="polite">
        <span class="pg-status-dot" aria-hidden="true"></span>
        <span id="pg-status-text">Initializing WASM…</span>
      </span>
      <span class="pg-status-badge" id="pg-vfs-status" data-state="loading">
        <span class="pg-status-dot" aria-hidden="true"></span>
        <span id="pg-vfs-status-text">Probing OPFS…</span>
      </span>
      <a class="btn btn-quiet" href="../errors/index.html">Error Explorer</a>
    </div>
  </header>

  <div class="pg-toolbar">
    <div class="pg-field">
      <label for="pg-scenario">Scenario</label>
      <select class="pg-select" id="pg-scenario"></select>
    </div>
    <div class="pg-field">
      <label for="pg-host-godot">Host Godot</label>
      <input class="pg-select" id="pg-host-godot" type="text" value="4.7.2" size="7" aria-label="Simulated host Godot version">
    </div>
    <div class="pg-field">
      <label for="pg-host-flavor">Flavor</label>
      <select class="pg-select" id="pg-host-flavor">
        <option value="standard">standard</option>
        <option value="mono">mono</option>
      </select>
    </div>
    <div class="pg-field">
      <label for="pg-vfs-backend">VFS</label>
      <select class="pg-select" id="pg-vfs-backend">
        <option value="opfs">OPFS (Persistent)</option>
        <option value="memfs">MEMFS (Ephemeral)</option>
      </select>
    </div>
    <div class="pg-toolbar-spacer"></div>
    <button type="button" class="pg-mini-btn" id="pg-vfs-sync">Sync OPFS</button>
    <button type="button" class="pg-mini-btn" id="pg-vfs-clear">Clear OPFS</button>
    <button type="button" class="pg-mini-btn" id="pg-tamper-cas">Tamper CAS Blob</button>
    <button type="button" class="pg-mini-btn" id="pg-share">Share URL</button>
    <button type="button" class="pg-mini-btn" id="pg-reset">Reset</button>
  </div>

  <div class="pg-banner" id="pg-banner" role="alert"></div>

  <section class="pg-grid" aria-label="Interactive WASM workbench">
    <div class="pg-panel pg-files-panel">
      <div class="pg-panel-head">
        <p class="pg-panel-title">VFS Files</p>
        <div class="pg-panel-actions">
          <button type="button" class="pg-mini-btn" id="pg-new-file">New File</button>
        </div>
      </div>
      <div class="pg-file-tree" id="pg-file-tree"></div>
    </div>

    <div class="pg-panel">
      <div class="pg-panel-head">
        <p class="pg-panel-title">File Editor</p>
        <div class="pg-panel-actions">
          <button type="button" class="pg-mini-btn" id="pg-save-file">Save</button>
          <button type="button" class="pg-mini-btn" id="pg-delete-file">Delete</button>
        </div>
      </div>
      <div class="pg-editor-meta">
        <span id="pg-editor-path">/workspace/godot.json</span>
        <span id="pg-editor-size">0B</span>
      </div>
      <textarea class="pg-textarea" id="pg-editor" spellcheck="false" aria-label="Virtual file editor"></textarea>
    </div>

    <div class="pg-panel">
      <div class="pg-panel-head">
        <p class="pg-panel-title">Output</p>
        <div class="pg-tab-bar" role="tablist" aria-label="Output views">
          <button type="button" class="pg-tab active" data-pg-tab="summary" role="tab" aria-selected="true">Summary</button>
          <button type="button" class="pg-tab" data-pg-tab="json" role="tab" aria-selected="false">JSON</button>
          <button type="button" class="pg-tab" data-pg-tab="history" role="tab" aria-selected="false">History</button>
          <button type="button" class="pg-tab" data-pg-tab="vfs" role="tab" aria-selected="false">VFS / OPFS</button>
        </div>
      </div>
      <div class="pg-output-meta" id="pg-output-meta">
        <span class="badge">waiting</span>
      </div>
      <div class="pg-out-pane active" data-pg-pane="summary" id="pg-summary-output"></div>
      <div class="pg-out-pane" data-pg-pane="json">
        <div style="display:flex;justify-content:flex-end;margin-bottom:0.5rem">
          <button type="button" class="pg-mini-btn" id="pg-copy-json">Copy JSON</button>
        </div>
        <pre class="pg-json-pre" id="pg-json-output"></pre>
      </div>
      <div class="pg-out-pane" data-pg-pane="history" id="pg-history-output"></div>
      <div class="pg-out-pane" data-pg-pane="vfs" id="pg-vfs-output"></div>
    </div>
  </section>

  <section class="pg-cmd-bar" aria-label="Command runner">
    <div class="pg-cmd-row">
      <input class="pg-cmd-input" id="pg-cmd-input" type="text" value="gdpm install" spellcheck="false" aria-label="gdpm or gdx command">
      <button type="button" class="btn btn-primary" id="pg-run-btn">Run</button>
      <button type="button" class="btn" id="pg-mode-toggle">Raw JSON</button>
    </div>
    <div class="pg-quick-cmds" id="pg-quick-cmds"></div>
    <div class="pg-raw-wrap" id="pg-raw-wrap">
      <textarea class="pg-raw-json" id="pg-raw-json" spellcheck="false" aria-label="Raw JSON request payload"></textarea>
    </div>
  </section>

  <section class="pg-notes-section" aria-label="Sandbox notes">
    <h2>How this sandbox works</h2>
    <div class="pg-notes">
      <div class="pg-note-item">
        <h3>Real C++20 Kernel</h3>
        <p>Compiled directly from <code>core_cpp/</code> with <code>{inv["schemas"]}</code> embedded Draft 2020-12 schemas, <code>{inv["error_codes"]}</code> canonical <code>ERR_*</code> codes, and <code>zip_guard.hpp</code>.</p>
      </div>
      <div class="pg-note-item">
        <h3>Mounted VFS + OPFS</h3>
        <p>Mounts <code>/workspace</code> and <code>/store</code> via <code>FS.mount</code> + <code>FS.syncfs</code> backed by <code>createSyncAccessHandle()</code> in a Web Worker — zero COOP/COEP headers required.</p>
      </div>
      <div class="pg-note-item">
        <h3>Offline Virtual Registry</h3>
        <p>On boot, <code>gdpm pack</code> builds real deterministic ZIP archives under <code>/registry/archives/</code> served via <code>file:///registry/index.json</code>. Direct HTTP(S) is disabled in-browser.</p>
      </div>
    </div>
  </section>
</div>
"""


def render_404_body() -> str:
    return f"""
<section class="not-found">
  <h1>404: Page not found</h1>
  <p>The requested path does not exist on this GitHub Pages portal. Open search to jump directly to specifications, error codes, CLI commands, or MCP tools.</p>
  <div class="masthead-actions">
    <a class="btn btn-primary" href="index.html">Back to Home</a>
    <a class="btn" href="docs/index.html">Documentation Hub</a>
    <a class="btn" href="errors/index.html">Error Explorer</a>
  </div>
</section>
"""


def build_site(
    repo_root: Path,
    out_dir: Path,
    base_url: str,
    wasm_dir: Path | None = None,
) -> dict[str, object]:
    repo_root = repo_root.resolve()
    out_dir = out_dir.resolve()
    normalized_base = base_url.rstrip("/")

    if out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "assets").mkdir(parents=True, exist_ok=True)
    (out_dir / "api").mkdir(parents=True, exist_ok=True)
    (out_dir / "errors").mkdir(parents=True, exist_ok=True)
    (out_dir / "schemas" / "v1").mkdir(parents=True, exist_ok=True)
    (out_dir / "playground").mkdir(parents=True, exist_ok=True)

    (out_dir / ".nojekyll").write_text("", encoding="utf-8", newline="\n")
    (out_dir / "assets" / "favicon.svg").write_text(FAVICON_SVG, encoding="utf-8", newline="\n")
    (out_dir / "assets" / "site.css").write_text(SITE_CSS, encoding="utf-8", newline="\n")
    (out_dir / "assets" / "site.js").write_text(SITE_JS, encoding="utf-8", newline="\n")

    for pg_file in PLAYGROUND_STATIC_FILES:
        src_pg = repo_root / "web" / "playground" / pg_file
        shutil.copyfile(src_pg, out_dir / "playground" / pg_file)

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

    ssot = build_ssot_payload(repo_root, normalized_base)
    (out_dir / "api" / "ssot.json").write_text(
        json.dumps(ssot, indent=2, sort_keys=True, ensure_ascii=False) + "\n",
        encoding="utf-8",
        newline="\n",
    )

    map_entries = build_repo_to_site_map(repo_root)
    repo_to_site = {repo_rel: site_rel for repo_rel, site_rel, _category in map_entries}
    display_titles: dict[str, str] = {}
    for repo_rel, site_rel, _category in map_entries:
        raw_md = (repo_root / repo_rel).read_text(encoding="utf-8")
        if repo_rel == "README.md":
            display_titles[site_rel] = "Project Overview"
        elif repo_rel == "docs/README.md":
            display_titles[site_rel] = "Documentation Hub"
        elif repo_rel == "skills/gdpm/SKILL.md":
            display_titles[site_rel] = "gdpm Skill"
        else:
            display_titles[site_rel] = extract_display_title(raw_md, Path(repo_rel).stem)

    search_entries: list[dict[str, object]] = [
        {
            "title": "gdpm Portal Home",
            "path": "index.html",
            "category": "Portal",
            "summary": "Archival portal, verified invariant ledger, and entrypoint surface matrix.",
            "headings": ["One core, every entrypoint", "Reading index by role"],
            "keywords": ["godot", "gdpm", "gdx", "mcp", "cas"],
        },
        {
            "title": "WASM Playground",
            "path": "playground/index.html",
            "category": "Portal",
            "summary": "Interactive browser sandbox running real C++20 libgdpm_core WASM with mounted VFS + OPFS persistence.",
            "headings": ["WASM Playground"],
            "keywords": ["wasm", "vfs", "opfs", "playground", "sandbox", "memfs", "browser", "emscripten"],
        },
        {
            "title": "Canonical Error Explorer",
            "path": "errors/index.html",
            "category": "Portal",
            "summary": "Interactive filterable catalog of all 23 ERR_* codes with permalinks.",
            "headings": ["Canonical Error Explorer"],
            "keywords": ["error", "remediation", "exit_code"],
        },
        {
            "title": "JSON Schema Browser",
            "path": "schemas/index.html",
            "category": "Portal",
            "summary": "All 7 Draft 2020-12 JSON Schemas with inline viewer and downloads.",
            "headings": ["JSON Schema Browser"],
            "keywords": ["schema", "draft-2020-12", "validation"],
        },
    ]

    sitemap_paths = ["index.html", "playground/index.html", "errors/index.html", "schemas/index.html"]

    index_html = render_page_shell(
        title="Home",
        body_html=render_landing_body(ssot),
        site_rel_path="index.html",
        base_url=normalized_base,
        map_entries=map_entries,
        display_titles=display_titles,
        full_width=True,
    )
    (out_dir / "index.html").write_text(index_html, encoding="utf-8", newline="\n")

    not_found_html = render_page_shell(
        title="404 Not Found",
        body_html=render_404_body(),
        site_rel_path="404.html",
        base_url=normalized_base,
        map_entries=map_entries,
        display_titles=display_titles,
        full_width=True,
    )
    (out_dir / "404.html").write_text(not_found_html, encoding="utf-8", newline="\n")

    errors_html = render_page_shell(
        title="Error Explorer",
        body_html=render_errors_body(ssot),
        site_rel_path="errors/index.html",
        base_url=normalized_base,
        map_entries=map_entries,
        display_titles=display_titles,
        full_width=True,
    )
    (out_dir / "errors" / "index.html").write_text(errors_html, encoding="utf-8", newline="\n")

    schemas_html = render_page_shell(
        title="Schema Browser",
        body_html=render_schemas_body(ssot, repo_root),
        site_rel_path="schemas/index.html",
        base_url=normalized_base,
        map_entries=map_entries,
        display_titles=display_titles,
        full_width=True,
    )
    (out_dir / "schemas" / "index.html").write_text(schemas_html, encoding="utf-8", newline="\n")

    playground_html = render_page_shell(
        title="WASM Playground",
        body_html=render_playground_body(ssot),
        site_rel_path="playground/index.html",
        base_url=normalized_base,
        map_entries=map_entries,
        display_titles=display_titles,
        description="Interactive browser playground running real C++20 libgdpm_core compiled to WebAssembly.",
        full_width=True,
        extra_head_html='<link rel="stylesheet" href="playground.css">',
        extra_scripts_html='<script src="playground.js" defer></script>',
    )
    (out_dir / "playground" / "index.html").write_text(playground_html, encoding="utf-8", newline="\n")

    for idx, (repo_rel, site_rel, category) in enumerate(map_entries):
        source_md = repo_root / repo_rel
        raw_md = source_md.read_text(encoding="utf-8")
        title, content_html, toc, summary = convert_markdown_to_html(
            raw_md, source_md, site_rel, repo_root, repo_to_site
        )
        prev_page = None
        if idx > 0:
            prev_site = map_entries[idx - 1][1]
            prev_page = (display_titles[prev_site], prev_site)
        next_page = None
        if idx + 1 < len(map_entries):
            next_site = map_entries[idx + 1][1]
            next_page = (display_titles[next_site], next_site)
        page_html = render_page_shell(
            title=title,
            body_html=content_html,
            site_rel_path=site_rel,
            base_url=normalized_base,
            map_entries=map_entries,
            display_titles=display_titles,
            toc=toc,
            description=summary,
            full_width=False,
            category=category,
            source_repo_rel=repo_rel,
            reading_minutes=estimate_reading_minutes(raw_md),
            prev_page=prev_page,
            next_page=next_page,
        )
        target_path = out_dir / site_rel
        target_path.parent.mkdir(parents=True, exist_ok=True)
        target_path.write_text(page_html, encoding="utf-8", newline="\n")
        sitemap_paths.append(site_rel)
        search_entries.append(
            {
                "title": title,
                "path": site_rel,
                "category": category,
                "summary": summary,
                "headings": [item[1] for item in toc],
                "keywords": [Path(repo_rel).stem],
            }
        )

    for err_entry in ssot["error_codes"]:
        code = str(err_entry["code"])
        search_entries.append(
            {
                "title": code,
                "path": f"errors/index.html#{code}",
                "category": "Error Code",
                "summary": str(err_entry["description"]),
                "headings": [],
                "keywords": [str(err_entry["action"]), str(err_entry["command"])],
            }
        )
    for cmd_entry in ssot["cli_commands"]:
        primary = str(cmd_entry["primary"])
        search_entries.append(
            {
                "title": f"gdpm {primary}",
                "path": "docs/reference-matrix.html",
                "category": "CLI Command",
                "summary": str(cmd_entry["summary"]),
                "headings": [],
                "keywords": [str(cmd_entry["usage"])],
            }
        )
    for tool_name in ssot["mcp"]["tools"]:
        search_entries.append(
            {
                "title": str(tool_name),
                "path": "docs/reference-matrix.html",
                "category": "MCP Tool",
                "summary": "Built-in gdpm MCP server tool.",
                "headings": [],
                "keywords": ["mcp", str(tool_name)],
            }
        )

    (out_dir / "search-index.json").write_text(
        json.dumps(search_entries, indent=2, sort_keys=True, ensure_ascii=False) + "\n",
        encoding="utf-8",
        newline="\n",
    )

    sitemap_urls = []
    for rel_path in sorted(set(sitemap_paths)):
        loc_path = "" if rel_path == "index.html" else rel_path
        sitemap_urls.append(f"  <url><loc>{html.escape(normalized_base + '/' + loc_path)}</loc></url>")
    sitemap_xml = (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">\n'
        + "\n".join(sitemap_urls)
        + "\n</urlset>\n"
    )
    (out_dir / "sitemap.xml").write_text(sitemap_xml, encoding="utf-8", newline="\n")

    robots_txt = f"User-agent: *\nAllow: /\nSitemap: {normalized_base}/sitemap.xml\n"
    (out_dir / "robots.txt").write_text(robots_txt, encoding="utf-8", newline="\n")
    return ssot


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
            if len(raw_wasm) < 32768 or raw_wasm[:8] != WASM_MAGIC:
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

    search_index_path = out_dir / "search-index.json"
    if search_index_path.is_file():
        try:
            search_data = json.loads(search_index_path.read_text(encoding="utf-8"))
            if not isinstance(search_data, list) or not search_data:
                violations.append("search-index.json must be a non-empty JSON array")
        except json.JSONDecodeError as error:
            violations.append(f"search-index.json invalid JSON: {error}")

    ssot_path = out_dir / "api" / "ssot.json"
    if ssot_path.is_file():
        try:
            ssot_data = json.loads(ssot_path.read_text(encoding="utf-8"))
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
        rel_html = str(html_path.relative_to(out_dir))
        content = html_path.read_text(encoding="utf-8")
        for ref in HTML_REF_PATTERN.findall(content):
            decoded_ref = html.unescape(ref).strip()
            if not decoded_ref or decoded_ref.startswith(("http://", "https://", "mailto:", "javascript:", "data:")):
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
        rel_asset = str(asset_path.relative_to(out_dir))
        text = asset_path.read_text(encoding="utf-8", errors="replace")
        for line_no, line_text in enumerate(text.splitlines(), 1):
            path_hit = PERSONAL_PATH_PATTERN.search(line_text)
            if path_hit:
                violations.append(f"{rel_asset}:{line_no}: personal path leaked ({path_hit.group(0)})")
            secret_hit = SECRET_PATTERN.search(line_text)
            if secret_hit and not ALLOWED_DUMMY_TOKENS.fullmatch(secret_hit.group(1)):
                violations.append(f"{rel_asset}:{line_no}: potential credential token leaked")

    return violations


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


if __name__ == "__main__":
    sys.exit(main())
