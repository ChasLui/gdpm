class_name GdpmManifest
extends RefCounted

const ResultScript := preload("res://addons/gdpm/core/gdpm_result.gd")
const SemVerScript := preload("res://addons/gdpm/core/semver.gd")

const ALLOWED_TOP_KEYS := [
	"$schema", "name", "version", "godot_version", "engine_flavor", "runtime",
	"install_root", "cache_dir", "store_dir", "import_method", "registries",
	"dependencies", "dev_dependencies", "overrides", "bin", "requires_editor",
	"executable_paths", "resource_pack", "x_metadata"
]

const ALLOWED_DEP_KEYS := [
	"source", "repo", "registry", "version", "asset_id", "store_url",
	"subfolder", "exclude", "auto_enable", "path", "link"
]

const ALLOWED_FLAVORS := ["any", "standard", "mono"]
const ALLOWED_RUNTIMES := ["gdscript", "csharp", "cpp", "wasm", "hybrid"]
const ALLOWED_IMPORT_METHODS := ["auto", "clone", "hardlink", "copy", "virtual_link"]
const ALLOWED_SOURCES := ["registry", "github", "local", "assetlib", "asset_store"]
const ALLOWED_LOCK_ROOT_KEYS := [
	"lockfile_version", "gdpm_version", "godot_version_constraint",
	"manifest_hash", "root_dependencies", "packages"
]
const RESERVED_WIN_NAMES := [
	"con", "prn", "aux", "nul",
	"com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
	"lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9",
]

static func is_valid_pkg_id(pkg_id: String) -> bool:
	if pkg_id.is_empty() or pkg_id.length() > 64:
		return false
	var first_code := pkg_id.unicode_at(0)
	if not ((first_code >= 97 and first_code <= 122) or (first_code >= 48 and first_code <= 57)):
		return false
	for idx in range(pkg_id.length()):
		var code := pkg_id.unicode_at(idx)
		var is_lower := code >= 97 and code <= 122
		var is_digit := code >= 48 and code <= 57
		if not is_lower and not is_digit and code != 95 and code != 45:
			return false
	return true

static func is_hex64(text: String) -> bool:
	if text.length() != 64:
		return false
	for idx in range(text.length()):
		var code := text.unicode_at(idx)
		var is_digit := code >= 48 and code <= 57
		var is_hex_lower := code >= 97 and code <= 102
		if not is_digit and not is_hex_lower:
			return false
	return true

static func is_safe_rel_path(raw: String, allow_trailing_slash: bool = true) -> bool:
	if raw.is_empty() or raw.begins_with("/") or raw.begins_with("\\"):
		return false
	if not allow_trailing_slash and raw.ends_with("/"):
		return false
	if raw.length() >= 2 and raw[1] == ":":
		return false
	if raw.find("\\") != -1 or raw.find(":") != -1:
		return false
	for idx in range(raw.length()):
		var code := raw.unicode_at(idx)
		if code < 0x20 or code == 0x7F:
			return false
		var ch := raw[idx]
		if ch in ["<", ">", "\"", "|", "?", "*"]:
			return false
	var parts := raw.split("/")
	for idx in range(parts.size()):
		var seg: String = parts[idx]
		if seg == ".." or seg == ".":
			return false
		if seg.is_empty() and idx < parts.size() - 1:
			return false
		if not seg.is_empty():
			if seg.ends_with(" ") or seg.ends_with("."):
				return false
			var trimmed := seg.rstrip(" .")
			var base := trimmed.split(".")[0].to_lower()
			if base in RESERVED_WIN_NAMES:
				return false
	return true

