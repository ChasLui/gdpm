class_name GdpmEditorBridge
extends RefCounted

# Sole authoritative check (NEVER use Engine.has_singleton("EditorInterface"))
static func is_editor_runtime() -> bool:
	return Engine.is_editor_hint()

# Coalesced scan respecting godot-ai #83
static func sync_filesystem_coalesced(tree: SceneTree) -> GdpmResult:
	if not is_editor_runtime():
		return GdpmResult.success(false)
	var fs := EditorInterface.get_resource_filesystem()
	while fs.is_scanning():
		await fs.filesystem_changed
	fs.scan()
	await fs.filesystem_changed
	return GdpmResult.success(true)

static func apply_plugin_enable_state(project_root: String, pkg_id: String, enable: bool) -> GdpmResult:
	if is_editor_runtime():
		EditorInterface.set_plugin_enabled(pkg_id, enable)
		return GdpmResult.success(true)
	# Headless safety: NEVER write [editor_plugins] if .godot/ does not exist (avoids is_cmdline_mode crash)
	if not DirAccess.dir_exists_absolute(project_root.path_join(".godot")):
		return GdpmResult.success(false, ["Skipped [editor_plugins] update: project has no .godot/ directory yet"])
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
	return GdpmResult.success(true)
