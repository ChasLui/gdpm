class_name GdpmLinker
extends RefCounted

static func _has_unsafe_shell_chars(p: String) -> bool:
	for ch in ["&", "|", ";", "^", "<", ">", "\"", "\n", "\r", "%", "!"]:
		if p.find(ch) != -1:
			return true
	return false

# Mandatory DirAccess.is_link() guard (SEC-06 & SEC-07, godot-ai #185)
static func safe_remove_path(abs_path: String) -> GdpmResult:
	if not DirAccess.dir_exists_absolute(abs_path) and not FileAccess.file_exists(abs_path):
		return GdpmResult.success(true)
	var parent_dir := DirAccess.open(abs_path.get_base_dir())
	if parent_dir != null and parent_dir.is_link(abs_path.get_file()):
		# NEVER traverse into symlink or Windows NTFS Directory Junction
		if OS.get_name() == "Windows":
			if _has_unsafe_shell_chars(abs_path):
				return GdpmResult.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Unsafe shell characters in junction path")
			var out: Array = []
			OS.execute("cmd", ["/c", "rmdir", abs_path], out, true)
		else:
			DirAccess.remove_absolute(abs_path)
		return GdpmResult.success(true)
	if DirAccess.dir_exists_absolute(abs_path):
		var d := DirAccess.open(abs_path)
		if d != null:
			d.list_dir_begin()
			var name := d.get_next()
			while name != "":
				if name != "." and name != "..":
					var child := abs_path.path_join(name)
					var res := safe_remove_path(child)
					if not res.ok:
						return res
				name = d.get_next()
			d.list_dir_end()
		DirAccess.remove_absolute(abs_path)
	else:
		DirAccess.remove_absolute(abs_path)
	return GdpmResult.success(true)

static func create_dir_link(link_path: String, target_path: String) -> GdpmResult:
	if OS.get_name() == "Windows":
		if _has_unsafe_shell_chars(link_path) or _has_unsafe_shell_chars(target_path):
			return GdpmResult.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Unsafe shell characters in junction path")
		var out: Array = []
		var rc := OS.execute("cmd", ["/c", "mklink", "/J", link_path, target_path], out, true)
		if rc != 0:
			return GdpmResult.fail("ERR_FS_IO_FAILED", 6, "mklink /J failed")
		return GdpmResult.success("junction")
	var d := DirAccess.open(link_path.get_base_dir())
	if d == null or d.create_link(target_path, link_path) != OK:
		return GdpmResult.fail("ERR_FS_IO_FAILED", 6, "DirAccess.create_link failed")
	return GdpmResult.success("symlink")
