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
    "assets/site.css",
    "assets/site.js",
    "assets/favicon.svg",
)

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

FAVICON_SVG = """<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64" width="64" height="64">
  <rect width="64" height="64" rx="14" fill="#0f172a"/>
  <path d="M32 11 50 21.5v21L32 53 14 42.5v-21L32 11z" fill="none" stroke="#478cbf" stroke-width="4" stroke-linejoin="round"/>
  <path d="M32 11v21l18-10.5M32 32 14 21.5M32 32v21" fill="none" stroke="#10b981" stroke-width="3" stroke-linejoin="round"/>
  <circle cx="32" cy="32" r="4" fill="#f8fafc"/>
</svg>
"""

SITE_CSS = """:root {
  color-scheme: light dark;
  --bg: #0b1120;
  --bg-elev: #111827;
  --bg-card: #151e31;
  --border: #26334d;
  --text: #e2e8f0;
  --text-muted: #94a3b8;
  --accent: #478cbf;
  --accent-bright: #60a5fa;
  --emerald: #10b981;
  --warn: #f59e0b;
  --danger: #ef4444;
  --code-bg: #0f172a;
  --shadow: 0 8px 28px rgba(0, 0, 0, 0.32);
  --sidebar-w: 270px;
  --toc-w: 230px;
  --header-h: 58px;
}

:root[data-theme="light"] {
  --bg: #f8fafc;
  --bg-elev: #ffffff;
  --bg-card: #ffffff;
  --border: #e2e8f0;
  --text: #0f172a;
  --text-muted: #475569;
  --accent: #2c6f9f;
  --accent-bright: #2563eb;
  --emerald: #059669;
  --warn: #d97706;
  --danger: #dc2626;
  --code-bg: #f1f5f9;
  --shadow: 0 4px 18px rgba(15, 23, 42, 0.08);
}

* { box-sizing: border-box; }
html { scroll-behavior: smooth; }
body {
  margin: 0;
  font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", "PingFang SC", "Hiragino Sans GB", "Microsoft YaHei", sans-serif;
  background: var(--bg);
  color: var(--text);
  line-height: 1.65;
}
a { color: var(--accent-bright); text-decoration: none; }
a:hover { text-decoration: underline; }
code, pre { font-family: ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace; }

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
  background: color-mix(in srgb, var(--bg-elev) 90%, transparent);
  backdrop-filter: blur(10px);
  border-bottom: 1px solid var(--border);
}
.brand {
  display: inline-flex;
  align-items: center;
  gap: 0.6rem;
  font-weight: 700;
  color: var(--text);
  white-space: nowrap;
}
.brand img { width: 26px; height: 26px; border-radius: 6px; }
.top-links { display: flex; align-items: center; gap: 0.9rem; font-size: 0.92rem; }
.top-links a { color: var(--text-muted); font-weight: 500; white-space: nowrap; }
.top-links a:hover, .top-links a.active { color: var(--text); text-decoration: none; }
.top-actions { display: flex; align-items: center; gap: 0.5rem; }
.btn {
  display: inline-flex;
  align-items: center;
  gap: 0.4rem;
  border: 1px solid var(--border);
  background: var(--bg-card);
  color: var(--text);
  padding: 0.36rem 0.72rem;
  border-radius: 8px;
  font-size: 0.85rem;
  cursor: pointer;
}
.btn:hover { border-color: var(--accent); text-decoration: none; }
.btn-primary { background: var(--accent); border-color: var(--accent); color: #ffffff; }
.btn-primary:hover { filter: brightness(1.08); }
.menu-toggle { display: none; }

.layout {
  display: grid;
  grid-template-columns: var(--sidebar-w) minmax(0, 1fr) var(--toc-w);
  max-width: 1460px;
  margin: 0 auto;
  min-height: calc(100vh - var(--header-h));
}
.layout.full-width { grid-template-columns: minmax(0, 1fr); max-width: 1180px; }
.sidebar {
  position: sticky;
  top: var(--header-h);
  height: calc(100vh - var(--header-h));
  overflow-y: auto;
  padding: 1.25rem 1rem 2rem;
  border-right: 1px solid var(--border);
  font-size: 0.88rem;
}
.sidebar h4 {
  margin: 1.1rem 0 0.4rem;
  font-size: 0.74rem;
  letter-spacing: 0.06em;
  text-transform: uppercase;
  color: var(--text-muted);
}
.sidebar ul { list-style: none; margin: 0; padding: 0; }
.sidebar li a {
  display: block;
  padding: 0.28rem 0.55rem;
  border-radius: 6px;
  color: var(--text-muted);
}
.sidebar li a:hover, .sidebar li a.active {
  background: color-mix(in srgb, var(--accent) 16%, transparent);
  color: var(--text);
  text-decoration: none;
}

.content { padding: 1.75rem 2.25rem 3.5rem; min-width: 0; }
.breadcrumbs {
  display: flex;
  flex-wrap: wrap;
  gap: 0.35rem;
  font-size: 0.82rem;
  color: var(--text-muted);
  margin-bottom: 1rem;
}
.toc {
  position: sticky;
  top: var(--header-h);
  height: calc(100vh - var(--header-h));
  overflow-y: auto;
  padding: 1.5rem 1rem;
  border-left: 1px solid var(--border);
  font-size: 0.82rem;
}
.toc h4 {
  margin: 0 0 0.6rem;
  font-size: 0.74rem;
  letter-spacing: 0.06em;
  text-transform: uppercase;
  color: var(--text-muted);
}
.toc ul { list-style: none; margin: 0; padding: 0; }
.toc li { margin: 0.22rem 0; }
.toc li.level-3 { padding-left: 0.8rem; }
.toc li a { color: var(--text-muted); }

.doc-body h1 { font-size: 1.95rem; margin: 0.2rem 0 1rem; line-height: 1.25; }
.doc-body h2 { font-size: 1.42rem; margin: 2rem 0 0.75rem; padding-bottom: 0.3rem; border-bottom: 1px solid var(--border); }
.doc-body h3 { font-size: 1.14rem; margin: 1.45rem 0 0.5rem; }
.doc-body p code, .doc-body li code, .doc-body td code {
  background: var(--code-bg);
  border: 1px solid var(--border);
  padding: 0.1rem 0.35rem;
  border-radius: 5px;
  font-size: 0.86em;
}

.code-wrap { position: relative; margin: 1rem 0; }
.code-wrap pre {
  margin: 0;
  padding: 1rem 1.1rem;
  background: var(--code-bg);
  border: 1px solid var(--border);
  border-radius: 10px;
  overflow-x: auto;
  font-size: 0.85rem;
  line-height: 1.55;
}
.code-meta {
  position: absolute;
  top: 0.45rem;
  right: 0.5rem;
  display: inline-flex;
  align-items: center;
  gap: 0.35rem;
}
.code-lang {
  font-size: 0.7rem;
  text-transform: uppercase;
  color: var(--text-muted);
  padding: 0.1rem 0.35rem;
}
.copy-btn {
  border: 1px solid var(--border);
  background: var(--bg-card);
  color: var(--text-muted);
  font-size: 0.72rem;
  padding: 0.16rem 0.45rem;
  border-radius: 6px;
  cursor: pointer;
}
.copy-btn:hover { color: var(--text); border-color: var(--accent); }
pre.mermaid {
  background: var(--bg-card);
  border: 1px solid var(--border);
  border-radius: 10px;
  padding: 1rem;
  overflow-x: auto;
  text-align: center;
}

.table-wrap { overflow-x: auto; margin: 1rem 0; }
table { width: 100%; border-collapse: collapse; font-size: 0.9rem; }
th, td {
  text-align: left;
  padding: 0.55rem 0.75rem;
  border: 1px solid var(--border);
  vertical-align: top;
}
th { background: color-mix(in srgb, var(--accent) 12%, var(--bg-card)); font-weight: 600; }
tbody tr:nth-child(even) { background: color-mix(in srgb, var(--bg-elev) 45%, transparent); }

blockquote {
  margin: 1rem 0;
  padding: 0.7rem 1rem;
  border-left: 4px solid var(--accent);
  background: color-mix(in srgb, var(--accent) 8%, var(--bg-card));
  border-radius: 0 8px 8px 0;
}
.alert { border-left-width: 4px; padding: 0.8rem 1rem; border-radius: 0 8px 8px 0; margin: 1rem 0; }
.alert-title { font-weight: 700; font-size: 0.82rem; letter-spacing: 0.04em; margin-bottom: 0.25rem; }
.alert-note { border-left: 4px solid var(--accent-bright); background: color-mix(in srgb, var(--accent-bright) 10%, var(--bg-card)); }
.alert-tip { border-left: 4px solid var(--emerald); background: color-mix(in srgb, var(--emerald) 10%, var(--bg-card)); }
.alert-important { border-left: 4px solid #a855f7; background: color-mix(in srgb, #a855f7 10%, var(--bg-card)); }
.alert-warning { border-left: 4px solid var(--warn); background: color-mix(in srgb, var(--warn) 10%, var(--bg-card)); }
.alert-caution { border-left: 4px solid var(--danger); background: color-mix(in srgb, var(--danger) 10%, var(--bg-card)); }

.hero {
  padding: 2.5rem 2rem;
  background: radial-gradient(circle at top right, color-mix(in srgb, var(--accent) 22%, transparent), transparent 55%), var(--bg-card);
  border: 1px solid var(--border);
  border-radius: 16px;
  box-shadow: var(--shadow);
  margin-bottom: 1.75rem;
}
.hero h1 { font-size: clamp(1.8rem, 3.2vw, 2.55rem); margin: 0 0 0.7rem; line-height: 1.2; }
.hero p { max-width: 72ch; color: var(--text-muted); margin: 0 0 1.25rem; }
.hero-actions { display: flex; flex-wrap: wrap; gap: 0.65rem; }

.stat-grid {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(150px, 1fr));
  gap: 0.85rem;
  margin-bottom: 1.75rem;
}
.stat-card {
  background: var(--bg-card);
  border: 1px solid var(--border);
  border-radius: 12px;
  padding: 1rem;
  text-align: center;
}
.stat-val { font-size: 1.7rem; font-weight: 800; color: var(--accent-bright); line-height: 1.1; }
.stat-lbl { font-size: 0.8rem; color: var(--text-muted); margin-top: 0.25rem; }

.card-grid {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(260px, 1fr));
  gap: 1rem;
  margin: 1rem 0 2rem;
}
.card {
  display: block;
  padding: 1.1rem 1.2rem;
  border-radius: 12px;
  border: 1px solid var(--border);
  background: var(--bg-card);
  color: var(--text);
}
.card:hover { border-color: var(--accent); text-decoration: none; }
.card h3 { margin: 0 0 0.35rem; font-size: 1.05rem; }
.card p { margin: 0; color: var(--text-muted); font-size: 0.88rem; }

.tabs { display: flex; flex-wrap: wrap; gap: 0.4rem; margin-bottom: 0.6rem; }
.tab-btn {
  border: 1px solid var(--border);
  background: var(--bg-elev);
  color: var(--text-muted);
  padding: 0.34rem 0.72rem;
  border-radius: 7px;
  font-size: 0.84rem;
  cursor: pointer;
}
.tab-btn.active { background: var(--accent); border-color: var(--accent); color: #ffffff; }
.tab-panel { display: none; }
.tab-panel.active { display: block; }

.filter-bar { display: flex; flex-wrap: wrap; gap: 0.65rem; margin: 1rem 0 1.2rem; align-items: center; }
.input {
  flex: 1 1 240px;
  padding: 0.48rem 0.75rem;
  border-radius: 8px;
  border: 1px solid var(--border);
  background: var(--bg-elev);
  color: var(--text);
  font-size: 0.9rem;
}
.badge {
  display: inline-block;
  padding: 0.14rem 0.48rem;
  border-radius: 999px;
  font-size: 0.75rem;
  font-weight: 600;
  border: 1px solid var(--border);
}
.badge-ok { color: var(--emerald); border-color: color-mix(in srgb, var(--emerald) 45%, transparent); }
.badge-manual { color: var(--warn); border-color: color-mix(in srgb, var(--warn) 45%, transparent); }

.search-backdrop {
  position: fixed;
  inset: 0;
  z-index: 80;
  background: rgba(2, 6, 23, 0.72);
  display: none;
  align-items: flex-start;
  justify-content: center;
  padding: 10vh 1rem 1rem;
}
.search-backdrop.open { display: flex; }
.search-modal {
  width: min(680px, 100%);
  background: var(--bg-elev);
  border: 1px solid var(--border);
  border-radius: 14px;
  box-shadow: var(--shadow);
  overflow: hidden;
}
.search-head { padding: 0.75rem; border-bottom: 1px solid var(--border); display: flex; gap: 0.5rem; }
.search-results { max-height: 55vh; overflow-y: auto; padding: 0.5rem; }
.search-item {
  display: block;
  padding: 0.55rem 0.75rem;
  border-radius: 8px;
  color: var(--text);
}
.search-item:hover { background: color-mix(in srgb, var(--accent) 16%, transparent); text-decoration: none; }
.search-item small { display: block; color: var(--text-muted); font-size: 0.8rem; }

.footer {
  border-top: 1px solid var(--border);
  padding: 1.5rem 2rem;
  text-align: center;
  color: var(--text-muted);
  font-size: 0.84rem;
}

@media (max-width: 1120px) {
  .layout { grid-template-columns: var(--sidebar-w) minmax(0, 1fr); }
  .toc { display: none; }
}
@media (max-width: 820px) {
  .layout { grid-template-columns: minmax(0, 1fr); }
  .sidebar { display: none; position: fixed; inset: var(--header-h) auto 0 0; width: 280px; z-index: 50; background: var(--bg-elev); }
  .sidebar.open { display: block; }
  .menu-toggle { display: inline-flex; }
  .top-links { display: none; }
  .content { padding: 1.25rem 1rem 3rem; }
}
"""

