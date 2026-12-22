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

static func success(val: Variant = {}, warns: Array[String] = []) -> GdpmResult:
	var r := GdpmResult.new()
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
) -> GdpmResult:
	var r := GdpmResult.new()
	r.ok = false
	r.exit_code = exit_c
	r.error_code = code
	r.message = msg
	r.context = ctx
	r.remediation = rem
	return r

func merge_warnings(other: GdpmResult) -> void:
	if other != null:
		for w in other.warnings:
			warnings.append(w)

func to_envelope(command: String, duration_ms: int) -> Dictionary:
	# Explicit int() casting prevents Godot 4.x float coercion (1 -> 1.0)
	var env := {
		"schema_version": int(1),
		"command": command,
		"gdpm_version": "0.1.0",
		"ok": ok,
		"exit_code": int(exit_code),
		"duration_ms": int(duration_ms),
		"warnings": warnings,
	}
	if ok:
		env["data"] = value
		env["error"] = null
	else:
		env["data"] = null
		env["error"] = {
			"code": error_code,
			"message": message,
			"context": context,
			"remediation": remediation,
		}
	return env