static func _validate_dep_map(doc: Dictionary, field_name: String, violations: Array) -> void:
	if not doc.has(field_name):
		return
	if typeof(doc[field_name]) != TYPE_DICTIONARY:
		violations.append({"pointer": "/" + field_name, "keyword": "type", "message": field_name + " must be an object"})
		return
	var dep_map: Dictionary = doc[field_name]
	var seen_lower: Dictionary = {}
	for raw_pkg in dep_map.keys():
		var pkg_id := str(raw_pkg)
		var ptr := "/%s/%s" % [field_name, pkg_id]
		if not is_valid_pkg_id(pkg_id):
			violations.append({"pointer": ptr, "keyword": "propertyNames", "message": "Invalid dependency package ID '" + pkg_id + "'"})
		var low := pkg_id.to_lower()
		if seen_lower.has(low):
			violations.append({"pointer": ptr, "keyword": "caseCollision", "message": "Case-insensitive duplicate package ID '" + pkg_id + "'"})
		seen_lower[low] = true
		if typeof(dep_map[raw_pkg]) != TYPE_DICTIONARY:
			violations.append({"pointer": ptr, "keyword": "type", "message": "Dependency spec must be an object"})
			continue
		var spec: Dictionary = dep_map[raw_pkg]
		for dk in spec.keys():
			if not (str(dk) in ALLOWED_DEP_KEYS):
				violations.append({"pointer": ptr + "/" + str(dk), "keyword": "additionalProperties", "message": "Unknown property '" + str(dk) + "'"})
		var source := str(spec.get("source", "registry"))
		if not (source in ALLOWED_SOURCES):
			violations.append({"pointer": ptr + "/source", "keyword": "enum", "message": "Unknown dependency source '" + source + "'"})
		elif source == "local":
			if not spec.has("path") or typeof(spec["path"]) != TYPE_STRING or str(spec["path"]).is_empty():
				violations.append({"pointer": ptr, "keyword": "required", "message": "Missing required property 'path' for source 'local'"})
			if spec.has("subfolder"):
				violations.append({"pointer": ptr + "/subfolder", "keyword": "not", "message": "subfolder is forbidden for source 'local'"})
		elif source == "github":
			if not spec.has("repo") or not spec.has("version"):
				violations.append({"pointer": ptr, "keyword": "required", "message": "github requires 'repo' and 'version'"})
		elif source == "registry":
			if not spec.has("version"):
				violations.append({"pointer": ptr, "keyword": "required", "message": "registry requires 'version'"})
		elif source == "assetlib":
			if not spec.has("asset_id") or not spec.has("version"):
				violations.append({"pointer": ptr, "keyword": "required", "message": "assetlib requires 'asset_id' and 'version'"})
		elif source == "asset_store":
			if not spec.has("store_url") or not spec.has("version"):
				violations.append({"pointer": ptr, "keyword": "required", "message": "asset_store requires 'store_url' and 'version'"})
		if spec.has("subfolder"):
			var subfolder := str(spec["subfolder"])
			if not subfolder.is_empty() and not is_safe_rel_path(subfolder):
				violations.append({"pointer": ptr + "/subfolder", "keyword": "pattern", "message": "Unsafe subfolder path"})

static func load_from_file(abs_path: String) -> RefCounted:
	if not FileAccess.file_exists(abs_path):
		return ResultScript.fail("ERR_MANIFEST_INVALID", 2, "godot.json not found: " + abs_path)
	var text := FileAccess.get_file_as_string(abs_path)
	var parsed = JSON.parse_string(text)
	if typeof(parsed) != TYPE_DICTIONARY:
		return ResultScript.fail("ERR_MANIFEST_INVALID", 2, "Invalid JSON object in " + abs_path)
	var validation := validate_dict(parsed)
	if not validation.ok:
		return validation
	return ResultScript.success(parsed)

