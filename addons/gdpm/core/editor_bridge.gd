class_name GdpmEditorBridge
extends RefCounted

const ResultScript := preload("res://addons/gdpm/core/gdpm_result.gd")

static func is_editor_runtime() -> bool:
	return Engine.is_editor_hint()

static func sync_filesystem_coalesced(tree: SceneTree) -> RefCounted:
	if not is_editor_runtime():
		return ResultScript.success(false)
	var fs := EditorInterface.get_resource_filesystem()
	while fs.is_scanning():
		await fs.filesystem_changed
	fs.scan()
	await fs.filesystem_changed
	return ResultScript.success(true)

static func apply_plugin_enable_state(project_root: String, pkg_id: String, enable: bool) -> RefCounted:
	if is_editor_runtime():
		EditorInterface.set_plugin_enabled(pkg_id, enable)
		return ResultScript.success(true)
	if not DirAccess.dir_exists_absolute(project_root.path_join(".godot")):
		return ResultScript.success(false, ["Skipped [editor_plugins] update: project has no .godot/ directory yet"])
	var enabled: PackedStringArray = ProjectSettings.get_setting("editor_plugins/enabled", PackedStringArray())
	var entry := "res://addons/%s/plugin.cfg" % pkg_id
	if enable and not (entry in enabled):
		enabled.append(entry)
	elif not enable and (entry in enabled):
		var idx := enabled.find(entry)
		if idx != -1:
			enabled.remove_at(idx)
	ProjectSettings.set_setting("editor_plugins/enabled", enabled)
	ProjectSettings.save()
	return ResultScript.success(true)
