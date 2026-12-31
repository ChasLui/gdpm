# Contributing to gdpm

Thank you for contributing to `gdpm`! Please read [AGENTS.md](./AGENTS.md) for non-negotiable architectural invariants before making changes.

## Local Development Bootstrap

Configure versioned Git hooks, commit message template, histogram diffs, `zdiff3` conflict markers, and `rerere`:

```bash
python3 scripts/install_git_hooks.py
python3 scripts/install_git_hooks.py --check
```

## Branching & Commit Convention

- Never push directly to `main`; always create a feature branch (`feat/...`, `fix/...`, `ci/...`, `docs/...`) and open a Pull Request.
- Follow [Conventional Commits](https://www.conventionalcommits.org/):
  - `<type>(<optional-scope>)<!>: <description>`
  - Allowed types: `feat`, `fix`, `docs`, `style`, `refactor`, `perf`, `test`, `build`, `ci`, `chore`, `revert`
  - Recommended scopes: `core`, `cli`, `gdx`, `mcp`, `gdscript`, `bindings`, `schemas`, `docker`, `ci`, `github`, `docs`, `tests`, `release`
- Both local `.githooks/commit-msg` and CI (`pr-governance.yml`) enforce Conventional Commits.

## Verification

Run the fast static gate during iteration:

```bash
python3 scripts/verify_local.py --static-only
```

Run the full verification gate (Static audit + Release `T1–T93` + ASan/UBSan `T1–T93`) before opening or updating any Pull Request:

```bash
python3 scripts/verify_local.py
```

### Repository Invariants

- Maintain **7 JSON Schemas** in `schemas/v1/` (verbatim-synced with `core_cpp/src/embedded_schemas.hpp`).
- Maintain **7 C ABI exports** in `core_cpp/include/gdpm_c_api.h`.
- Maintain **23 canonical `ERR_*` codes** aligned across `core_cpp/src/agent_support.hpp`, C++ core emissions, `skills/gdpm/references/error-remediation.md`, and `addons/gdpm/core/gdpm_result.gd`.
- Maintain **10 MCP tools** (5 read-only), **5 MCP resources**, **4 MCP prompts**.
- Zero extra third-party runtime dependencies in `core_cpp/` (links only system `zlib`, `libcurl`, and `dl`), compiled strictly with `-Wall -Wextra -Werror`.
- Pin all GitHub Actions references to verified 40-character commit SHAs running on Node 24.
- Never commit secrets, credentials, or personal machine paths.

## Pull Request Expectations

- Fill out `.github/PULL_REQUEST_TEMPLATE.md` completely.
- Keep PRs focused and small when possible.
- Update relevant documentation in `docs/` or `skills/gdpm/references/` when CLI flags, MCP tools, or schemas change; re-run `python3 scripts/generate_docs.py --write` and `python3 scripts/check_docs_engineering.py`.
- Keep multi-agent harness configs (`.agents/`, `.claude/`, `.codex/`, `.gemini/`, `.omp/`, `.pi/`, `.dsh/`, `.devcontainer/`) passing `python3 scripts/check_agent_environment.py`.
- Ensure all required CI checks (`static-audit`, `build-and-test`, `docker-build`, `conventional-title`, security scans) pass.
