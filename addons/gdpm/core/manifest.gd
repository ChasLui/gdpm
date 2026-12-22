class_name GdpmManifest
extends RefCounted

const ResultScript := preload("res://addons/gdpm/core/gdpm_result.gd")

const ALLOWED_TOP_KEYS := [
	"$schema", "name", "version", "godot_version", "engine_flavor", "runtime",
	"install_root", "cache_dir", "store_dir", "import_method", "registries",
	"dependencies", "dev_dependencies", "overrides", "bin", "requires_editor",
	"executable_paths", "resource_pack", "x_metadata"
]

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
		if not (k in ALLOWED_TOP_KEYS):
			violations.append({"pointer": "/" + str(k), "keyword": "additionalProperties", "message": "Unknown property '" + str(k) + "'"})
	if not doc.has("name") or typeof(doc["name"]) != TYPE_STRING:
		violations.append({"pointer": "/name", "keyword": "required", "message": "Missing required property 'name'"})
	if not doc.has("version") or typeof(doc["version"]) != TYPE_STRING:
		violations.append({"pointer": "/version", "keyword": "required", "message": "Missing required property 'version'"})
	if not violations.is_empty():
		return ResultScript.fail("ERR_MANIFEST_INVALID", 2, "Schema validation failed", {"violations": violations})
	return ResultScript.success(doc)

# Strictly excludes $schema; includes engine_flavor & install_root to match C++20 core byte-for-byte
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

# Deterministic UID synthesis matching C++20 core_cpp/src/sha256.hpp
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
