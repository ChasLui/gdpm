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

static var _re_auth: RegEx = null
static var _re_cookie: RegEx = null
static var _re_query: RegEx = null
static var _re_tok: RegEx = null
static var _re_url: RegEx = null
static var _re_pem: RegEx = null
static var _re_json_kv: RegEx = null

static func _ensure_regexes() -> void:
	if _re_auth != null:
		return
	_re_auth = RegEx.new()
	_re_auth.compile("(?i)\\b(authorization|proxy-authorization):\\s*(?:(?:bearer|basic|token|digest|apikey|api-key|negotiate|ntlm|aws4-hmac-sha256)\\s+)?(?:\"[^\"]*\"|[^\\r\\n;,]+)")
	_re_cookie = RegEx.new()
	_re_cookie.compile("(?i)\\b(set-cookie|cookie|x-api-key|private-token):\\s*[^\\r\\n]+")
	_re_query = RegEx.new()
	_re_query.compile("(?i)([?&](?:token|access_token|api_key|apikey|secret|password|passwd|sig|signature|x-amz-signature|x-amz-credential|x-amz-security-token)=)[^&#\\s\"')]+")
	_re_tok = RegEx.new()
	_re_tok.compile("\\b(?:github_pat_|glpat-|ghp_|gho_|ghu_|ghs_|ghr_|sk-proj-|sk-)[A-Za-z0-9_-]{8,}")
	_re_url = RegEx.new()
	_re_url.compile("([a-zA-Z][a-zA-Z0-9+.-]*://)[^\\s/?#\"]+@")
	_re_pem = RegEx.new()
	_re_pem.compile("-----BEGIN [A-Z0-9 ]*PRIVATE KEY(?: BLOCK)?-----[\\s\\S]*?(?:-----END [A-Z0-9 ]*PRIVATE KEY(?: BLOCK)?-----|$)")
	_re_json_kv = RegEx.new()
	_re_json_kv.compile("(?i)(\"(?:authorization|proxy-authorization|cookie|set-cookie|token|access_token|refresh_token|id_token|api_key|apikey|secret|client_secret|password|passwd|private_key|private-token|x-api-key|bearer|[a-z0-9_-]*(?:_token|_secret|_password|_api_key))\"\\s*:\\s*)(\"(?:\\\\.|[^\"\\\\])*\"|[^,}\\]]+)")

static func redact_secrets(text: String) -> String:
	_ensure_regexes()
	var out := text
	out = _re_pem.sub(out, "[REDACTED_PRIVATE_KEY]", true)
	out = _re_cookie.sub(out, "$1: [REDACTED]", true)
	out = _re_auth.sub(out, "$1: [REDACTED]", true)
	out = _re_json_kv.sub(out, "$1\"[REDACTED]\"", true)
	out = _re_query.sub(out, "$1[REDACTED]", true)
	out = _re_tok.sub(out, "[REDACTED_TOKEN]", true)
	out = _re_url.sub(out, "$1[REDACTED]@", true)
	return out

static func _is_sensitive_key(key: String) -> bool:
	var low := key.to_lower()
	if low in [
		"authorization", "proxy-authorization", "cookie", "set-cookie",
		"token", "access_token", "refresh_token", "id_token",
		"api_key", "apikey", "secret", "client_secret",
		"password", "passwd", "private_key", "private-token",
		"x-api-key", "bearer",
	]:
		return true
	return low.ends_with("_token") or low.ends_with("_secret") or low.ends_with("_password") or low.ends_with("_api_key")

static func _redact_variant(val: Variant) -> Variant:
	var kind := typeof(val)
	if kind == TYPE_STRING:
		return redact_secrets(str(val))
	if kind == TYPE_ARRAY:
		var out_arr: Array = []
		for item in val:
			out_arr.append(_redact_variant(item))
		return out_arr
	if kind == TYPE_DICTIONARY:
		var out_dict: Dictionary = {}
		for key in val.keys():
			if _is_sensitive_key(str(key)):
				out_dict[key] = "[REDACTED]"
			else:
				out_dict[key] = _redact_variant(val[key])
		return out_dict
	return val

