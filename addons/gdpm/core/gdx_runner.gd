class_name GdpmGdxRunner
extends RefCounted

# Pure GDScript gdx Ephemeral Tool Runner
# Handles Tier-1 local bin lookup, Windows *_console.exe selection, -- passthrough (#114461),
# non-blocking OS.execute_with_pipe() + Thread streaming, and OS.kill(pid) cancellation.

var _active_pid: int = -1
var _reader_thread: Thread = null

static func resolve_godot_executable() -> String:
	var exec_path := OS.get_executable_path()
	if OS.get_name() == "Windows" and exec_path.ends_with(".exe") and not exec_path.ends_with("_console.exe"):
		var console_path := exec_path.substr(0, exec_path.length() - 4) + "_console.exe"
		if FileAccess.file_exists(console_path):
			return console_path
	return exec_path

static func find_tier1_local_bin(project_root: String, tool_name: String) -> String:
	var addons_dir := project_root.path_join("addons")
	var d := DirAccess.open(addons_dir)
	if d == null:
		return ""
	d.list_dir_begin()
	var sub := d.get_next()
	while sub != "":
		if d.current_is_dir() and not sub.begins_with("."):
			var mpath := addons_dir.path_join(sub).path_join("godot.json")
			if FileAccess.file_exists(mpath):
				var parsed = JSON.parse_string(FileAccess.get_file_as_string(mpath))
				if typeof(parsed) == TYPE_DICTIONARY and parsed.has("bin"):
					var bins: Dictionary = parsed["bin"]
					if bins.has(tool_name):
						d.list_dir_end()
						return addons_dir.path_join(sub).path_join(str(bins[tool_name]))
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

func cancel() -> void:
	if _active_pid > 0:
		OS.kill(_active_pid)
		_active_pid = -1
	if _reader_thread != null and _reader_thread.is_started():
		_reader_thread.wait_to_finish()
		_reader_thread = null
