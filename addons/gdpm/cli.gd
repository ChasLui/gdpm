extends SceneTree

const ResultScript := preload("res://addons/gdpm/core/gdpm_result.gd")
const ManifestScript := preload("res://addons/gdpm/core/manifest.gd")
const LockfileScript := preload("res://addons/gdpm/core/lockfile.gd")
const CasStoreScript := preload("res://addons/gdpm/core/cas_store.gd")
const LinkerScript := preload("res://addons/gdpm/core/linker.gd")
const InstallerScript := preload("res://addons/gdpm/core/installer.gd")
const SemVerScript := preload("res://addons/gdpm/core/semver.gd")

func _initialize() -> void:
	call_deferred("_run_async")

func _resolve_store_dir(project_root: String, manifest: Dictionary, override_dir: String) -> String:
	if not override_dir.is_empty():
		return override_dir
	var env_store := OS.get_environment("GDPM_STORE_DIR")
	if not env_store.is_empty():
		return env_store
	var manifest_store := str(manifest.get("store_dir", ""))
	if not manifest_store.is_empty():
		return manifest_store
	return OS.get_cache_dir().path_join("gdpm/store")

func _resolve_install_root(project_root: String, manifest: Dictionary) -> String:
	var ir := str(manifest.get("install_root", "res://addons"))
	if ir.begins_with("res://"):
		ir = ir.substr(6)
	return project_root.path_join(ir)

func _collect_files_recursive(dir_path: String, out_files: Array[String]) -> void:
	var d := DirAccess.open(dir_path)
	if d == null:
		return
	d.list_dir_begin()
	var name := d.get_next()
	while not name.is_empty():
		if name != "." and name != "..":
			var child := dir_path.path_join(name)
			if d.current_is_dir():
				_collect_files_recursive(child, out_files)
			else:
				out_files.append(child)
		name = d.get_next()
	d.list_dir_end()

func _project_fields(data: Dictionary, fields_csv: String) -> Dictionary:
	var out: Dictionary = {}
	for raw_key in fields_csv.split(",", false):
		var key := raw_key.strip_edges()
		if data.has(key):
			out[key] = data[key]
	return out

