# gdpm Error Remediation Playbook

| Error Code | Exit | Recommended Action |
| :--- | :---: | :--- |
| `ERR_MANIFEST_INVALID` | `2` | Inspect `error.context.violations` RFC 6901 pointers; run `gdpm validate --json`. |
| `ERR_SEMVER_CONFLICT` | `3` | Inspect `error.context.chains`; resolve via `gdpm override <pkg> <ver>`. |
| `ERR_ENGINE_FLAVOR_MISMATCH` | `3` | Switch between standard Godot and `Godot_mono` (.NET) or adjust `engine_flavor`. |
| `ERR_HASH_MISMATCH` | `5` | Do NOT bypass; verify upstream archive integrity or re-run `gdpm store verify`. |
| `ERR_ZIP_SECURITY_VIOLATION` | `5` | Archive contains Zip Slip, `S_IFLNK`, case collision, or Zip Bomb; reject package. |
| `ERR_USER_REJECTED` | `5` | Pass `--yes` only in trusted CI for remote `gdx`; pass `--force` on `export-prepare --restore` only after confirming local edits can be discarded. |
| `ERR_LOCKFILE_DRIFT` | `7` | Run `gdpm install` locally and commit updated `godot-lock.json` before CI `ci-install`. |
