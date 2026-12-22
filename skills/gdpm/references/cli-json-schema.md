# gdpm CLI `--json` Envelope & Field Projection Reference

All `gdpm ... --json` commands print a single JSON object to `stdout` (logs go to `stderr`):

```json
{
  "schema_version": 1,
  "command": "list",
  "gdpm_version": "0.1.0",
  "ok": true,
  "exit_code": 0,
  "duration_ms": 4,
  "data": {},
  "warnings": [],
  "error": null
}
```

## Context Window Protection Flags

- `--fields <csv>`: Project only the listed top-level keys from `data` (e.g. `gdpm list --json --fields name,manifest_hash`).
- `--limit <n>`: Cap list/search results (default `50`).
- `--dry-run --json`: Preview operations, `risk_summary`, and `plan_hash` without touching disk.

## Exit Codes

`0` OK | `1` Runtime Error | `2` Invalid Args/Manifest | `3` SemVer/Flavor Conflict | `4` Registry/Network | `5` Security/Integrity | `6` FS/Link Error | `7` Lockfile Drift | `130` Cancelled