SITE_JS = """(function () {
  const root = document.documentElement;
  const savedTheme = localStorage.getItem("gdpm-theme");
  if (savedTheme === "light" || savedTheme === "dark") {
    root.setAttribute("data-theme", savedTheme);
  } else if (window.matchMedia && window.matchMedia("(prefers-color-scheme: light)").matches) {
    root.setAttribute("data-theme", "light");
  }

  const themeBtn = document.getElementById("theme-toggle");
  if (themeBtn) {
    const syncLabel = () => {
      themeBtn.textContent = root.getAttribute("data-theme") === "light" ? "Dark" : "Light";
    };
    syncLabel();
    themeBtn.addEventListener("click", () => {
      const next = root.getAttribute("data-theme") === "light" ? "dark" : "light";
      root.setAttribute("data-theme", next);
      localStorage.setItem("gdpm-theme", next);
      syncLabel();
    });
  }

  const menuBtn = document.getElementById("menu-toggle");
  const sidebar = document.getElementById("sidebar");
  if (menuBtn && sidebar) {
    menuBtn.addEventListener("click", () => sidebar.classList.toggle("open"));
  }

  document.querySelectorAll(".copy-btn").forEach((btn) => {
    btn.addEventListener("click", async () => {
      const pre = btn.closest(".code-wrap")?.querySelector("pre");
      if (!pre) return;
      try {
        await navigator.clipboard.writeText(pre.textContent || "");
        const prev = btn.textContent;
        btn.textContent = "Copied";
        setTimeout(() => { btn.textContent = prev; }, 1400);
      } catch {
        btn.textContent = "Failed";
      }
    });
  });

  document.querySelectorAll("[data-tab-group]").forEach((group) => {
    const buttons = group.querySelectorAll(".tab-btn");
    const panels = group.querySelectorAll(".tab-panel");
    buttons.forEach((btn) => {
      btn.addEventListener("click", () => {
        const target = btn.getAttribute("data-tab");
        buttons.forEach((b) => b.classList.toggle("active", b === btn));
        panels.forEach((p) => p.classList.toggle("active", p.getAttribute("data-panel") === target));
      });
    });
  });

  const errorInput = document.getElementById("error-filter-input");
  const errorAuto = document.getElementById("error-filter-auto");
  const errorExit = document.getElementById("error-filter-exit");
  if (errorInput) {
    const rows = Array.from(document.querySelectorAll("#error-table tbody tr"));
    const applyErrorFilter = () => {
      const q = (errorInput.value || "").trim().toLowerCase();
      const autoMode = errorAuto ? errorAuto.value : "all";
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
    };
    errorInput.addEventListener("input", applyErrorFilter);
    if (errorAuto) errorAuto.addEventListener("change", applyErrorFilter);
    if (errorExit) errorExit.addEventListener("change", applyErrorFilter);
    applyErrorFilter();
  }

  const backdrop = document.getElementById("search-backdrop");
  const searchInput = document.getElementById("search-input");
  const searchResults = document.getElementById("search-results");
  const searchOpen = document.getElementById("search-open");
  const searchClose = document.getElementById("search-close");
  const sitePrefix = document.body.getAttribute("data-root-prefix") || "";
  let searchIndex = null;

  const ensureIndex = async () => {
    if (searchIndex) return searchIndex;
    const resp = await fetch(`${sitePrefix}search-index.json`);
    searchIndex = await resp.json();
    return searchIndex;
  };

  const renderSearch = async () => {
    if (!searchResults || !searchInput) return;
    const items = await ensureIndex();
    const q = searchInput.value.trim().toLowerCase();
    const matched = items.filter((entry) => {
      if (!q) return true;
      const hay = `${entry.title} ${entry.category} ${entry.summary} ${(entry.keywords || []).join(" ")}`.toLowerCase();
      return hay.includes(q);
    }).slice(0, 24);
    searchResults.innerHTML = "";
    if (!matched.length) {
      const empty = document.createElement("div");
      empty.className = "search-item";
      empty.textContent = "No matching entries.";
      searchResults.appendChild(empty);
      return;
    }
    matched.forEach((entry) => {
      const a = document.createElement("a");
      a.className = "search-item";
      a.href = `${sitePrefix}${entry.path}`;
      const strong = document.createElement("strong");
      strong.textContent = `${entry.title} · ${entry.category}`;
      const small = document.createElement("small");
      small.textContent = entry.summary || entry.path;
      a.appendChild(strong);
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
  if (searchInput) searchInput.addEventListener("input", () => { renderSearch().catch(() => {}); });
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
        const theme = root.getAttribute("data-theme") === "light" ? "default" : "dark";
        mod.default.initialize({ startOnLoad: true, securityLevel: "strict", theme });
      })
      .catch(() => {});
  }
})();
"""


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
    escaped = html.escape(code_text)
    if lang == "mermaid":
        return f'<pre class="mermaid">{escaped}</pre>'
    lang_label = html.escape(lang or "text")
    return (
        '<div class="code-wrap">'
        f'<div class="code-meta"><span class="code-lang">{lang_label}</span>'
        '<button type="button" class="copy-btn">Copy</button></div>'
        f'<pre><code class="language-{lang_label}">{escaped}</code></pre>'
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
        if not stripped:
            idx += 1
            continue
        if HTML_COMMENT_PATTERN.fullmatch(stripped):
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
            if level in (2, 3):
                toc.append((level, heading_raw, slug))
            blocks.append(f'<h{level} id="{html.escape(slug, quote=True)}">{heading_html}</h{level}>')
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
                    f'<div class="alert-title">{alert_kind.upper()}</div>'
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
        if not summary and joined:
            clean_summary = re.sub(r"`([^`]*)`", r"\1", joined)
            clean_summary = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", clean_summary)
            summary = clean_summary[:180]
        blocks.append(
            "<p>"
            + render_inline_markdown(joined, source_md, current_site_path, repo_root, repo_to_site)
            + "</p>"
        )

    return title, "\n".join(blocks), toc, summary


def build_sidebar_html(
    map_entries: list[tuple[str, str, str]],
    current_site_path: str,
    prefix: str,
) -> str:
    sections: dict[str, list[tuple[str, str]]] = {
        "Portal": [
            ("Home", "index.html"),
            ("Error Explorer", "errors/index.html"),
            ("Schema Browser", "schemas/index.html"),
        ]
    }
    for repo_rel, site_rel, category in map_entries:
        label = Path(repo_rel).stem
        if repo_rel == "README.md":
            label = "Project Overview"
        elif repo_rel == "docs/README.md":
            label = "Documentation Hub"
        elif repo_rel == "skills/gdpm/SKILL.md":
            label = "gdpm Skill"
        sections.setdefault(category, []).append((label, site_rel))

    parts: list[str] = ['<aside class="sidebar" id="sidebar">']
    for section_title, items in sections.items():
        parts.append(f"<h4>{html.escape(section_title)}</h4><ul>")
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
    toc: list[tuple[int, str, str]] | None = None,
    description: str = "",
    full_width: bool = False,
) -> str:
    prefix = root_prefix_for(site_rel_path)
    canonical_path = "" if site_rel_path == "index.html" else site_rel_path
    canonical_url = f"{base_url.rstrip('/')}/{canonical_path}"
    desc = description or "gdpm & gdx — Zero-dependency C++20 native package manager and ephemeral tool runner for Godot 4.7.2."
    nav_items = (
        ("Overview", "overview.html"),
        ("Docs", "docs/index.html"),
        ("Errors", "errors/index.html"),
        ("Schemas", "schemas/index.html"),
        ("Skill", "skills/gdpm/index.html"),
    )
    nav_html = "".join(
        f'<a href="{prefix}{path}" class="{"active" if path == site_rel_path else ""}">{label}</a>'
        for label, path in nav_items
    )
    layout_class = "layout full-width" if full_width else "layout"
    sidebar_html = "" if full_width else build_sidebar_html(map_entries, site_rel_path, prefix)
    toc_html = ""
    if not full_width:
        if toc:
            toc_items = "".join(
                f'<li class="level-{level}"><a href="#{html.escape(slug, quote=True)}">{html.escape(label)}</a></li>'
                for level, label, slug in toc
            )
            toc_html = f'<nav class="toc" aria-label="On this page"><h4>On this page</h4><ul>{toc_items}</ul></nav>'
        else:
            toc_html = '<nav class="toc" aria-label="On this page"><h4>Resources</h4><ul>' \
                f'<li><a href="{prefix}llms.txt">llms.txt</a></li>' \
                f'<li><a href="{prefix}api/ssot.json">api/ssot.json</a></li>' \
                f'<li><a href="{GITHUB_REPO_URL}" target="_blank" rel="noopener noreferrer">GitHub</a></li>' \
                "</ul></nav>"
    breadcrumb_html = ""
    if site_rel_path != "index.html":
        parts = [
            f'<a href="{prefix}index.html">Home</a>',
            f'<span>/</span><span>{html.escape(site_rel_path)}</span>',
        ]
        breadcrumb_html = f'<div class="breadcrumbs">{" ".join(parts)}</div>'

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
  <link rel="stylesheet" href="{prefix}assets/site.css">
