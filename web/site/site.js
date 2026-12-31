(function () {
  const root = document.documentElement;
  const storageGet = (key) => {
    try {
      return localStorage.getItem(key);
    } catch {
      return null;
    }
  };
  const storageSet = (key, val) => {
    try {
      localStorage.setItem(key, val);
    } catch {
    }
  };

  const savedTheme = storageGet("gdpm-theme");
  if (savedTheme === "light" || savedTheme === "dark") {
    root.setAttribute("data-theme", savedTheme);
  } else if (window.matchMedia && window.matchMedia("(prefers-color-scheme: dark)").matches) {
    root.setAttribute("data-theme", "dark");
  } else {
    root.setAttribute("data-theme", "light");
  }

  let mermaidApi = null;
  let mermaidGen = 0;
  const mermaidNodes = Array.from(document.querySelectorAll("pre.mermaid"));
  mermaidNodes.forEach((node) => {
    node.dataset.mermaidSrc = node.textContent || "";
  });
  const renderMermaid = async () => {
    if (!mermaidApi || !mermaidNodes.length) return;
    mermaidGen += 1;
    const myGen = mermaidGen;
    const theme = root.getAttribute("data-theme") === "dark" ? "dark" : "neutral";
    mermaidApi.initialize({ startOnLoad: false, securityLevel: "strict", theme });
    if (myGen !== mermaidGen) return;
    mermaidNodes.forEach((node) => {
      node.removeAttribute("data-processed");
      node.textContent = node.dataset.mermaidSrc || "";
    });
    try {
      await mermaidApi.run({ nodes: mermaidNodes });
    } catch {
    }
  };

  const themeBtn = document.getElementById("theme-toggle");
  const labelLight = document.body.getAttribute("data-label-light") || "Light";
  const labelDark = document.body.getAttribute("data-label-dark") || "Dark";
  const labelCopied = document.body.getAttribute("data-label-copied") || "Copied";
  const labelFailed = document.body.getAttribute("data-label-failed") || "Failed";
  const labelEmpty = document.body.getAttribute("data-label-empty") || "No matching entries.";
  const syncThemeBtn = () => {
    if (!themeBtn) return;
    const isDark = root.getAttribute("data-theme") === "dark";
    const label = themeBtn.querySelector(".theme-label");
    if (label) label.textContent = isDark ? labelLight : labelDark;
    themeBtn.setAttribute("aria-label", isDark ? labelLight : labelDark);
  };
  syncThemeBtn();
  if (themeBtn) {
    themeBtn.addEventListener("click", () => {
      const next = root.getAttribute("data-theme") === "dark" ? "light" : "dark";
      root.setAttribute("data-theme", next);
      storageSet("gdpm-theme", next);
      syncThemeBtn();
      renderMermaid().catch(() => {});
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

  document.querySelectorAll(".lang-switch a[data-lang]").forEach((link) => {
    link.addEventListener("click", (e) => {
      if (e.metaKey || e.ctrlKey || e.shiftKey || e.altKey || e.button !== 0) return;
      if (window.location.hash && link.href && !link.getAttribute("href").includes("#")) {
        e.preventDefault();
        window.location.href = link.getAttribute("href") + window.location.hash;
      }
    });
  });

  const copyTimers = new WeakMap();
  const copyText = async (text, btn) => {
    const label = btn.querySelector(".copy-label");
    if (label && !btn.dataset.defaultLabel) {
      btn.dataset.defaultLabel = label.textContent || "";
    }
    const prevTimer = copyTimers.get(btn);
    if (prevTimer) clearTimeout(prevTimer);
    try {
      if (!navigator.clipboard || typeof navigator.clipboard.writeText !== "function") {
        throw new Error("Clipboard unavailable");
      }
      await navigator.clipboard.writeText(text);
      btn.classList.add("copied");
      if (label) label.textContent = labelCopied;
    } catch {
      btn.classList.remove("copied");
      if (label) label.textContent = labelFailed;
    }
    const timer = setTimeout(() => {
      btn.classList.remove("copied");
      if (label && btn.dataset.defaultLabel) label.textContent = btn.dataset.defaultLabel;
    }, 1400);
    copyTimers.set(btn, timer);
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
      if (navigator.clipboard && typeof navigator.clipboard.writeText === "function") {
        navigator.clipboard.writeText(url).catch(() => {});
      }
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
        const clone = row.cloneNode(true);
        clone.querySelectorAll(".copy-btn").forEach((b) => b.remove());
        const text = (clone.textContent || "").toLowerCase();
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
  const searchIndexRel = document.body.getAttribute("data-search-index") || "search-index.json";
  let searchIndex = null;
  let searchIndexPromise = null;
  let activeCategory = "all";
  let activeResultIndex = -1;
  let lastFocusedEl = null;

  const ensureIndex = async () => {
    if (searchIndex) return searchIndex;
    if (!searchIndexPromise) {
      searchIndexPromise = fetch(`${sitePrefix}${searchIndexRel}`)
        .then(async (resp) => {
          if (!resp.ok) throw new Error(`HTTP ${resp.status}`);
          const data = await resp.json();
          if (!Array.isArray(data)) throw new Error("Invalid search index");
          searchIndex = data;
          return data;
        })
        .catch((err) => {
          searchIndexPromise = null;
          throw err;
        });
    }
    return searchIndexPromise;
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
    let items;
    try {
      items = await ensureIndex();
    } catch {
      searchResults.textContent = "";
      const errBox = document.createElement("div");
      errBox.className = "search-item";
      errBox.textContent = labelFailed;
      searchResults.appendChild(errBox);
      return;
    }
    const q = searchInput.value.trim().toLowerCase();
    const matched = items.filter((entry) => {
      if (activeCategory !== "all" && entry.category !== activeCategory) return false;
      if (!q) return true;
      const hay = `${entry.title} ${entry.category} ${entry.category_label || ""} ${entry.summary} ${(entry.headings || []).join(" ")} ${(entry.keywords || []).join(" ")}`.toLowerCase();
      return hay.includes(q);
    }).slice(0, 24);
    searchResults.textContent = "";
    activeResultIndex = matched.length ? 0 : -1;
    if (!matched.length) {
      const empty = document.createElement("div");
      empty.className = "search-item";
      empty.textContent = labelEmpty;
      searchResults.appendChild(empty);
      return;
    }
    matched.forEach((entry, idx) => {
      const a = document.createElement("a");
      a.className = idx === 0 ? "search-item active" : "search-item";
      a.href = `${sitePrefix}${entry.path}`;
      a.addEventListener("click", () => {
        if (String(entry.path || "").includes("#")) {
          closeSearch();
        }
      });
      const head = document.createElement("div");
      head.className = "search-item-head";
      const strong = document.createElement("strong");
      appendHighlighted(strong, entry.title, q);
      const cat = document.createElement("span");
      cat.className = "search-item-cat";
      cat.textContent = entry.category_label || entry.category;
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
    if (!backdrop.classList.contains("open")) {
      lastFocusedEl = document.activeElement;
    }
    backdrop.classList.add("open");
    searchInput.focus();
    renderSearch().catch(() => {});
  };
  const closeSearch = () => {
    if (!backdrop || !backdrop.classList.contains("open")) return;
    backdrop.classList.remove("open");
    if (lastFocusedEl && typeof lastFocusedEl.focus === "function") {
      lastFocusedEl.focus();
      lastFocusedEl = null;
    }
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
        const href = items[activeResultIndex].href;
        closeSearch();
        window.location.href = href;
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
    } else if (
      e.key === "/" &&
      !e.metaKey && !e.ctrlKey && !e.altKey &&
      !(document.activeElement && document.activeElement.isContentEditable) &&
      !["INPUT", "TEXTAREA", "SELECT"].includes((document.activeElement || {}).tagName)
    ) {
      e.preventDefault();
      openSearch();
    } else if (e.key === "Escape") {
      closeSearch();
    }
  });

  if (mermaidNodes.length) {
    import("https://cdn.jsdelivr.net/npm/mermaid@11/dist/mermaid.esm.min.mjs")
      .then((mod) => {
        mermaidApi = mod.default;
        return renderMermaid();
      })
      .catch(() => {});
  }
})();
