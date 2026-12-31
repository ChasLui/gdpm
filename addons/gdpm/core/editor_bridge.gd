class_name GdpmEditorBridge
extends RefCounted

const ResultScript := preload("res://addons/gdpm/core/gdpm_result.gd")

static var _sync_in_progress: bool = false
static var _sync_pending: bool = false

static func is_editor_runtime() -> bool:
	return Engine.is_editor_hint()

static func sync_filesystem_coalesced() -> RefCounted:
	if not is_editor_runtime():
		return ResultScript.success(false)
	if not Engine.has_singleton("EditorInterface"):
		return ResultScript.success(false)
	if _sync_in_progress:
		_sync_pending = true
		return ResultScript.success(false)
	_sync_in_progress = true
	var editor_iface: Object = Engine.get_singleton("EditorInterface")
	var fs: Object = editor_iface.call("get_resource_filesystem")
	if fs == null:
		_sync_in_progress = false
		return ResultScript.success(false)
	while true:
		_sync_pending = false
		if bool(fs.call("is_scanning")):
			await fs.filesystem_changed
		fs.call("scan")
		await fs.filesystem_changed
		if not _sync_pending:
			break
	_sync_in_progress = false
	return ResultScript.success(true)
