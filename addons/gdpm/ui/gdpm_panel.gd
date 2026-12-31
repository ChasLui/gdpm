@tool
class_name GdpmPanel
extends Control

const ManifestScript := preload("res://addons/gdpm/core/manifest.gd")
const LockfileScript := preload("res://addons/gdpm/core/lockfile.gd")
const CasStoreScript := preload("res://addons/gdpm/core/cas_store.gd")
const GdxRunnerScript := preload("res://addons/gdpm/core/gdx_runner.gd")
const ReviewDialogScript := preload("res://addons/gdpm/ui/review_dialog.gd")
const GdxConfirmDialogScript := preload("res://addons/gdpm/ui/gdx_confirm_dialog.gd")

var _tabs: TabContainer = null
var _status_label: Label = null
var _deps_list: ItemList = null
var _search_input: LineEdit = null
var _search_results: RichTextLabel = null
var _gdx_input: LineEdit = null
var _gdx_output: RichTextLabel = null
var _store_label: RichTextLabel = null
var _review_dialog: ConfirmationDialog = null
var _gdx_dialog: ConfirmationDialog = null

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

	_review_dialog = ReviewDialogScript.new()
	_review_dialog.review_confirmed.connect(_on_review_confirmed)
	add_child(_review_dialog)
	_gdx_dialog = GdxConfirmDialogScript.new()
	_gdx_dialog.execution_approved.connect(_on_gdx_approved)
	add_child(_gdx_dialog)

	_build_deps_tab()
	_build_browse_tab()
	_build_gdx_tab()
	_build_store_tab()
	refresh_all()

func _collect_risk_files() -> PackedStringArray:
	var project_root := ProjectSettings.globalize_path("res://")
	var rel := "addons"
	var mres := ManifestScript.load_from_file(project_root.path_join("godot.json"))
	if mres.ok:
		var ir := str(mres.value.get("install_root", "res://addons"))
		if ir.begins_with("res://") and ir.length() > 6:
			rel = ir.substr(6)
	var addons_dir := project_root.path_join(rel)
	var hits := PackedStringArray()
	var visited: Dictionary = {}
	_scan_risk_dir(addons_dir, addons_dir, hits, visited, 0)
	return hits

func _scan_risk_dir(root_dir: String, cur_dir: String, hits: PackedStringArray, visited: Dictionary, depth: int) -> void:
	if depth > 32 or visited.has(cur_dir):
		return
	visited[cur_dir] = true
	var d := DirAccess.open(cur_dir)
	if d == null:
		return
	d.list_dir_begin()
	var name := d.get_next()
	while not name.is_empty():
		if name != "." and name != "..":
			var child := cur_dir.path_join(name)
			if d.is_link(name):
				name = d.get_next()
				continue
			if d.current_is_dir():
				_scan_risk_dir(root_dir, child, hits, visited, depth + 1)
			elif name.ends_with(".gdextension"):
				hits.append(child.substr(root_dir.length()).trim_prefix("/"))
			elif name.ends_with(".gd"):
				var src := FileAccess.get_file_as_string(child)
				if src.find("@tool") != -1 or src.find("extends EditorPlugin") != -1:
					hits.append(child.substr(root_dir.length()).trim_prefix("/"))
		name = d.get_next()
	d.list_dir_end()

func _on_review_confirmed(enable_after_install: bool, _excluded_paths: PackedStringArray) -> void:
	if _status_label != null:
		_status_label.text = "gdpm 0.1.0 | Review confirmed (enable=%s)" % str(enable_after_install)

func _on_gdx_approved(tool_spec: String) -> void:
	if _gdx_output != null:
		_gdx_output.text = "Run via CLI: gdpm dlx %s --yes" % tool_spec

func _build_deps_tab() -> void:
	var page := VBoxContainer.new()
	page.name = "Dependencies"
	_tabs.add_child(page)
	var bar := HBoxContainer.new()
	page.add_child(bar)
	var refresh_btn := Button.new()
	refresh_btn.text = "Refresh"
	refresh_btn.pressed.connect(refresh_all)
	bar.add_child(refresh_btn)
	var review_btn := Button.new()
	review_btn.text = "Security Review"
	review_btn.pressed.connect(func() -> void:
		if _review_dialog != null:
			_review_dialog.populate_risks(_collect_risk_files())
			_review_dialog.popup_centered()
	)
	bar.add_child(review_btn)
	_deps_list = ItemList.new()
	_deps_list.size_flags_vertical = Control.SIZE_EXPAND_FILL
	page.add_child(_deps_list)

