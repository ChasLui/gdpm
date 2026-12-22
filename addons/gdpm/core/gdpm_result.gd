class_name GdpmResult
extends RefCounted

var ok: bool = false
var value: Variant = null
var exit_code: int = 1
var error_code: String = ""
var message: String = ""
var warnings: Array[String] = []
var context: Dictionary = {}
var remediation: Array[Dictionary] = []

static func redact_secrets(text: String) -> String:
	var out := text
	var re_auth := RegEx.new()
	re_auth.compile("(?i)(authorization|set-cookie|cookie):\\s*(?:(?:bearer|basic|token|digest)\\s+)?[^\\s;\"']+")
	out = re_auth.sub(out, "$1: [REDACTED]", true)
	var re_tok := RegEx.new()
	re_tok.compile("\\b(?:github_pat_|glpat-|ghp_|gho_|ghu_|ghs_|ghr_|sk-)[A-Za-z0-9_-]{8,}")
	out = re_tok.sub(out, "[REDACTED_TOKEN]", true)
	var re_url := RegEx.new()
	re_url.compile("([a-zA-Z][a-zA-Z0-9+.-]*://)[^\\s/@\"']+@")
	out = re_url.sub(out, "$1[REDACTED]@", true)
	return out

static func default_remediation(code: String) -> Array[Dictionary]:
	var action := "inspect_error"
	var desc := "Inspect error details and retry after fixing the root cause."
	var cmd := ""
	var safe_auto := false
	match code:
		"ERR_INVALID_ARGS":
			action = "fix_cli_args"
			desc = "Check command flags and positional arguments."
			cmd = "gdpm --help"
		"ERR_MANIFEST_INVALID":
			action = "validate_manifest"
			desc = "Fix reported violations in godot.json."
			cmd = "gdpm validate --json"
		"ERR_LOCKFILE_UNSUPPORTED":
			action = "upgrade_gdpm"
			desc = "Upgrade gdpm to support this lockfile_version."
		"ERR_SEMVER_CONFLICT":
			action = "add_override"
			desc = "Pin the conflicting package version in overrides."
			cmd = "gdpm override <pkg> <version>"
		"ERR_ENGINE_FLAVOR_MISMATCH":
			action = "switch_engine_flavor"
			desc = "Switch engine flavor or update godot.json."
		"ERR_HASH_MISMATCH":
			action = "verify_integrity"
			desc = "Do not bypass SHA-256 checks; verify the archive and CAS."
			cmd = "gdpm store verify --json"
		"ERR_ZIP_SECURITY_VIOLATION":
			action = "reject_archive"
			desc = "Reject the archive due to unsafe paths, collisions, or size limits."
		"ERR_USER_REJECTED":
			action = "confirm_explicitly"
			desc = "Review risks first and confirm explicitly."
		"ERR_FS_IO_FAILED":
			action = "check_filesystem_state"
			desc = "Check disk space and permissions, then retry."
		"ERR_SELF_UPDATE_IN_EDITOR":
			action = "update_outside_editor"
			desc = "Close Godot Editor before modifying gdpm itself."
		"ERR_LOCKFILE_DRIFT":
			action = "refresh_plan_or_lock"
			desc = "Run gdpm install locally to refresh godot-lock.json."
			cmd = "gdpm install"
	var entry: Dictionary = {
		"action": action,
		"description": desc,
		"safe_auto": safe_auto,
	}
	if not cmd.is_empty():
		entry["command"] = cmd
	return [entry]

static func success(val: Variant = {}, warns: Array[String] = []) -> RefCounted:
	var r := new()
	r.ok = true
	r.exit_code = 0
	r.value = val
	r.warnings = warns
	return r

static func fail(
	code: String,
	exit_c: int,
	msg: String,
	ctx: Dictionary = {},
	rem: Array[Dictionary] = []
) -> RefCounted:
	var r := new()
	r.ok = false
	r.exit_code = exit_c
	r.error_code = code
	r.message = msg
	r.context = ctx
	r.remediation = rem if not rem.is_empty() else default_remediation(code)
	return r

func merge_warnings(other: RefCounted) -> void:
	if other != null:
		for w in other.warnings:
			warnings.append(w)

func to_envelope(command: String, duration_ms: int) -> Dictionary:
	var safe_warnings: Array[String] = []
	for w in warnings:
		safe_warnings.append(redact_secrets(w))
	var env := {
		"schema_version": int(1),
		"command": command,
		"gdpm_version": "0.1.0",
		"ok": ok,
		"exit_code": int(exit_code),
		"duration_ms": int(maxi(0, duration_ms)),
		"warnings": safe_warnings,
	}
	if ok:
		env["data"] = value
		env["error"] = null
	else:
		env["data"] = null
		env["error"] = {
			"code": error_code,
			"message": redact_secrets(message),
			"context": context,
			"remediation": remediation,
		}
	return env