static func validate_dict(doc: Dictionary) -> RefCounted:
	var violations: Array = []
	for k in doc.keys():
		if not (str(k) in ALLOWED_TOP_KEYS):
			violations.append({"pointer": "/" + str(k), "keyword": "additionalProperties", "message": "Unknown property '" + str(k) + "'"})
	if not doc.has("name") or typeof(doc["name"]) != TYPE_STRING:
		violations.append({"pointer": "/name", "keyword": "required", "message": "Missing required property 'name'"})
	elif not is_valid_pkg_id(str(doc["name"])):
		violations.append({"pointer": "/name", "keyword": "pattern", "message": "Invalid package name"})
	if not doc.has("version") or typeof(doc["version"]) != TYPE_STRING:
		violations.append({"pointer": "/version", "keyword": "required", "message": "Missing required property 'version'"})
	elif SemVerScript.parse(str(doc["version"])) == null:
		violations.append({"pointer": "/version", "keyword": "pattern", "message": "Invalid SemVer 2.0.0 version string"})
	if doc.has("engine_flavor") and not (str(doc["engine_flavor"]) in ALLOWED_FLAVORS):
		violations.append({"pointer": "/engine_flavor", "keyword": "enum", "message": "engine_flavor must be one of: any, standard, mono"})
	if doc.has("runtime") and not (str(doc["runtime"]) in ALLOWED_RUNTIMES):
		violations.append({"pointer": "/runtime", "keyword": "enum", "message": "runtime must be one of: gdscript, csharp, cpp, wasm, hybrid"})
	if doc.has("import_method") and not (str(doc["import_method"]) in ALLOWED_IMPORT_METHODS):
		violations.append({"pointer": "/import_method", "keyword": "enum", "message": "Invalid import_method"})
	if doc.has("install_root"):
		var ir := str(doc["install_root"])
		if not ir.begins_with("res://") or ir.length() <= 6 or ir.substr(6).begins_with("/") or not is_safe_rel_path(ir.substr(6), false):
			violations.append({"pointer": "/install_root", "keyword": "pattern", "message": "install_root must be a safe res:// path"})
	if doc.has("registries") and typeof(doc["registries"]) == TYPE_DICTIONARY:
		for alias in doc["registries"].keys():
			var url_val = doc["registries"][alias]
			if typeof(url_val) != TYPE_STRING:
				violations.append({"pointer": "/registries/" + str(alias), "keyword": "type", "message": "Registry URL must be string"})
			else:
				var url_str := str(url_val)
				if (not url_str.begins_with("https://") and not url_str.begins_with("http://") and not url_str.begins_with("file://")) or url_str.find("@") != -1:
					violations.append({"pointer": "/registries/" + str(alias), "keyword": "pattern", "message": "Registry URL must be http(s):// or file:// without credentials"})
	if doc.has("bin") and typeof(doc["bin"]) == TYPE_DICTIONARY:
		for bin_name in doc["bin"].keys():
			var bin_path := str(doc["bin"][bin_name])
			if not is_safe_rel_path(bin_path):
				violations.append({"pointer": "/bin/" + str(bin_name), "keyword": "pattern", "message": "Unsafe bin path"})
	if doc.has("executable_paths") and typeof(doc["executable_paths"]) == TYPE_ARRAY:
		var ep_arr: Array = doc["executable_paths"]
		for idx in range(ep_arr.size()):
			if typeof(ep_arr[idx]) != TYPE_STRING or not is_safe_rel_path(str(ep_arr[idx])):
				violations.append({"pointer": "/executable_paths/" + str(idx), "keyword": "pattern", "message": "Unsafe executable_paths entry"})
	_validate_dep_map(doc, "dependencies", violations)
	_validate_dep_map(doc, "dev_dependencies", violations)
	if doc.has("dependencies") and doc.has("dev_dependencies") and typeof(doc["dependencies"]) == TYPE_DICTIONARY and typeof(doc["dev_dependencies"]) == TYPE_DICTIONARY:
		for pkg_id in doc["dependencies"].keys():
			if doc["dev_dependencies"].has(pkg_id):
				violations.append({"pointer": "/dev_dependencies/" + str(pkg_id), "keyword": "duplicateDependency", "message": "Package cannot appear in both dependencies and dev_dependencies"})
	if not violations.is_empty():
		return ResultScript.fail("ERR_MANIFEST_INVALID", 2, "Schema validation failed", {"violations": violations})
	return ResultScript.success(doc)

