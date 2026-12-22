# Security Gates

- Never disable `core_cpp/src/zip_guard.hpp`, `is_link()` deletion guards, single-use `plan_hash` TOCTOU verification, HTTP cross-host redirect auth stripping, or secret redaction.
- Never commit tokens, credentials, `.gdpmrc`, or personal machine paths in tracked files.
- Keep `auto_enable: false` as the default for newly installed third-party addons.
- Pin every GitHub Actions `uses:` reference to a verified 40-character commit SHA running on Node 24 with minimal `permissions:` and explicit `timeout-minutes:`.
- Default all agent MCP configurations to `--read-only` via `scripts/gdpm_mcp_launcher.py`.