</head>
<body data-root-prefix="{prefix}">
  <header class="topbar">
    <div style="display:flex;align-items:center;gap:0.65rem">
      <button type="button" class="btn menu-toggle" id="menu-toggle" aria-label="Toggle navigation">Menu</button>
      <a class="brand" href="{prefix}index.html"><img src="{prefix}assets/favicon.svg" alt="gdpm logo"><span>gdpm</span></a>
    </div>
    <nav class="top-links" aria-label="Primary">{nav_html}</nav>
    <div class="top-actions">
      <button type="button" class="btn" id="search-open">Search <kbd>/</kbd></button>
      <button type="button" class="btn" id="theme-toggle">Light</button>
      <a class="btn" href="{GITHUB_REPO_URL}" target="_blank" rel="noopener noreferrer">GitHub</a>
    </div>
  </header>
  <div class="{layout_class}">
    {sidebar_html}
    <main class="content">
      {breadcrumb_html}
      <article class="doc-body">{body_html}</article>
    </main>
    {toc_html}
  </div>
  <footer class="footer">
    gdpm &amp; gdx for Godot 4.7.2 · Deterministic SSOT docs · <a href="{prefix}llms.txt">llms.txt</a> · <a href="{prefix}api/ssot.json">api/ssot.json</a> · <a href="{prefix}LICENSE">MIT License</a>
  </footer>
  <div class="search-backdrop" id="search-backdrop" role="dialog" aria-modal="true" aria-label="Search documentation">
    <div class="search-modal">
      <div class="search-head">
        <input class="input" id="search-input" type="search" placeholder="Search docs, ERR_* codes, CLI commands, MCP tools...">
        <button type="button" class="btn" id="search-close">Esc</button>
      </div>
      <div class="search-results" id="search-results"></div>
    </div>
  </div>
  <script src="{prefix}assets/site.js" defer></script>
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
    snippets = [
        ("cli", "CLI", "python3 scripts/verify_local.py\nbuild/gdpm init --template addon\nbuild/gdpm install --json\nbuild/gdpm search --query ui --limit 5 --json"),
        ("mcp", "MCP", "python3 scripts/gdpm_mcp_launcher.py --project . --read-only"),
        ("python", "Python", "from gdpm import GdpmClient\nclient = GdpmClient()\nplan = client.plan_install('.')\nprint(plan)"),
        ("nodejs", "Node.js", "import { GdpmClient } from './bindings/nodejs/index.mjs';\nconst client = new GdpmClient();\nconsole.log(await client.validateMany(['godot.json']));"),
        ("docker", "Docker", "docker build -f docker/slim.Dockerfile -t gdpm:slim .\ndocker run --rm gdpm:slim --version"),
        ("gdscript", "GDScript", "godot --headless --script addons/gdpm/cli/gdpm_cli.gd -- --help"),
    ]
    tab_buttons = "".join(
        f'<button type="button" class="tab-btn{" active" if idx == 0 else ""}" data-tab="{key}">{label}</button>'
        for idx, (key, label, _code) in enumerate(snippets)
    )
    tab_panels = "".join(
        f'<div class="tab-panel{" active" if idx == 0 else ""}" data-panel="{key}">{render_code_block(code, "bash")}</div>'
        for idx, (key, _label, code) in enumerate(snippets)
    )
    return f"""
<section class="hero">
  <h1>gdpm &amp; gdx for Godot 4.7.2</h1>
  <p>Zero-dependency C++20 native package manager, SHA-256 CAS deduplication engine, ephemeral <code>gdx</code> runner, Pure GDScript fallback, built-in MCP server, and 5-language SDK bindings governed by one deterministic SSOT.</p>
  <div class="hero-actions">
    <a class="btn btn-primary" href="docs/index.html">Documentation Hub</a>
    <a class="btn" href="errors/index.html">Error Explorer ({inv["error_codes"]})</a>
    <a class="btn" href="schemas/index.html">Schema Browser ({inv["schemas"]})</a>
    <a class="btn" href="api/ssot.json">SSOT JSON</a>
    <a class="btn" href="llms.txt">llms.txt</a>
  </div>
</section>
<section class="stat-grid">
  <div class="stat-card"><div class="stat-val">{inv["schemas"]}</div><div class="stat-lbl">JSON Schemas</div></div>
  <div class="stat-card"><div class="stat-val">{inv["c_abi_exports"]}</div><div class="stat-lbl">C ABI Exports</div></div>
  <div class="stat-card"><div class="stat-val">{inv["error_codes"]}</div><div class="stat-lbl">Canonical ERR_*</div></div>
  <div class="stat-card"><div class="stat-val">{inv["mcp_tools"]}/{inv["mcp_resources"]}/{inv["mcp_prompts"]}</div><div class="stat-lbl">MCP Tools/Res/Prompts</div></div>
  <div class="stat-card"><div class="stat-val">{inv["harnesses"]}</div><div class="stat-lbl">Agent Harnesses</div></div>
  <div class="stat-card"><div class="stat-val">T1–T{inv["tests"]}</div><div class="stat-lbl">Automated Suites</div></div>
</section>
<h2>Quick Start</h2>
<div data-tab-group="quickstart">
  <div class="tabs">{tab_buttons}</div>
  {tab_panels}
</div>
<h2>Explore by Role</h2>
<div class="card-grid">
  <a class="card" href="docs/manifests-and-resolution.html"><h3>Godot Developer</h3><p>Declarative <code>godot.json</code>, deterministic lockfiles, CAS deduplication, and <code>gdx</code> ephemeral tools.</p></a>
  <a class="card" href="docs/architecture.html"><h3>Core &amp; Binding Engineer</h3><p>Single C++20 core, 7-function C ABI, GDExtension, WASM, and 5-language SDKs.</p></a>
  <a class="card" href="docs/agent-integration.html"><h3>AI Agent &amp; MCP Integrator</h3><p>Read-only MCP defaults, TOCTOU <code>plan_hash</code>, 8-harness configs, and Code Mode recipes.</p></a>
  <a class="card" href="docs/security-and-roadmap.html"><h3>Security &amp; CI Maintainer</h3><p>ZIP traversal guards, <code>is_link()</code> safety, secret redaction, and SHA-pinned Node-24 workflows.</p></a>
</div>
"""