static func validate_lockfile(doc: Dictionary) -> RefCounted:
	var violations: Array = []
	for k in doc.keys():
		if not (str(k) in ALLOWED_LOCK_ROOT_KEYS):
			violations.append({"pointer": "/" + str(k), "keyword": "additionalProperties", "message": "Unknown lockfile property '" + str(k) + "'"})
	if not doc.has("lockfile_version") or typeof(doc["lockfile_version"]) not in [TYPE_INT, TYPE_FLOAT] or not is_finite(float(doc["lockfile_version"])) or floorf(float(doc["lockfile_version"])) != float(doc["lockfile_version"]) or int(doc["lockfile_version"]) != 1:
		violations.append({"pointer": "/lockfile_version", "keyword": "const", "message": "lockfile_version must be integer 1"})
	if not doc.has("gdpm_version") or typeof(doc["gdpm_version"]) != TYPE_STRING or str(doc["gdpm_version"]).is_empty():
		violations.append({"pointer": "/gdpm_version", "keyword": "required", "message": "Missing required property 'gdpm_version'"})
	if not doc.has("godot_version_constraint") or typeof(doc["godot_version_constraint"]) != TYPE_STRING or str(doc["godot_version_constraint"]).is_empty():
		violations.append({"pointer": "/godot_version_constraint", "keyword": "required", "message": "Missing required property 'godot_version_constraint'"})
	var mh := str(doc.get("manifest_hash", ""))
	if not mh.begins_with("sha256:") or not is_hex64(mh.substr(7)):
		violations.append({"pointer": "/manifest_hash", "keyword": "pattern", "message": "manifest_hash must match ^sha256:[0-9a-f]{64}$"})
	if not doc.has("root_dependencies") or typeof(doc["root_dependencies"]) != TYPE_DICTIONARY:
		violations.append({"pointer": "/root_dependencies", "keyword": "required", "message": "Missing root_dependencies object"})
	if not doc.has("packages") or typeof(doc["packages"]) != TYPE_DICTIONARY:
		violations.append({"pointer": "/packages", "keyword": "required", "message": "Missing packages object"})
	else:
		var pkgs: Dictionary = doc["packages"]
		for raw_pkg in pkgs.keys():
			var pkg_id := str(raw_pkg)
			if typeof(pkgs[raw_pkg]) != TYPE_DICTIONARY:
				violations.append({"pointer": "/packages/" + pkg_id, "keyword": "type", "message": "Package entry must be an object"})
				continue
			var entry: Dictionary = pkgs[raw_pkg]
			if entry.has("files") and typeof(entry["files"]) == TYPE_DICTIONARY:
				var files: Dictionary = entry["files"]
				for rel_key in files.keys():
					var rel := str(rel_key)
					if not is_safe_rel_path(rel):
						violations.append({"pointer": "/packages/%s/files/%s" % [pkg_id, rel], "keyword": "pattern", "message": "Unsafe file path"})
					if typeof(files[rel_key]) == TYPE_DICTIONARY:
						var fsha := str(files[rel_key].get("sha256", ""))
						if not is_hex64(fsha):
							violations.append({"pointer": "/packages/%s/files/%s/sha256" % [pkg_id, rel], "keyword": "pattern", "message": "Invalid file sha256"})
	if not violations.is_empty():
		return ResultScript.fail("ERR_MANIFEST_INVALID", 2, "Lockfile validation failed", {"violations": violations})
	return ResultScript.success(doc)

static func compute_manifest_hash(doc: Dictionary) -> String:
	var sub := {
		"dependencies": doc.get("dependencies", {}),
		"dev_dependencies": doc.get("dev_dependencies", {}),
		"engine_flavor": doc.get("engine_flavor", "any"),
		"godot_version": doc.get("godot_version", ">=4.7.0 <5.0.0"),
		"install_root": doc.get("install_root", "res://addons"),
		"overrides": doc.get("overrides", {}),
		"registries": doc.get("registries", {}),
	}
	var canonical := JSON.stringify(sub, "", true)
	var ctx := HashingContext.new()
	ctx.start(HashingContext.HASH_SHA256)
	ctx.update(canonical.to_utf8_buffer())
	return "sha256:" + ctx.finish().hex_encode()

static func synthesize_godot_uid(pkg_id: String, rel_path: String) -> String:
	var ctx := HashingContext.new()
	ctx.start(HashingContext.HASH_SHA256)
	ctx.update((pkg_id + "/" + rel_path).to_utf8_buffer())
	var digest := ctx.finish()
	var id: int = 0
	for i in range(8):
		id = (id << 8) | int(digest[i])
	id = id & 0x7FFFFFFFFFFFFFFF
	if id == 0:
		id = 1
	return ResourceUID.id_to_text(id)