func _cmd_install(project_root: String, store_override: String, is_ci: bool, offline: bool, dry_run: bool) -> RefCounted:
	var mres := ManifestScript.load_from_file(project_root.path_join("godot.json"))
	if not mres.ok:
		return mres
	var manifest: Dictionary = mres.value
	var mhash := ManifestScript.compute_manifest_hash(manifest)
	var store_root := _resolve_store_dir(project_root, manifest, store_override)
	var install_root := _resolve_install_root(project_root, manifest)
	CasStoreScript.ensure_gdignore(project_root.path_join(".godot_pm"))

	var lock_path := project_root.path_join("godot-lock.json")
	var lock_res := LockfileScript.load_from_file(lock_path)
	if is_ci:
		if not lock_res.ok:
			return lock_res
		if str(lock_res.value.get("manifest_hash", "")) != mhash:
			return ResultScript.fail("ERR_LOCKFILE_DRIFT", 7, "manifest_hash mismatch between godot.json and godot-lock.json")

	var deps: Dictionary = manifest.get("dependencies", {})
	var registries: Dictionary = manifest.get("registries", {})
	var ops: Array = []
	if dry_run:
		for pkg_id in deps.keys():
			var spec: Dictionary = deps[pkg_id]
			ops.append({"action": "add", "pkg_id": str(pkg_id), "source": str(spec.get("source", "registry"))})
		var plan_obj := {
			"manifest_hash": mhash,
			"operations": ops,
			"risk_summary": {
				"tool_scripts": [],
				"editor_plugins": [],
				"gdextensions": [],
				"executable_paths": [],
				"requires_editor": false,
			},
		}
		plan_obj["plan_hash"] = "sha256:" + CasStoreScript.sha256_bytes(JSON.stringify(plan_obj, "", true).to_utf8_buffer())
		return ResultScript.success(plan_obj)

	var new_packages: Dictionary = {}
	var root_deps: Dictionary = {}
	var all_hashes := PackedStringArray()
	var installed_count: int = 0
	var cas_hits: int = 0
	var downloaded_count: int = 0

	if offline and lock_res.ok:
		var locked_pkgs: Dictionary = lock_res.value.get("packages", {})
		for pkg_key in locked_pkgs.keys():
			var pkg_id := str(pkg_key)
			var lp: Dictionary = locked_pkgs[pkg_key]
			var files_meta: Dictionary = lp.get("files", {})
			var restore_res := InstallerScript.install_from_lockfile_cas(project_root, install_root, store_root, pkg_id, files_meta)
			if not restore_res.ok:
				return restore_res
			for h in restore_res.value["cas_hashes"]:
				all_hashes.append(str(h))
			cas_hits += 1
			installed_count += 1
	else:
		var default_reg := str(registries.get("default", ""))
		if default_reg.begins_with("file://"):
			var idx_path := default_reg.substr(7)
			if not FileAccess.file_exists(idx_path):
				return ResultScript.fail("ERR_REGISTRY_NOT_FOUND", 4, "Registry index not found: " + idx_path)
			var idx_doc = JSON.parse_string(FileAccess.get_file_as_string(idx_path))
			if typeof(idx_doc) != TYPE_DICTIONARY:
				return ResultScript.fail("ERR_SCHEMA_INVALID", 4, "Invalid registry JSON")
			var details: Dictionary = idx_doc.get("package_details", {})
			for pkg_key in deps.keys():
				var pkg_id := str(pkg_key)
				var spec: Dictionary = deps[pkg_key]
				var ver_range := str(spec.get("version", "*"))
				root_deps[pkg_id] = ver_range
				if not details.has(pkg_id):
					return ResultScript.fail("ERR_REGISTRY_NOT_FOUND", 4, "Package not found: " + pkg_id)
				var versions: Dictionary = details[pkg_id].get("versions", {})
				var best_ver := ""
				var best_sv: RefCounted = null
				var best_meta: Dictionary = {}
				for vstr in versions.keys():
					var sv := SemVerScript.parse(str(vstr))
					if sv == null or not SemVerScript.satisfies(str(vstr), ver_range):
						continue
					if best_sv == null or sv.compare(best_sv) > 0:
						best_sv = sv
						best_ver = str(vstr)
						best_meta = versions[vstr]
				if best_sv == null:
					return ResultScript.fail("ERR_SEMVER_CONFLICT", 3, "No matching version for " + pkg_id)
				var dl_url := str(best_meta.get("download_url", ""))
				if not dl_url.begins_with("file://"):
					return ResultScript.fail("ERR_UNSUPPORTED_OPERATION", 4, "Fallback CLI only handles file:// registries synchronously")
				var zip_path := dl_url.substr(7)
				var inst_res := InstallerScript.extract_and_install_zip(
					project_root,
					install_root,
					store_root,
					pkg_id,
					zip_path,
					str(best_meta.get("archive_sha256", "")),
					bool(best_meta.get("strip_single_root", true)),
					str(spec.get("subfolder", best_meta.get("subfolder", ""))),
					spec.get("exclude", [])
				)
				if not inst_res.ok:
					return inst_res
				downloaded_count += 1
				installed_count += 1
				for h in inst_res.value["cas_hashes"]:
					all_hashes.append(str(h))
				new_packages[pkg_id] = {
					"auto_enable": bool(spec.get("auto_enable", false)),
					"bin": best_meta.get("bin", {}),
					"dependencies": best_meta.get("dependencies", {}),
					"download": {
						"archive_sha256": inst_res.value["archive_sha256"],
						"url": dl_url,
					},
					"extraction": {
						"exclude": spec.get("exclude", []),
						"executable_paths": best_meta.get("executable_paths", []),
						"strip_single_root": bool(best_meta.get("strip_single_root", true)),
						"subfolder": str(spec.get("subfolder", best_meta.get("subfolder", ""))),
					},
					"files": inst_res.value["files"],
					"godot_version": str(best_meta.get("godot_version", ">=4.7.0 <5.0.0")),
					"overridden": false,
					"requires_editor": bool(best_meta.get("requires_editor", false)),
					"resolved_from": {
						"registry": "default",
						"registry_url": default_reg,
					},
					"source": "registry",
					"version": best_ver,
				}
		else:
			return ResultScript.fail("ERR_UNSUPPORTED_OPERATION", 4, "Use native gdpm CLI for HTTPS registry installs")

	if not is_ci:
		var lock_dict := {
			"gdpm_version": "0.1.0",
			"godot_version_constraint": str(manifest.get("godot_version", ">=4.7.0 <5.0.0")),
			"lockfile_version": int(1),
			"manifest_hash": mhash,
			"packages": new_packages,
			"root_dependencies": root_deps,
		}
		var save_res := LockfileScript.save_to_file(lock_path, lock_dict)
		if not save_res.ok:
			return save_res
		if not all_hashes.is_empty():
			var lock_sha := CasStoreScript.sha256_bytes(FileAccess.get_file_as_bytes(lock_path))
			CasStoreScript.register_project_refs(store_root, project_root, lock_sha, all_hashes)

	return ResultScript.success({
		"installed": int(installed_count),
		"cas_hits": int(cas_hits),
		"downloaded": int(downloaded_count),
		"manifest_hash": mhash,
	})

