@tool
class_name GdpmGdxConfirmDialog
extends ConfirmationDialog

# Security confirmation modal for uncached remote gdx tools & requires_editor: true warnings
signal execution_approved(tool_spec: String)

var _info_label: Label = null
var _editor_warning: Label = null
var _pending_spec: String = ""

func _ready() -> void:
	title = "gdx - Remote Tool Execution Confirmation"
	var vbox := VBoxContainer.new()
	add_child(vbox)

	_editor_warning = Label.new()
	_editor_warning.visible = false
	_editor_warning.add_theme_color_override("font_color", Color(1.0, 0.45, 0.2))
	vbox.add_child(_editor_warning)

	_info_label = Label.new()
	vbox.add_child(_info_label)

	confirmed.connect(func() -> void:
		execution_approved.emit(_pending_spec)
	)

func prompt_for_tool(spec: String, source_url: String, archive_sha256: String, requires_editor: bool) -> void:
	_pending_spec = spec
	_info_label.text = "Tool: %s\nSource: %s\nSHA-256: %s" % [spec, source_url, archive_sha256]
	if requires_editor:
		_editor_warning.visible = true
		_editor_warning.text = "HIGH RISK: This tool requests --headless --editor (EditorInterface access)."
	else:
		_editor_warning.visible = false
	popup_centered()
