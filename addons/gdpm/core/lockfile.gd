class_name GdpmLockfile
extends RefCounted

# Explicit integer coercion to prevent Godot 4.x JSON.parse_string() float degradation (1 -> 1.0)
static func coerce_integers(lock_dict: Dictionary) -> Dictionary:
	var out := lock_dict.duplicate(true)
	if out.has("lockfile_version"):
		out["lockfile_version"] = int(out["lockfile_version"])
	if out.has("packages") and typeof(out["packages"]) == TYPE_DICTIONARY:
		for pkg_id in out["packages"].keys():
			var pkg: Dictionary = out["packages"][pkg_id]
			if pkg.has("files") and typeof(pkg["files"]) == TYPE_DICTIONARY:
				for rel in pkg["files"].keys():
					var fm: Dictionary = pkg["files"][rel]
					if fm.has("size"):
						fm["size"] = int(fm["size"])
	return out

static func load_from_file(abs_path: String) -> GdpmResult:
	if not FileAccess.file_exists(abs_path):
		return GdpmResult.fail("ERR_LOCKFILE_DRIFT", 7, "godot-lock.json not found")
	var parsed = JSON.parse_string(FileAccess.get_file_as_string(abs_path))
	if typeof(parsed) != TYPE_DICTIONARY:
		return GdpmResult.fail("ERR_LOCKFILE_UNSUPPORTED", 2, "Corrupt godot-lock.json")
	var coerced := coerce_integers(parsed)
	if int(coerced.get("lockfile_version", 0)) != 1:
		return GdpmResult.fail("ERR_LOCKFILE_UNSUPPORTED", 2, "Unsupported lockfile_version")
	return GdpmResult.success(coerced)

static func save_to_file(abs_path: String, lock_dict: Dictionary) -> GdpmResult:
	var coerced := coerce_integers(lock_dict)
	var text := JSON.stringify(coerced, "  ", true) + "\n"
	var tmp := abs_path + ".tmp." + str(OS.get_process_id())
	var f := FileAccess.open(tmp, FileAccess.WRITE)
	if f == null:
		return GdpmResult.fail("ERR_FS_IO_FAILED", 6, "Cannot write temp lockfile")
	f.store_string(text)
	f.close()
	var err := DirAccess.rename_absolute(tmp, abs_path)
	if err != OK:
		return GdpmResult.fail("ERR_FS_IO_FAILED", 6, "Atomic lockfile rename failed")
	return GdpmResult.success(abs_path)