func _build_browse_tab() -> void:
	var page := VBoxContainer.new()
	page.name = "Browse & Add"
	_tabs.add_child(page)
	var bar := HBoxContainer.new()
	page.add_child(bar)
	_search_input = LineEdit.new()
	_search_input.placeholder_text = "Filter registry package..."
	_search_input.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	bar.add_child(_search_input)
	var search_btn := Button.new()
	search_btn.text = "Search"
	search_btn.pressed.connect(_on_search_pressed)
	bar.add_child(search_btn)
	_search_results = RichTextLabel.new()
	_search_results.size_flags_vertical = Control.SIZE_EXPAND_FILL
	page.add_child(_search_results)

func _build_gdx_tab() -> void:
	var page := VBoxContainer.new()
	page.name = "gdx Runner"
	_tabs.add_child(page)
	var bar := HBoxContainer.new()
	page.add_child(bar)
	_gdx_input = LineEdit.new()
	_gdx_input.placeholder_text = "tool[@version]"
	_gdx_input.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	bar.add_child(_gdx_input)
	var run_btn := Button.new()
	run_btn.text = "Resolve Tool"
	run_btn.pressed.connect(_on_gdx_pressed)
	bar.add_child(run_btn)
	_gdx_output = RichTextLabel.new()
	_gdx_output.size_flags_vertical = Control.SIZE_EXPAND_FILL
	page.add_child(_gdx_output)

func _build_store_tab() -> void:
	var page := VBoxContainer.new()
	page.name = "Store & Health"
	_tabs.add_child(page)
	_store_label = RichTextLabel.new()
	_store_label.size_flags_vertical = Control.SIZE_EXPAND_FILL
	page.add_child(_store_label)

func refresh_all() -> void:
	var project_root := ProjectSettings.globalize_path("res://")
	var mres := ManifestScript.load_from_file(project_root.path_join("godot.json"))
	if _deps_list != null:
		_deps_list.clear()
	if not mres.ok:
		if _status_label != null:
			_status_label.text = "gdpm 0.1.0 | No valid godot.json"
		return
	var manifest: Dictionary = mres.value
	var mhash := ManifestScript.compute_manifest_hash(manifest)
	var lock_res := LockfileScript.load_from_file(project_root.path_join("godot-lock.json"))
	var synced: bool = bool(lock_res.ok) and str(lock_res.value.get("manifest_hash", "")) == mhash
	if _status_label != null:
		_status_label.text = "gdpm 0.1.0 | %s | lock=%s" % [str(manifest.get("name", "")), "synced" if synced else "drift"]
	if _deps_list != null and lock_res.ok:
		var pkgs: Dictionary = lock_res.value.get("packages", {})
		for pkg_id in pkgs.keys():
			var entry: Dictionary = pkgs[pkg_id]
			_deps_list.add_item("%s@%s (%s)" % [str(pkg_id), str(entry.get("version", "")), str(entry.get("source", ""))])
	if _store_label != null:
		var store_root := CasStoreScript.default_store_dir()
		_store_label.text = "Store: %s\nManifest Hash: %s\nLock Synced: %s" % [store_root, mhash, str(synced)]

func _on_search_pressed() -> void:
	var query := _search_input.text.strip_edges().to_lower() if _search_input != null else ""
	if _search_results == null:
		return
	_search_results.text = "Search via CLI: gdpm search %s --json" % query

func _on_gdx_pressed() -> void:
	var tool_name := _gdx_input.text.strip_edges() if _gdx_input != null else ""
	if tool_name.is_empty() or _gdx_output == null:
		return
	var project_root := ProjectSettings.globalize_path("res://")
	var local_bin := GdxRunnerScript.find_tier1_local_bin(project_root, tool_name)
	if not local_bin.is_empty():
		_gdx_output.text = "Tier-1 local tool: " + local_bin
	else:
		_gdx_output.text = "Not found locally; confirm remote gdx execution."
		if _gdx_dialog != null:
			_gdx_dialog.prompt_for_tool(tool_name, "registry://default", "pending", false)