def render_errors_body(ssot: dict[str, object]) -> str:
    error_codes = ssot["error_codes"]
    assert isinstance(error_codes, list)
    exit_codes = sorted({int(entry["exit_code"]) for entry in error_codes})
    exit_options = "".join(f'<option value="{code}">Exit {code}</option>' for code in exit_codes)
    rows: list[str] = []
    for entry in error_codes:
        is_auto = "true" if entry["safe_auto"] else "false"
        badge_cls = "badge-ok" if entry["safe_auto"] else "badge-manual"
        badge_txt = "safe_auto" if entry["safe_auto"] else "manual"
        cmd_val = f"<code>{html.escape(str(entry['command']))}</code>" if entry["command"] else "-"
        rows.append(
            f'<tr data-auto="{is_auto}" data-exit="{entry["exit_code"]}">'
            f'<td><code>{html.escape(str(entry["code"]))}</code></td>'
            f'<td>{entry["exit_code"]}</td>'
            f'<td><code>{html.escape(str(entry["action"]))}</code></td>'
            f'<td><span class="badge {badge_cls}">{badge_txt}</span></td>'
            f'<td>{html.escape(str(entry["description"]))}</td>'
            f"<td>{cmd_val}</td>"
            "</tr>"
        )
    return f"""
<h1>Canonical Error Explorer</h1>
<p>Interactive reference for all {len(error_codes)} canonical <code>ERR_*</code> codes extracted directly from <code>core_cpp/src/agent_support.hpp</code>.</p>
<div class="filter-bar">
  <input class="input" id="error-filter-input" type="search" placeholder="Filter by code, action, description, or command...">
  <select class="btn" id="error-filter-auto">
    <option value="all">All remediation modes</option>
    <option value="true">safe_auto only</option>
    <option value="false">manual only</option>
  </select>
  <select class="btn" id="error-filter-exit">
    <option value="all">All exit codes</option>
    {exit_options}
  </select>
  <span class="badge" id="error-count">{len(error_codes)} / {len(error_codes)}</span>
</div>
<div class="table-wrap">
  <table id="error-table">
    <thead><tr><th>Code</th><th>Exit</th><th>Action</th><th>Automation</th><th>Description</th><th>Recommended Command</th></tr></thead>
    <tbody>{"".join(rows)}</tbody>
  </table>
</div>
"""