func _run_async() -> void:
	var t0 := Time.get_ticks_msec()
	var args := OS.get_cmdline_user_args()
	var json_mode := false
	var offline := false
	var dry_run := false
	var force := false
	var project_root := ProjectSettings.globalize_path("res://")
	var store_override := ""
	var fields_csv := ""
	var positionals: Array[String] = []

	var idx := 0
	while idx < args.size():
		var arg: String = args[idx]
		if arg == "--json":
			json_mode = true
		elif arg == "--offline":
			offline = true
		elif arg == "--dry-run":
			dry_run = true
		elif arg == "--force":
			force = true
		elif arg == "--project" and idx + 1 < args.size():
			idx += 1
			project_root = args[idx]
		elif arg == "--store-dir" and idx + 1 < args.size():
			idx += 1
			store_override = args[idx]
		elif arg == "--fields" and idx + 1 < args.size():
			idx += 1
			fields_csv = args[idx]
		else:
			positionals.append(arg)
		idx += 1

	var cmd := positionals[0] if positionals.size() > 0 else "help"
	var res: RefCounted
	match cmd:
		"help", "--help", "-h":
			print("gdpm 0.1.0 (Pure GDScript Fallback CLI)")
			quit(0)
			return
		"init":
			var manifest_path := project_root.path_join("godot.json")
			if not force and FileAccess.file_exists(manifest_path):
				res = ResultScript.fail("ERR_USER_REJECTED", 5, "godot.json already exists; pass --force to overwrite")
			else:
				CasStoreScript.ensure_gdignore(project_root.path_join(".godot_pm"))
				var init_doc := {
					"$schema": "./.godot_pm/schemas/godot.schema.json",
					"name": "my-godot-game",
					"version": "0.1.0",
					"godot_version": ">=4.7.0 <5.0.0",
					"engine_flavor": "any",
					"runtime": "gdscript",
					"install_root": "res://addons",
					"cache_dir": ".godot_pm/cache",
					"store_dir": "",
					"import_method": "auto",
					"registries": {},
					"dependencies": {},
					"dev_dependencies": {},
					"overrides": {},
				}
				var out_f := FileAccess.open(manifest_path, FileAccess.WRITE)
				if out_f == null:
					res = ResultScript.fail("ERR_FS_IO_FAILED", 6, "Cannot write godot.json")
				else:
					out_f.store_string(JSON.stringify(init_doc, "  ", true) + "\n")
					out_f.close()
					res = ResultScript.success({"manifest": manifest_path})
		"validate":
			var target := positionals[1] if positionals.size() > 1 else project_root.path_join("godot.json")
			var vres := ManifestScript.load_from_file(target)
			if vres.ok:
				res = ResultScript.success({"file": target, "valid": true})
			else:
				res = vres
		"list", "inspect":
			var mres := ManifestScript.load_from_file(project_root.path_join("godot.json"))
			if not mres.ok:
				res = mres
			else:
				var mhash := ManifestScript.compute_manifest_hash(mres.value)
				var lock_res := LockfileScript.load_from_file(project_root.path_join("godot-lock.json"))
				var synced: bool = bool(lock_res.ok) and str(lock_res.value.get("manifest_hash", "")) == mhash
				res = ResultScript.success({
					"name": mres.value.get("name"),
					"version": mres.value.get("version"),
					"manifest_hash": mhash,
					"lockfile_synced": synced,
					"packages": lock_res.value.get("packages", {}) if lock_res.ok else {},
				})
		"plan":
			res = _cmd_install(project_root, store_override, false, offline, true)
		"install", "i":
			res = _cmd_install(project_root, store_override, false, offline, dry_run)
		"ci-install", "ci":
			res = _cmd_install(project_root, store_override, true, offline, dry_run)
		"remove", "rm":
			if positionals.size() < 2:
				res = ResultScript.fail("ERR_INVALID_ARGS", 2, "Usage: remove <pkg>")
			else:
				var pkg_id: String = positionals[1]
				var mres := ManifestScript.load_from_file(project_root.path_join("godot.json"))
				if not mres.ok:
					res = mres
				else:
					var manifest: Dictionary = mres.value
					if manifest.has("dependencies") and typeof(manifest["dependencies"]) == TYPE_DICTIONARY:
						manifest["dependencies"].erase(pkg_id)
					var target_dir := _resolve_install_root(project_root, manifest).path_join(pkg_id)
					var rm_res := LinkerScript.safe_remove_path(target_dir)
					if not rm_res.ok:
						res = rm_res
					else:
						var f := FileAccess.open(project_root.path_join("godot.json"), FileAccess.WRITE)
						if f != null:
							f.store_string(JSON.stringify(manifest, "  ", true) + "\n")
							f.close()
						res = ResultScript.success({"removed": pkg_id})
		"store":
			var sub := positionals[1] if positionals.size() > 1 else ""
			var m_opt := ManifestScript.load_from_file(project_root.path_join("godot.json"))
			var store_root := _resolve_store_dir(project_root, m_opt.value if m_opt.ok else {}, store_override)
			if sub == "status":
				var files: Array[String] = []
				_collect_files_recursive(store_root.path_join("files"), files)
				var total_bytes: int = 0
				for fp in files:
					total_bytes += FileAccess.get_size(fp)
				res = ResultScript.success({
					"store_root": store_root,
					"objects": int(files.size()),
					"total_bytes": int(total_bytes),
				})
			elif sub == "verify":
				var files: Array[String] = []
				_collect_files_recursive(store_root.path_join("files"), files)
				var bad: Array[String] = []
				for fp in files:
					var expected := fp.get_base_dir().get_file() + fp.get_file()
					var actual := CasStoreScript.sha256_bytes(FileAccess.get_file_as_bytes(fp))
					if actual != expected:
						bad.append(expected)
				if bad.is_empty():
					res = ResultScript.success({
						"store_root": store_root,
						"checked": int(files.size()),
						"corrupted": int(0),
					})
				else:
					res = ResultScript.fail("ERR_HASH_MISMATCH", 5, "Corrupted CAS blobs detected", {"corrupted": bad})
			else:
				res = ResultScript.fail("ERR_INVALID_ARGS", 2, "Usage: gdpm store <status|verify>")
		"semver_check":
			if positionals.size() < 3:
				res = ResultScript.fail("ERR_INVALID_ARGS", 2, "Usage: semver_check <left> <right>")
			else:
				var left_sv := SemVerScript.parse(positionals[1])
				var right_sv := SemVerScript.parse(positionals[2])
				if left_sv == null or right_sv == null:
					res = ResultScript.fail("ERR_INVALID_ARGS", 2, "Invalid SemVer literal")
				else:
					res = ResultScript.success({"compare": int(left_sv.compare(right_sv))})
		_:
			res = ResultScript.fail("ERR_INVALID_ARGS", 2, "Unknown or unsupported fallback command: " + cmd)

	if res.ok and not fields_csv.is_empty() and typeof(res.value) == TYPE_DICTIONARY:
		res.value = _project_fields(res.value, fields_csv)

	var dt := Time.get_ticks_msec() - t0
	if json_mode:
		print(JSON.stringify(res.to_envelope(cmd, dt), "", true))
	elif not res.ok:
		printerr("[gdpm ERROR] %s: %s" % [res.error_code, res.message])
	quit(res.exit_code)
