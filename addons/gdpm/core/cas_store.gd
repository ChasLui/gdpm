class_name GdpmCasStore
extends RefCounted

const ResultScript := preload("res://addons/gdpm/core/gdpm_result.gd")

static func default_store_dir() -> String:
	var os_name := OS.get_name()
	if os_name == "macOS":
		return OS.get_environment("HOME").path_join("Library/gdpm/store")
	if os_name == "Windows":
		var local_app := OS.get_environment("LOCALAPPDATA")
		if not local_app.is_empty():
			return local_app.path_join("gdpm/store")
		return OS.get_environment("USERPROFILE").path_join("AppData/Local/gdpm/store")
	var xdg := OS.get_environment("XDG_DATA_HOME")
	if not xdg.is_empty():
		return xdg.path_join("gdpm/store")
	return OS.get_environment("HOME").path_join(".local/share/gdpm/store")

static func normalize_path_key(raw_path: String) -> String:
	var p := raw_path.replace("\\", "/").simplify_path()
	while p.length() > 1 and p.ends_with("/"):
		if p.length() == 3 and p[1] == ":":
			break
		p = p.substr(0, p.length() - 1)
	return p

static func ensure_gdignore(dir_path: String) -> void:
	DirAccess.make_dir_recursive_absolute(dir_path)
	var p := dir_path.path_join(".gdignore")
	if not FileAccess.file_exists(p):
		var f := FileAccess.open(p, FileAccess.WRITE)
		if f != null:
			f.close()

static func _is_hex64(text: String) -> bool:
	if text.length() != 64:
		return false
	for idx in range(text.length()):
		var code := text.unicode_at(idx)
		if not ((code >= 48 and code <= 57) or (code >= 97 and code <= 102)):
			return false
	return true

static func blob_path(store_root: String, sha256_hex: String) -> String:
	if not _is_hex64(sha256_hex):
		return ""
	return store_root.path_join("files").path_join(sha256_hex.substr(0, 2)).path_join(sha256_hex.substr(2))

static func sha256_bytes(data: PackedByteArray) -> String:
	var ctx := HashingContext.new()
	ctx.start(HashingContext.HASH_SHA256)
	if not data.is_empty():
		ctx.update(data)
	return ctx.finish().hex_encode()

static func ingest_bytes(store_root: String, data: PackedByteArray) -> RefCounted:
	var digest := sha256_bytes(data)
	var dst := blob_path(store_root, digest)
	if FileAccess.file_exists(dst):
		return ResultScript.success(digest)
	ensure_gdignore(store_root)
	DirAccess.make_dir_recursive_absolute(store_root.path_join("tmp"))
	DirAccess.make_dir_recursive_absolute(dst.get_base_dir())
	var tmp := store_root.path_join("tmp").path_join("%s.tmp.%d.%d" % [digest, OS.get_process_id(), Time.get_ticks_usec()])
	var f := FileAccess.open(tmp, FileAccess.WRITE)
	if f == null:
		return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Cannot write CAS temp blob")
	if not data.is_empty():
		f.store_buffer(data)
	var write_err := f.get_error()
	f.close()
	if write_err != OK:
		DirAccess.remove_absolute(tmp)
		return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Failed writing CAS temp blob")
	var err := DirAccess.rename_absolute(tmp, dst)
	if err != OK:
		DirAccess.remove_absolute(tmp)
		if not FileAccess.file_exists(dst):
			return ResultScript.fail("ERR_FS_IO_FAILED", 6, "CAS atomic rename failed")
	return ResultScript.success(digest)

static func register_project_refs(
	store_root: String,
	project_root: String,
	lockfile_sha256: String,
	hashes: PackedStringArray,
	trees: PackedStringArray = PackedStringArray()
) -> RefCounted:
	var normalized_root := normalize_path_key(project_root)
	var proj_hash := sha256_bytes(normalized_root.to_utf8_buffer())
	var proj_dir := store_root.path_join("projects")
	DirAccess.make_dir_recursive_absolute(proj_dir)
	var payload := {
		"schema_version": int(1),
		"project_root": normalized_root,
		"lockfile": normalized_root.path_join("godot-lock.json"),
		"lockfile_sha256": lockfile_sha256,
		"last_seen_at": Time.get_datetime_string_from_system(true) + "Z",
		"referenced_hashes": Array(hashes),
		"referenced_trees": Array(trees),
	}
	var dst := proj_dir.path_join(proj_hash + ".json")
	var tmp := "%s.tmp.%d.%d" % [dst, OS.get_process_id(), Time.get_ticks_usec()]
	var f := FileAccess.open(tmp, FileAccess.WRITE)
	if f == null:
		return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Cannot write project ref")
	f.store_string(JSON.stringify(payload, "  ", true) + "\n")
	var write_err := f.get_error()
	f.close()
	if write_err != OK:
		DirAccess.remove_absolute(tmp)
		return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Failed writing project ref")
	var err := DirAccess.rename_absolute(tmp, dst)
	if err != OK:
		DirAccess.remove_absolute(tmp)
		return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Atomic project ref rename failed")
	return ResultScript.success(dst)