def render_schemas_body(ssot: dict[str, object]) -> str:
    schemas = ssot["schemas"]
    assert isinstance(schemas, list)
    cards: list[str] = []
    for schema in schemas:
        req_html = ", ".join(f"<code>{html.escape(str(field))}</code>" for field in schema["required"])
        filename = html.escape(str(schema["filename"]))
        cards.append(
            f'<div class="card">'
            f'<h3>{filename}</h3>'
            f'<p>{html.escape(str(schema["title"]))}</p>'
            f'<p style="margin-top:0.5rem"><strong>$id:</strong> <code>{html.escape(str(schema["id"]))}</code></p>'
            f'<p><strong>additionalProperties:</strong> <code>{str(schema["additional_properties"]).lower()}</code></p>'
            f'<p><strong>Required:</strong> {req_html}</p>'
            f'<p style="margin-top:0.65rem"><a class="btn" href="../schemas/v1/{filename}">Download JSON Schema</a></p>'
            "</div>"
        )
    return f"""
<h1>JSON Schema Browser (Draft 2020-12)</h1>
<p>Verbatim-mirrored schemas from <code>schemas/v1/</code> used by CLI validators, MCP contracts, and cross-runtime SDKs.</p>
<div class="card-grid">{"".join(cards)}</div>
"""


