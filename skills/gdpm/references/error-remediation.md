# gdpm Error Remediation Playbook (23 Canonical `ERR_*` Codes)

| Error Code | Exit | `safe_auto` | Action & Recommended Command |
| :--- | :---: | :---: | :--- |
| `ERR_INVALID_ARGS` | `2` | `false` | `fix_cli_args` — Check command flags, positional arguments, and integer bounds (`gdpm --help`). |
| `ERR_MANIFEST_INVALID` | `2` | `false` | `validate_manifest` — Fix reported RFC 6901 violations in `godot.json` or `godot-lock.json` (`gdpm validate --json`). |
| `ERR_LOCKFILE_UNSUPPORTED` | `2` | `false` | `upgrade_gdpm` — Upgrade `gdpm` to support the `lockfile_version` present in `godot-lock.json`. |
| `ERR_SEMVER_CONFLICT` | `3` | `false` | `add_override` — Pin the conflicting package version in root `godot.json` overrides (`gdpm override <pkg> <version>`). |
| `ERR_SOURCE_CONFLICT` | `3` | `false` | `align_package_source` — Ensure all references to the package use one consistent registry, repository, or local path (`gdpm list --json`). |
| `ERR_GODOT_VERSION_INCOMPATIBLE` | `3` | `false` | `adjust_godot_version` — Choose a package version matching the host Godot version or update host Godot (`gdpm outdated --json`). |
| `ERR_ENGINE_FLAVOR_MISMATCH` | `3` | `false` | `switch_engine_flavor` — Switch between standard Godot and `Godot_mono` (.NET) or update `engine_flavor` in `godot.json`. |
| `ERR_REGISTRY_NOT_FOUND` | `4` | `false` | `verify_registry_url` — Confirm the package name and registry URL in `godot.json` (`gdpm search <query> --json`). |
| `ERR_AUTH_REQUIRED` | `4` | `false` | `configure_credentials` — Export `GITHUB_TOKEN` or configure credentials in ignored `.gdpmrc` (never commit tokens to `godot.json`). |
| `ERR_RATE_LIMITED` | `4` | `false` | `wait_or_authenticate` — Wait for rate-limit reset, configure `GITHUB_TOKEN`, or use a static JSON registry index. |
| `ERR_UPSTREAM_5XX` | `4` | `true` | `retry_with_backoff` — Retry after a short delay or install from cached CAS with `--offline` (`gdpm ci-install --offline`). |
| `ERR_NETWORK_TIMEOUT` | `4` | `false` | `check_network_or_offline` — Check connectivity, `.gdpmrc` mirrors, or retry using `--offline` with a populated CAS (`gdpm ci-install --offline`). |
| `ERR_SCHEMA_INVALID` | `4` | `false` | `fix_registry_payload` — Verify the upstream registry index or package metadata returns valid JSON matching `schemas/v1`. |
| `ERR_UNSUPPORTED_OPERATION` | `4` | `false` | `use_supported_source` — Use a static JSON registry index or `source='github'` instead of experimental endpoints. |
| `ERR_HASH_MISMATCH` | `5` | `false` | `verify_integrity` — Do not bypass hash verification; inspect upstream archive integrity and verify the CAS store (`gdpm store verify --json`). |
| `ERR_ZIP_SECURITY_VIOLATION` | `5` | `false` | `reject_archive` — Reject the package archive due to path traversal, symlink, collision, CRC mismatch, or size limit violation. |
| `ERR_USER_REJECTED` | `5` | `false` | `confirm_explicitly` — Review risks first; pass `--yes` in trusted CI for remote `gdx` or `--force` only when discarding edits is intended. |
| `ERR_STORE_PERMISSION_UNSAFE` | `5` | `false` | `restrict_store_permissions` — Remove world-writable permissions from the CAS store directory (`chmod 700`). |
| `ERR_FS_IO_FAILED` | `6` | `false` | `check_filesystem_state` — Check disk space, file permissions, and lock ownership, then retry (`gdpm store status --json`). |
| `ERR_LOCAL_DEP_MISSING` | `6` | `false` | `restore_local_path` — Verify the relative local dependency path exists relative to its declaring `godot.json`. |
| `ERR_SELF_UPDATE_IN_EDITOR` | `6` | `false` | `update_outside_editor` — Close the Godot Editor before modifying or removing the `gdpm` plugin itself. |
| `ERR_LOCKFILE_DRIFT` | `7` | `false` | `refresh_plan_or_lock` — Run `gdpm install` locally to update `godot-lock.json` or re-run `gdpm_plan` before `gdpm_apply` (`gdpm install`). |
| `ERR_CANCELLED` | `130` | `false` | `retry_if_needed` — Operation was cancelled before completion; re-run safely when ready. |