static func default_remediation(code: String) -> Array[Dictionary]:
	var action := "inspect_error"
	var desc := "Inspect error details and retry after fixing the root cause."
	var cmd := ""
	var safe_auto := false
	match code:
		"ERR_INVALID_ARGS":
			action = "fix_cli_args"
			desc = "Check command flags, positional arguments, and integer bounds."
			cmd = "gdpm --help"
		"ERR_MANIFEST_INVALID":
			action = "validate_manifest"
			desc = "Fix reported RFC 6901 violations in godot.json or godot-lock.json."
			cmd = "gdpm validate --json"
		"ERR_LOCKFILE_UNSUPPORTED":
			action = "upgrade_gdpm"
			desc = "Upgrade gdpm to support the lockfile_version present in godot-lock.json."
		"ERR_SEMVER_CONFLICT":
			action = "add_override"
			desc = "Pin the conflicting package version in root godot.json overrides."
			cmd = "gdpm override <pkg> <version>"
		"ERR_SOURCE_CONFLICT":
			action = "align_package_source"
			desc = "Ensure all references to the package use one consistent registry, repository, or local path."
			cmd = "gdpm list --json"
		"ERR_GODOT_VERSION_INCOMPATIBLE":
			action = "adjust_godot_version"
			desc = "Choose a package version matching the host Godot version or update host Godot."
			cmd = "gdpm outdated --json"
		"ERR_ENGINE_FLAVOR_MISMATCH":
			action = "switch_engine_flavor"
			desc = "Switch between standard Godot and Godot_mono (.NET) or update engine_flavor in godot.json."
		"ERR_REGISTRY_NOT_FOUND":
			action = "verify_registry_url"
			desc = "Confirm the package name and registry URL in godot.json."
			cmd = "gdpm search <query> --json"
		"ERR_AUTH_REQUIRED":
			action = "configure_credentials"
			desc = "Export GITHUB_TOKEN or configure credentials in .gdpmrc (never commit tokens to godot.json)."
		"ERR_RATE_LIMITED":
			action = "wait_or_authenticate"
			desc = "Wait for rate-limit reset, configure GITHUB_TOKEN, or use a static JSON registry index."
		"ERR_UPSTREAM_5XX":
			action = "retry_with_backoff"
			desc = "Retry after a short delay or install from cached CAS with --offline."
			cmd = "gdpm ci-install --offline"
			safe_auto = true
		"ERR_NETWORK_TIMEOUT":
			action = "check_network_or_offline"
			desc = "Check connectivity, .gdpmrc mirrors, or retry using --offline with a populated CAS."
			cmd = "gdpm ci-install --offline"
			safe_auto = false
		"ERR_SCHEMA_INVALID":
			action = "fix_registry_payload"
			desc = "Verify the upstream registry index or package metadata returns valid JSON matching schemas/v1."
		"ERR_UNSUPPORTED_OPERATION":
			action = "use_supported_source"
			desc = "Use a static JSON registry index or source='github' instead of experimental endpoints."
		"ERR_HASH_MISMATCH":
			action = "verify_integrity"
			desc = "Do not bypass hash verification; inspect upstream archive integrity and verify the CAS store."
			cmd = "gdpm store verify --json"
		"ERR_ZIP_SECURITY_VIOLATION":
			action = "reject_archive"
			desc = "Reject the package archive due to path traversal, symlink, collision, CRC mismatch, or size limit violation."
		"ERR_USER_REJECTED":
			action = "confirm_explicitly"
			desc = "Review risks first; pass --yes in trusted CI for remote gdx or --force only when discarding edits is intended."
		"ERR_STORE_PERMISSION_UNSAFE":
			action = "restrict_store_permissions"
			desc = "Remove world-writable permissions from the CAS store directory (chmod 700)."
		"ERR_FS_IO_FAILED":
			action = "check_filesystem_state"
			desc = "Check disk space, file permissions, and lock ownership, then retry."
			cmd = "gdpm store status --json"
		"ERR_LOCAL_DEP_MISSING":
			action = "restore_local_path"
			desc = "Verify the relative local dependency path exists relative to its declaring godot.json."
		"ERR_SELF_UPDATE_IN_EDITOR":
			action = "update_outside_editor"
			desc = "Close the Godot Editor before modifying or removing the gdpm plugin itself."
		"ERR_LOCKFILE_DRIFT":
			action = "refresh_plan_or_lock"
			desc = "Run gdpm install locally to update godot-lock.json or re-run gdpm_plan before gdpm_apply."
			cmd = "gdpm install"
		"ERR_CANCELLED":
			action = "retry_if_needed"
			desc = "Operation was cancelled before completion; re-run safely when ready."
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
		"gdpm_version": "0.2.0",
		"ok": ok,
		"exit_code": int(exit_code),
		"duration_ms": int(maxi(0, duration_ms)),
		"warnings": safe_warnings,
	}
	if ok:
		env["data"] = _redact_variant(value)
		env["error"] = null
	else:
		env["data"] = null
		env["error"] = {
			"code": error_code,
			"message": redact_secrets(message),
			"context": _redact_variant(context),
			"remediation": _redact_variant(remediation),
		}
	return env
