class_name GdpmLinker
extends RefCounted

const ResultScript := preload("res://addons/gdpm/core/gdpm_result.gd")

static func _strip_trailing_slash(raw_path: String) -> String:
	var p := raw_path
	while p.length() > 1 and (p.ends_with("/") or p.ends_with("\\")):
		if p.length() == 3 and p[1] == ":":
			break
		p = p.substr(0, p.length() - 1)
	return p

static func _has_unsafe_shell_chars(p: String) -> bool:
	for ch in ["&", "|", ";", "^", "<", ">", "\"", "(", ")", "\n", "\r", "%", "!"]:
		if p.find(ch) != -1:
			return true
	if OS.get_name() == "Windows" and p.begins_with("/"):
		return true
	return false

static func is_link_path(abs_path: String) -> bool:
	var clean := _strip_trailing_slash(abs_path)
	var parent_path := clean.get_base_dir()
	var entry_name := clean.get_file()
	if parent_path.is_empty() or entry_name.is_empty():
		return false
	var parent_dir := DirAccess.open(parent_path)
	if parent_dir == null:
		return false
	return parent_dir.is_link(entry_name)

static func safe_remove_path(abs_path: String) -> RefCounted:
	var clean := _strip_trailing_slash(abs_path)
	if clean.is_empty():
		return ResultScript.success(true)
	if is_link_path(clean):
		if OS.get_name() == "Windows":
			if _has_unsafe_shell_chars(clean):
				return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Unsafe shell characters in junction path")
			var out: Array = []
			var rc := OS.execute("cmd", ["/c", "rmdir", clean], out, true)
			if rc != 0:
				return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Failed removing junction: " + clean)
		else:
			var rm_err := DirAccess.remove_absolute(clean)
			if rm_err != OK:
				return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Failed removing symlink: " + clean)
		return ResultScript.success(true)
	if not DirAccess.dir_exists_absolute(clean) and not FileAccess.file_exists(clean):
		return ResultScript.success(true)
	if DirAccess.dir_exists_absolute(clean):
		var d := DirAccess.open(clean)
		if d == null:
			return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Cannot open directory: " + clean)
		d.include_hidden = true
		d.list_dir_begin()
		var name := d.get_next()
		while name != "":
			if name != "." and name != "..":
				var child := clean.path_join(name)
				var res := safe_remove_path(child)
				if not res.ok:
					d.list_dir_end()
					return res
			name = d.get_next()
		d.list_dir_end()
		var dir_err := DirAccess.remove_absolute(clean)
		if dir_err != OK:
			return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Failed removing directory: " + clean)
	else:
		var file_err := DirAccess.remove_absolute(clean)
		if file_err != OK:
			return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Failed removing file: " + clean)
	return ResultScript.success(true)

static func create_dir_link(link_path: String, target_path: String) -> RefCounted:
	var clean_link := _strip_trailing_slash(link_path)
	var clean_target := _strip_trailing_slash(target_path)
	if OS.get_name() == "Windows":
		if _has_unsafe_shell_chars(clean_link) or _has_unsafe_shell_chars(clean_target):
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Unsafe shell characters in junction path")
		var out: Array = []
		var rc := OS.execute("cmd", ["/c", "mklink", "/J", clean_link, clean_target], out, true)
		if rc != 0:
			return ResultScript.fail("ERR_FS_IO_FAILED", 6, "mklink /J failed")
		return ResultScript.success("junction")
	var d := DirAccess.open(clean_link.get_base_dir())
	if d == null or d.create_link(clean_target, clean_link) != OK:
		return ResultScript.fail("ERR_FS_IO_FAILED", 6, "DirAccess.create_link failed")
	return ResultScript.success("symlink")
