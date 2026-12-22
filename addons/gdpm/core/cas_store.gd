class_name GdpmCasStore
extends RefCounted

# Pure GDScript SHA-256 Content-Addressed Store (256-bucket files/<h[0:2]>/<h[2:]> + sharded projects/<hash>.json)

static func ensure_gdignore(dir_path: String) -> void:
	DirAccess.make_dir_recursive_absolute(dir_path)
	var p := dir_path.path_join(".gdignore")
	if not FileAccess.file_exists(p):
		var f := FileAccess.open(p, FileAccess.WRITE)
		if f != null:
			f.close()

static func blob_path(store_root: String, sha256_hex: String) -> String:
	return store_root.path_join("files").path_join(sha256_hex.substr(0, 2)).path_join(sha256_hex.substr(2))

static func sha256_bytes(data: PackedByteArray) -> String:
	var ctx := HashingContext.new()
	ctx.start(HashingContext.HASH_SHA256)
	ctx.update(data)
	return ctx.finish().hex_encode()

static func ingest_bytes(store_root: String, data: PackedByteArray) -> GdpmResult:
	var digest := sha256_bytes(data)
	var dst := blob_path(store_root, digest)
	if FileAccess.file_exists(dst):
		return GdpmResult.success(digest)
	ensure_gdignore(store_root)
	DirAccess.make_dir_recursive_absolute(store_root.path_join("tmp"))
	DirAccess.make_dir_recursive_absolute(dst.get_base_dir())
	var tmp := store_root.path_join("tmp").path_join("%s.tmp.%d" % [digest, OS.get_process_id()])
	var f := FileAccess.open(tmp, FileAccess.WRITE)
	if f == null:
		return GdpmResult.fail("ERR_FS_IO_FAILED", 6, "Cannot write CAS temp blob")
	f.store_buffer(data)
	f.close()
	var err := DirAccess.rename_absolute(tmp, dst)
	if err != OK and not FileAccess.file_exists(dst):
		return GdpmResult.fail("ERR_FS_IO_FAILED", 6, "CAS atomic rename failed")
	return GdpmResult.success(digest)

static func register_project_refs(
	store_root: String,
	project_root: String,
	lockfile_sha256: String,
	hashes: PackedStringArray,
	trees: PackedStringArray = PackedStringArray()
) -> GdpmResult:
	var proj_hash := sha256_bytes(project_root.to_utf8_buffer())
	var proj_dir := store_root.path_join("projects")
	DirAccess.make_dir_recursive_absolute(proj_dir)
	var payload := {
		"schema_version": int(1),
		"project_root": project_root,
		"lockfile": project_root.path_join("godot-lock.json"),
		"lockfile_sha256": lockfile_sha256,
		"last_seen_at": Time.get_datetime_string_from_system(true) + "Z",
		"referenced_hashes": Array(hashes),
		"referenced_trees": Array(trees),
	}
	var dst := proj_dir.path_join(proj_hash + ".json")
	var tmp := dst + ".tmp." + str(OS.get_process_id())
	var f := FileAccess.open(tmp, FileAccess.WRITE)
	if f == null:
		return GdpmResult.fail("ERR_FS_IO_FAILED", 6, "Cannot write project ref")
	f.store_string(JSON.stringify(payload, "  ", true) + "\n")
	f.close()
	DirAccess.rename_absolute(tmp, dst)
	return GdpmResult.success(dst)
