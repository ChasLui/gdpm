class_name GdpmLockfile
extends RefCounted

const ResultScript := preload("res://addons/gdpm/core/gdpm_result.gd")

static func coerce_integers(lock_dict: Dictionary) -> Dictionary:
	var out := lock_dict.duplicate(true)
	if out.has("lockfile_version"):
		out["lockfile_version"] = int(out["lockfile_version"])
	if out.has("packages") and typeof(out["packages"]) == TYPE_DICTIONARY:
		var pkgs: Dictionary = out["packages"]
		for pkg_id in pkgs.keys():
			if typeof(pkgs[pkg_id]) != TYPE_DICTIONARY:
				continue
			var pkg: Dictionary = pkgs[pkg_id]
			if pkg.has("files") and typeof(pkg["files"]) == TYPE_DICTIONARY:
				var files: Dictionary = pkg["files"]
				for rel in files.keys():
					if typeof(files[rel]) != TYPE_DICTIONARY:
						continue
					var fm: Dictionary = files[rel]
					if fm.has("size"):
						fm["size"] = int(fm["size"])
	return out

static func load_from_file(abs_path: String) -> RefCounted:
	if not FileAccess.file_exists(abs_path):
		return ResultScript.fail("ERR_LOCKFILE_DRIFT", 7, "godot-lock.json not found")
	var parsed = JSON.parse_string(FileAccess.get_file_as_string(abs_path))
	if typeof(parsed) != TYPE_DICTIONARY:
		return ResultScript.fail("ERR_LOCKFILE_UNSUPPORTED", 2, "Corrupt godot-lock.json")
	var coerced := coerce_integers(parsed)
	if int(coerced.get("lockfile_version", 0)) != 1:
		return ResultScript.fail("ERR_LOCKFILE_UNSUPPORTED", 2, "Unsupported lockfile_version")
	return ResultScript.success(coerced)

static func save_to_file(abs_path: String, lock_dict: Dictionary) -> RefCounted:
	var coerced := coerce_integers(lock_dict)
	var text := JSON.stringify(coerced, "  ", true) + "\n"
	var tmp := "%s.tmp.%d.%d" % [abs_path, OS.get_process_id(), Time.get_ticks_usec()]
	var f := FileAccess.open(tmp, FileAccess.WRITE)
	if f == null:
		return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Cannot write temp lockfile")
	f.store_string(text)
	var write_err := f.get_error()
	f.close()
	if write_err != OK:
		DirAccess.remove_absolute(tmp)
		return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Failed writing temp lockfile")
	var err := DirAccess.rename_absolute(tmp, abs_path)
	if err != OK:
		DirAccess.remove_absolute(tmp)
		return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Atomic lockfile rename failed")
	return ResultScript.success(abs_path)
