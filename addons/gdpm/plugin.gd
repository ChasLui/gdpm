@tool
extends EditorPlugin

const CasStoreScript := preload("res://addons/gdpm/core/cas_store.gd")
const EditorBridgeScript := preload("res://addons/gdpm/core/editor_bridge.gd")
const PanelScript := preload("res://addons/gdpm/ui/gdpm_panel.gd")

var _reload_timer: Timer = null
var _panel: Control = null

func _enter_tree() -> void:
	if not Engine.is_editor_hint():
		return
	_panel = PanelScript.new()
	add_control_to_bottom_panel(_panel, "gdpm")
	_write_editor_pid()
	_reload_timer = Timer.new()
	_reload_timer.wait_time = 1.0
	_reload_timer.timeout.connect(_poll_reload_signal)
	add_child(_reload_timer)
	_reload_timer.start()

func _exit_tree() -> void:
	if _reload_timer != null:
		_reload_timer.queue_free()
		_reload_timer = null
	if _panel != null:
		remove_control_from_bottom_panel(_panel)
		_panel.queue_free()
		_panel = null
	var pid_path := ProjectSettings.globalize_path("res://.godot_pm/editor.pid")
	if FileAccess.file_exists(pid_path):
		var recorded := FileAccess.get_file_as_string(pid_path).strip_edges()
		if recorded == str(OS.get_process_id()):
			DirAccess.remove_absolute(pid_path)

func _write_editor_pid() -> void:
	var dir_path := ProjectSettings.globalize_path("res://.godot_pm")
	CasStoreScript.ensure_gdignore(dir_path)
	var f := FileAccess.open(dir_path.path_join("editor.pid"), FileAccess.WRITE)
	if f != null:
		f.store_string(str(OS.get_process_id()))
		f.close()

func _poll_reload_signal() -> void:
	var sig_path := ProjectSettings.globalize_path("res://.godot_pm/reload_signal.json")
	if FileAccess.file_exists(sig_path):
		DirAccess.remove_absolute(sig_path)
		EditorBridgeScript.sync_filesystem_coalesced()
