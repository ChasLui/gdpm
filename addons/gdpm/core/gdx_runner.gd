class_name GdpmGdxRunner
extends RefCounted

const ManifestScript := preload("res://addons/gdpm/core/manifest.gd")

static func resolve_godot_executable() -> String:
	var exec_path := OS.get_executable_path()
	if OS.get_name() == "Windows" and exec_path.ends_with(".exe") and not exec_path.ends_with("_console.exe"):
		var console_path := exec_path.substr(0, exec_path.length() - 4) + "_console.exe"
		if FileAccess.file_exists(console_path):
			return console_path
	return exec_path

static func _resolve_install_root(project_root: String) -> String:
	var rel := "addons"
	var mpath := project_root.path_join("godot.json")
	if FileAccess.file_exists(mpath):
		var parsed = JSON.parse_string(FileAccess.get_file_as_string(mpath))
		if typeof(parsed) == TYPE_DICTIONARY:
			var ir := str(parsed.get("install_root", "res://addons"))
			if ir.begins_with("res://") and ir.find("..") == -1 and ir.find("\\") == -1:
				var tail := ir.substr(6).trim_prefix("/")
				if not tail.is_empty():
					rel = tail
	return project_root.path_join(rel)

static func find_tier1_local_bin(project_root: String, tool_name: String) -> String:
	var install_dir := _resolve_install_root(project_root)
	var d := DirAccess.open(install_dir)
	if d == null:
		return ""
	d.list_dir_begin()
	var sub := d.get_next()
	while sub != "":
		if d.current_is_dir() and not sub.begins_with("."):
			var mpath := install_dir.path_join(sub).path_join("godot.json")
			if FileAccess.file_exists(mpath):
				var parsed = JSON.parse_string(FileAccess.get_file_as_string(mpath))
				if typeof(parsed) == TYPE_DICTIONARY and parsed.has("bin") and typeof(parsed["bin"]) == TYPE_DICTIONARY:
					var bins: Dictionary = parsed["bin"]
					if bins.has(tool_name) and typeof(bins[tool_name]) == TYPE_STRING:
						var bin_rel := str(bins[tool_name])
						if ManifestScript.is_safe_rel_path(bin_rel):
							d.list_dir_end()
							return install_dir.path_join(sub).path_join(bin_rel)
		sub = d.get_next()
	d.list_dir_end()
	return ""

func build_args(project_root: String, entry_script: String, tool_args: PackedStringArray, requires_editor: bool) -> PackedStringArray:
	var cmd_args := PackedStringArray(["--headless"])
	if requires_editor:
		cmd_args.append("--editor")
	cmd_args.append_array(PackedStringArray(["--path", project_root, "--script", entry_script, "--"]))
	cmd_args.append_array(tool_args)
	return cmd_args
