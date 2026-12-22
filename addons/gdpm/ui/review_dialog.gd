@tool
class_name GdpmReviewDialog
extends ConfirmationDialog

# Pre-Install File-Tree Review Dialog (default auto_enable: false, highlights @tool / EditorPlugin / .gdextension)
signal review_confirmed(enable_after_install: bool, excluded_paths: PackedStringArray)

var _enable_checkbox: CheckBox = null
var _risk_label: Label = null

func _ready() -> void:
	title = "gdpm - Pre-Install Security Review"
	var vbox := VBoxContainer.new()
	add_child(vbox)

	_risk_label = Label.new()
	_risk_label.text = "No high-risk files detected."
	vbox.add_child(_risk_label)

	_enable_checkbox = CheckBox.new()
	_enable_checkbox.text = "Enable plugin after filesystem scan (default: off for security)"
	_enable_checkbox.button_pressed = false
	vbox.add_child(_enable_checkbox)

	confirmed.connect(func() -> void:
		review_confirmed.emit(_enable_checkbox.button_pressed, PackedStringArray())
	)

func populate_risks(risk_files: PackedStringArray) -> void:
	if risk_files.is_empty():
		_risk_label.text = "No @tool / EditorPlugin / .gdextension files detected."
	else:
		_risk_label.text = "High-risk files detected (%d): %s" % [risk_files.size(), ", ".join(risk_files)]
	_enable_checkbox.button_pressed = false