def render_404_body() -> str:
    return """
<section class="hero">
  <h1>404 — Page Not Found</h1>
  <p>The page you requested does not exist on this GitHub Pages site. Press <kbd>/</kbd> to search across specifications, error codes, CLI commands, and MCP tools.</p>
  <div class="hero-actions">
    <a class="btn btn-primary" href="index.html">Back to Home</a>
    <a class="btn" href="docs/index.html">Documentation Hub</a>
    <a class="btn" href="errors/index.html">Error Explorer</a>
  </div>
</section>
"""


def build_site(repo_root: Path, out_dir: Path, base_url: str) -> dict[str, object]:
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

    (out_dir / ".nojekyll").write_text("", encoding="utf-8", newline="\n")
    (out_dir / "assets" / "favicon.svg").write_text(FAVICON_SVG, encoding="utf-8", newline="\n")
    (out_dir / "assets" / "site.css").write_text(SITE_CSS, encoding="utf-8", newline="\n")
    (out_dir / "assets" / "site.js").write_text(SITE_JS, encoding="utf-8", newline="\n")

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

    search_entries: list[dict[str, object]] = [
        {
            "title": "gdpm Portal Home",
            "path": "index.html",
            "category": "Portal",
            "summary": "Landing portal, invariant badges, and quick-start tabs.",
            "headings": ["Quick Start", "Explore by Role"],
            "keywords": ["godot", "gdpm", "gdx", "mcp", "cas"],
        },
        {
            "title": "Canonical Error Explorer",
            "path": "errors/index.html",
            "category": "Portal",
            "summary": "Interactive filterable catalog of all 23 ERR_* codes.",
            "headings": ["Canonical Error Explorer"],
            "keywords": ["error", "remediation", "exit_code"],
        },
        {
            "title": "JSON Schema Browser",
            "path": "schemas/index.html",
            "category": "Portal",
            "summary": "All 7 Draft 2020-12 JSON Schemas with direct downloads.",
            "headings": ["JSON Schema Browser"],
            "keywords": ["schema", "draft-2020-12", "validation"],
        },
    ]

    sitemap_paths = ["index.html", "errors/index.html", "schemas/index.html"]

    index_html = render_page_shell(
        title="Home",
        body_html=render_landing_body(ssot),
        site_rel_path="index.html",
        base_url=normalized_base,
        map_entries=map_entries,
        full_width=True,
    )
    (out_dir / "index.html").write_text(index_html, encoding="utf-8", newline="\n")

    not_found_html = render_page_shell(
        title="404 Not Found",
        body_html=render_404_body(),
        site_rel_path="404.html",
        base_url=normalized_base,
        map_entries=map_entries,
        full_width=True,
    )
    (out_dir / "404.html").write_text(not_found_html, encoding="utf-8", newline="\n")

    errors_html = render_page_shell(
        title="Error Explorer",
        body_html=render_errors_body(ssot),
        site_rel_path="errors/index.html",
        base_url=normalized_base,
        map_entries=map_entries,
        full_width=True,
    )
    (out_dir / "errors" / "index.html").write_text(errors_html, encoding="utf-8", newline="\n")

    schemas_html = render_page_shell(
        title="Schema Browser",
        body_html=render_schemas_body(ssot),
        site_rel_path="schemas/index.html",
        base_url=normalized_base,
        map_entries=map_entries,
        full_width=True,
    )
    (out_dir / "schemas" / "index.html").write_text(schemas_html, encoding="utf-8", newline="\n")

    for repo_rel, site_rel, category in map_entries:
        source_md = repo_root / repo_rel
        raw_md = source_md.read_text(encoding="utf-8")
        title, content_html, toc, summary = convert_markdown_to_html(
            raw_md, source_md, site_rel, repo_root, repo_to_site
        )
        page_html = render_page_shell(
            title=title,
            body_html=content_html,
            site_rel_path=site_rel,
            base_url=normalized_base,
            map_entries=map_entries,
            toc=toc,
            description=summary,
            full_width=False,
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
                "path": "errors/index.html",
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


def verify_built_site(out_dir: Path, repo_root: Path) -> list[str]:
    out_dir = out_dir.resolve()
    repo_root = repo_root.resolve()
    violations: list[str] = []

    for rel_file in REQUIRED_SITE_FILES:
        if not (out_dir / rel_file).is_file():
            violations.append(f"missing required site file: {rel_file}")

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
    parser.add_argument("--verify", action="store_true", help="Verify built site integrity after generation.")
    return parser.parse_args()


def main() -> int:
    arguments = parse_arguments()
    repo_root = arguments.repo.resolve()
    out_dir = arguments.out.resolve()
    build_site(repo_root, out_dir, arguments.base_url)
    if arguments.verify:
        violations = verify_built_site(out_dir, repo_root)
        if violations:
            for item in violations:
                print(f"[pages] ERROR: {item}", file=sys.stderr)
            return 1
    page_count = len(list(out_dir.rglob("*.html")))
    print(f"[PASS] Built GitHub Pages site at {out_dir} ({page_count} HTML pages)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
