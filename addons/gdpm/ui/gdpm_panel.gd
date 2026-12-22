@tool
class_name GdpmPanel
extends Control

# 4-Tab Bottom Panel (Dependencies | Browse & Add | gdx Runner | Store & Health)
var _tabs: TabContainer = null
var _status_label: Label = null

func _ready() -> void:
	if not Engine.is_editor_hint():
		return
	custom_minimum_size = Vector2(0, 220)
	var vbox := VBoxContainer.new()
	vbox.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	add_child(vbox)

	_status_label = Label.new()
	_status_label.text = "gdpm 0.1.0 | Ready"
	vbox.add_child(_status_label)

	_tabs = TabContainer.new()
	_tabs.size_flags_vertical = Control.SIZE_EXPAND_FILL
	vbox.add_child(_tabs)

	for title in ["Dependencies", "Browse & Add", "gdx Runner", "Store & Health"]:
		var page := VBoxContainer.new()
		page.name = title
		_tabs.add_child(page)
