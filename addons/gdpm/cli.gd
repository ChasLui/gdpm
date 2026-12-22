extends SceneTree

const ResultScript := preload("res://addons/gdpm/core/gdpm_result.gd")
const ManifestScript := preload("res://addons/gdpm/core/manifest.gd")
const LockfileScript := preload("res://addons/gdpm/core/lockfile.gd")
const CasStoreScript := preload("res://addons/gdpm/core/cas_store.gd")
const LinkerScript := preload("res://addons/gdpm/core/linker.gd")
const InstallerScript := preload("res://addons/gdpm/core/installer.gd")
const SemVerScript := preload("res://addons/gdpm/core/semver.gd")
const GdxRunnerScript := preload("res://addons/gdpm/core/gdx_runner.gd")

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

func _insert_dotted(target: Dictionary, dotted_path: String, val: Variant) -> void:
	var parts := dotted_path.split(".", false)
	if parts.is_empty():
		return
	var cursor: Dictionary = target
	for i in range(parts.size() - 1):
		var seg: String = parts[i]
		if not cursor.has(seg) or typeof(cursor[seg]) != TYPE_DICTIONARY:
			cursor[seg] = {}
		cursor = cursor[seg]
	cursor[parts[parts.size() - 1]] = val

func _lookup_dotted(source: Dictionary, dotted_path: String) -> Variant:
	var parts := dotted_path.split(".", false)
	var cursor: Variant = source
	for seg in parts:
		if typeof(cursor) != TYPE_DICTIONARY or not cursor.has(seg):
			return null
		cursor = cursor[seg]
	return cursor

func _project_fields(data: Dictionary, fields_csv: String) -> Dictionary:
	var out: Dictionary = {}
	for raw_key in fields_csv.split(",", false):
		var key := raw_key.strip_edges()
		if key.is_empty():
			continue
		var found = _lookup_dotted(data, key)
		if found != null:
			_insert_dotted(out, key, found)
	return out

func _scan_risk_summary(install_root: String) -> Dictionary:
	var tool_scripts: Array[String] = []
	var editor_plugins: Array[String] = []
	var gdextensions: Array[String] = []
	var files: Array[String] = []
	_collect_files_recursive(install_root, files)
	for fp in files:
		var rel := fp.substr(install_root.length()).trim_prefix("/")
		if fp.ends_with(".gdextension"):
			gdextensions.append(rel)
		elif fp.ends_with(".gd"):
			var src := FileAccess.get_file_as_string(fp)
			if src.find("@tool") != -1:
				tool_scripts.append(rel)
			if src.find("extends EditorPlugin") != -1:
				editor_plugins.append(rel)
	return {
		"tool_scripts": tool_scripts,
		"editor_plugins": editor_plugins,
		"gdextensions": gdextensions,
		"executable_paths": [],
		"requires_editor": false,
	}

func _load_registry_pkg_meta(reg_url: String, pkg_id: String) -> RefCounted:
	if not reg_url.begins_with("file://"):
		return ResultScript.fail("ERR_UNSUPPORTED_OPERATION", 4, "Fallback CLI only handles file:// registries synchronously")
	var idx_path := reg_url.substr(7)
	if not FileAccess.file_exists(idx_path):
		return ResultScript.fail("ERR_REGISTRY_NOT_FOUND", 4, "Registry index not found: " + idx_path)
	var idx_doc = JSON.parse_string(FileAccess.get_file_as_string(idx_path))
	if typeof(idx_doc) != TYPE_DICTIONARY:
		return ResultScript.fail("ERR_SCHEMA_INVALID", 4, "Invalid registry JSON")
	var layout := str(idx_doc.get("layout", "inline"))
	if layout == "inline":
		var details: Dictionary = idx_doc.get("package_details", {})
		if details.has(pkg_id):
			return ResultScript.success(details[pkg_id])
		return ResultScript.fail("ERR_REGISTRY_NOT_FOUND", 4, "Package not found: " + pkg_id)
	if layout == "sharded":
		var tmpl := str(idx_doc.get("packages_path_template", "packages/{name}.json"))
		var shard_rel := tmpl.replace("{name}", pkg_id)
		var shard_path := idx_path.get_base_dir().path_join(shard_rel)
		if not FileAccess.file_exists(shard_path):
			return ResultScript.fail("ERR_REGISTRY_NOT_FOUND", 4, "Sharded package metadata not found: " + pkg_id)
		var shard_doc = JSON.parse_string(FileAccess.get_file_as_string(shard_path))
		if typeof(shard_doc) != TYPE_DICTIONARY:
			return ResultScript.fail("ERR_SCHEMA_INVALID", 4, "Invalid sharded package JSON: " + pkg_id)
		return ResultScript.success(shard_doc)
	return ResultScript.fail("ERR_SCHEMA_INVALID", 4, "Unknown registry layout: " + layout)

func _cmd_install(project_root: String, store_override: String, is_ci: bool, offline: bool, dry_run: bool, production: bool) -> RefCounted:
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

	var combined_deps: Dictionary = {}
	var prod_deps: Dictionary = manifest.get("dependencies", {})
	for k in prod_deps.keys():
		combined_deps[k] = {"spec": prod_deps[k], "is_dev": false}
	if not production:
		var dev_deps: Dictionary = manifest.get("dev_dependencies", {})
		for k in dev_deps.keys():
			if not combined_deps.has(k):
				combined_deps[k] = {"spec": dev_deps[k], "is_dev": true}
	var registries: Dictionary = manifest.get("registries", {})
	var overrides: Dictionary = manifest.get("overrides", {})

	if dry_run:
		var ops: Array = []
		for pkg_id in combined_deps.keys():
			var spec: Dictionary = combined_deps[pkg_id]["spec"]
			ops.append({"action": "add", "pkg_id": str(pkg_id), "source": str(spec.get("source", "registry"))})
		var plan_obj := {
			"manifest_hash": mhash,
			"operations": ops,
			"risk_summary": _scan_risk_summary(install_root),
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
			if production and bool(lp.get("dev", false)):
				continue
			if str(lp.get("source", "registry")) == "local":
				var local_rel := str(lp.get("local_path", ""))
				var local_abs := project_root.path_join(local_rel).simplify_path()
				if not DirAccess.dir_exists_absolute(local_abs):
					return ResultScript.fail("ERR_LOCAL_DEP_MISSING", 6, "Local dependency missing: " + local_abs)
				var dst := install_root.path_join(pkg_id)
				LinkerScript.safe_remove_path(dst)
				DirAccess.make_dir_recursive_absolute(install_root)
				if bool(lp.get("link", false)):
					var lr := LinkerScript.create_dir_link(dst, local_abs)
					if not lr.ok:
						return lr
				installed_count += 1
				continue
			var files_meta: Dictionary = lp.get("files", {})
			var restore_res := InstallerScript.install_from_lockfile_cas(project_root, install_root, store_root, pkg_id, files_meta)
			if not restore_res.ok:
				return restore_res
			for h in restore_res.value["cas_hashes"]:
				all_hashes.append(str(h))
			cas_hits += 1
			installed_count += 1
	else:
		for pkg_key in combined_deps.keys():
			var pkg_id := str(pkg_key)
			var entry_info: Dictionary = combined_deps[pkg_key]
			var spec: Dictionary = entry_info["spec"]
			var is_dev: bool = bool(entry_info["is_dev"])
			var source := str(spec.get("source", "registry"))
			if source == "local":
				var local_rel := str(spec.get("path", ""))
				var local_abs := project_root.path_join(local_rel).simplify_path()
				if not DirAccess.dir_exists_absolute(local_abs):
					return ResultScript.fail("ERR_LOCAL_DEP_MISSING", 6, "Local dependency path not found: " + local_abs)
				root_deps[pkg_id] = "local:" + local_rel
				var dst := install_root.path_join(pkg_id)
				LinkerScript.safe_remove_path(dst)
				DirAccess.make_dir_recursive_absolute(install_root)
				if bool(spec.get("link", false)):
					var link_res := LinkerScript.create_dir_link(dst, local_abs)
					if not link_res.ok:
						return link_res
				else:
					var src_files: Array[String] = []
					_collect_files_recursive(local_abs, src_files)
					DirAccess.make_dir_recursive_absolute(dst)
					for sf in src_files:
						var rel_local := sf.substr(local_abs.length()).trim_prefix("/")
						var target_local := dst.path_join(rel_local)
						DirAccess.make_dir_recursive_absolute(target_local.get_base_dir())
						var rf := FileAccess.get_file_as_bytes(sf)
						var wf := FileAccess.open(target_local, FileAccess.WRITE)
						if wf != null:
							wf.store_buffer(rf)
							wf.close()
				var loc_entry: Dictionary = {
					"auto_enable": bool(spec.get("auto_enable", false)),
					"dependencies": {},
					"link": bool(spec.get("link", false)),
					"local_path": local_rel,
					"source": "local",
					"version": "0.0.0-local",
				}
				if is_dev:
					loc_entry["dev"] = true
				new_packages[pkg_id] = loc_entry
				installed_count += 1
				continue

			var reg_alias := str(spec.get("registry", "default"))
			var reg_url := str(registries.get(reg_alias, ""))
			var meta_res := _load_registry_pkg_meta(reg_url, pkg_id)
			if not meta_res.ok:
				return meta_res
			var pkg_meta: Dictionary = meta_res.value
			var ver_range := str(spec.get("version", "*"))
			root_deps[pkg_id] = ver_range
			var effective_range := ver_range
			var is_overridden := false
			if overrides.has(pkg_id) and typeof(overrides[pkg_id]) == TYPE_STRING:
				effective_range = str(overrides[pkg_id])
				is_overridden = true
			var versions: Dictionary = pkg_meta.get("versions", {})
			var best_ver := ""
			var best_sv: RefCounted = null
			var best_meta: Dictionary = {}
			for vstr in versions.keys():
				var vmeta: Dictionary = versions[vstr]
				if bool(vmeta.get("yanked", false)):
					continue
				var sv := SemVerScript.parse(str(vstr))
				if sv == null or not SemVerScript.satisfies(str(vstr), effective_range):
					continue
				if best_sv == null or sv.compare(best_sv) > 0:
					best_sv = sv
					best_ver = str(vstr)
					best_meta = vmeta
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
			var lock_pkg: Dictionary = {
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
				"overridden": is_overridden,
				"requires_editor": bool(best_meta.get("requires_editor", false)),
				"resolved_from": {
					"registry": reg_alias,
					"registry_url": reg_url,
				},
				"source": "registry",
				"version": best_ver,
			}
			if is_dev:
				lock_pkg["dev"] = true
			new_packages[pkg_id] = lock_pkg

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

func _paginate_dict(source_dict: Dictionary, limit: int, cursor: int) -> Dictionary:
	var keys := source_dict.keys()
	keys.sort()
	var total := keys.size()
	var start_idx := mini(maxi(0, cursor), total)
	var end_idx := mini(start_idx + maxi(0, limit), total)
	var paged: Dictionary = {}
	for i in range(start_idx, end_idx):
		var k = keys[i]
		paged[k] = source_dict[k]
	var truncated: bool = end_idx < total
	return {
		"items": paged,
		"total_count": int(total),
		"truncated": truncated,
		"next_cursor": int(end_idx) if truncated else null,
	}

func _run_async() -> void:
	var t0 := Time.get_ticks_msec()
	var args := OS.get_cmdline_user_args()
	var json_mode := false
	var offline := false
	var dry_run := false
	var force := false
	var production := false
	var is_dev := false
	var use_link := false
	var remove_flag := false
	var strict := false
	var has_pagination := false
	var limit_val: int = 50
	var cursor_val: int = 0
	var max_age_days: int = 14
	var project_root := ProjectSettings.globalize_path("res://")
	var store_override := ""
	var fields_csv := ""
	var local_path := ""
	var out_dir := ""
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
		elif arg == "--production":
			production = true
		elif arg == "--dev":
			is_dev = true
		elif arg == "--link":
			use_link = true
		elif arg == "--remove":
			remove_flag = true
		elif arg == "--strict":
			strict = true
		elif arg == "--project" and idx + 1 < args.size():
			idx += 1
			project_root = args[idx]
		elif arg == "--store-dir" and idx + 1 < args.size():
			idx += 1
			store_override = args[idx]
		elif arg == "--fields" and idx + 1 < args.size():
			idx += 1
			fields_csv = args[idx]
		elif arg == "--local" and idx + 1 < args.size():
			idx += 1
			local_path = args[idx]
		elif arg == "--out" and idx + 1 < args.size():
			idx += 1
			out_dir = args[idx]
		elif arg == "--limit" and idx + 1 < args.size():
			idx += 1
			limit_val = int(args[idx])
			has_pagination = true
		elif arg == "--cursor" and idx + 1 < args.size():
			idx += 1
			cursor_val = int(args[idx])
			has_pagination = true
		elif arg == "--max-age" and idx + 1 < args.size():
			idx += 1
			max_age_days = int(args[idx])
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
			if target.get_file() == "godot-lock.json":
				if not FileAccess.file_exists(target):
					res = ResultScript.fail("ERR_MANIFEST_INVALID", 2, "Cannot read file: " + target)
				else:
					var parsed = JSON.parse_string(FileAccess.get_file_as_string(target))
					if typeof(parsed) != TYPE_DICTIONARY:
						res = ResultScript.fail("ERR_MANIFEST_INVALID", 2, "Invalid lockfile JSON")
					else:
						var lval := ManifestScript.validate_lockfile(parsed)
						res = ResultScript.success({"file": target, "schema": "lock", "valid": true}) if lval.ok else lval
			else:
				var vres := ManifestScript.load_from_file(target)
				res = ResultScript.success({"file": target, "schema": "godot", "valid": true}) if vres.ok else vres
		"list", "inspect":
			var mres := ManifestScript.load_from_file(project_root.path_join("godot.json"))
			if not mres.ok:
				res = mres
			else:
				var mhash := ManifestScript.compute_manifest_hash(mres.value)
				var lock_res := LockfileScript.load_from_file(project_root.path_join("godot-lock.json"))
				var synced: bool = bool(lock_res.ok) and str(lock_res.value.get("manifest_hash", "")) == mhash
				var pkgs: Dictionary = lock_res.value.get("packages", {}) if lock_res.ok else {}
				var payload: Dictionary = {
					"name": mres.value.get("name"),
					"version": mres.value.get("version"),
					"manifest_hash": mhash,
					"lockfile_synced": synced,
				}
				if has_pagination:
					var page := _paginate_dict(pkgs, limit_val, cursor_val)
					payload["packages"] = page["items"]
					payload["total_count"] = page["total_count"]
					payload["truncated"] = page["truncated"]
					payload["next_cursor"] = page["next_cursor"]
				else:
					payload["packages"] = pkgs
				res = ResultScript.success(payload)
		"plan":
			res = _cmd_install(project_root, store_override, false, offline, true, production)
		"install", "i":
			res = _cmd_install(project_root, store_override, false, offline, dry_run, production)
		"ci-install", "ci":
			res = _cmd_install(project_root, store_override, true, offline, dry_run, production)
		"add":
			if positionals.size() < 2:
				res = ResultScript.fail("ERR_INVALID_ARGS", 2, "Usage: add <pkg>[@range] [--dev] [--local <path>]")
			else:
				var spec_raw: String = positionals[1]
				var pkg_id := spec_raw
				var ver_range := "^1.0.0"
				var at_pos := spec_raw.find("@")
				if at_pos != -1:
					pkg_id = spec_raw.substr(0, at_pos)
					ver_range = spec_raw.substr(at_pos + 1)
				if not ManifestScript.is_valid_pkg_id(pkg_id):
					res = ResultScript.fail("ERR_INVALID_ARGS", 2, "Invalid package id: " + pkg_id)
				else:
					var mpath := project_root.path_join("godot.json")
					var mres := ManifestScript.load_from_file(mpath)
					if not mres.ok:
						res = mres
					else:
						var target_field := "dev_dependencies" if is_dev else "dependencies"
						if dry_run:
							res = ResultScript.success({
								"dry_run": true,
								"action": "add",
								"package": pkg_id,
								"version_range": ver_range,
								"target_field": target_field,
								"source": "registry" if local_path.is_empty() else "local",
							})
						else:
							var old_raw := FileAccess.get_file_as_string(mpath)
							var manifest: Dictionary = mres.value
							if not manifest.has(target_field) or typeof(manifest[target_field]) != TYPE_DICTIONARY:
								manifest[target_field] = {}
							if not local_path.is_empty():
								manifest[target_field][pkg_id] = {"source": "local", "path": local_path, "link": use_link, "auto_enable": false}
							else:
								manifest[target_field][pkg_id] = {"source": "registry", "version": ver_range, "auto_enable": false}
							var wf := FileAccess.open(mpath, FileAccess.WRITE)
							if wf == null:
								res = ResultScript.fail("ERR_FS_IO_FAILED", 6, "Cannot write godot.json")
							else:
								wf.store_string(JSON.stringify(manifest, "  ", true) + "\n")
								wf.close()
								res = _cmd_install(project_root, store_override, false, offline, false, production)
								if not res.ok:
									var rb := FileAccess.open(mpath, FileAccess.WRITE)
									if rb != null:
										rb.store_string(old_raw)
										rb.close()
		"override":
			if positionals.size() < 2 or (not remove_flag and positionals.size() < 3):
				res = ResultScript.fail("ERR_INVALID_ARGS", 2, "Usage: override <pkg> <version> [--remove]")
			else:
				var ov_pkg: String = positionals[1]
				var ov_ver: String = positionals[2] if positionals.size() >= 3 else ""
				var mpath := project_root.path_join("godot.json")
				var mres := ManifestScript.load_from_file(mpath)
				if not mres.ok:
					res = mres
				elif not ManifestScript.is_valid_pkg_id(ov_pkg):
					res = ResultScript.fail("ERR_INVALID_ARGS", 2, "Invalid package id: " + ov_pkg)
				else:
					var manifest: Dictionary = mres.value
					if not manifest.has("overrides") or typeof(manifest["overrides"]) != TYPE_DICTIONARY:
						manifest["overrides"] = {}
					if remove_flag:
						manifest["overrides"].erase(ov_pkg)
					else:
						manifest["overrides"][ov_pkg] = ov_ver
					var wf := FileAccess.open(mpath, FileAccess.WRITE)
					if wf == null:
						res = ResultScript.fail("ERR_FS_IO_FAILED", 6, "Cannot write godot.json")
					else:
						wf.store_string(JSON.stringify(manifest, "  ", true) + "\n")
						wf.close()
						var out_ov: Dictionary = {"package": ov_pkg, "removed": remove_flag}
						if not remove_flag:
							out_ov["version"] = ov_ver
						res = ResultScript.success(out_ov)
		"eject":
			if positionals.size() < 2:
				res = ResultScript.fail("ERR_INVALID_ARGS", 2, "Usage: eject <pkg>")
			else:
				var ej_pkg: String = positionals[1]
				var mres := ManifestScript.load_from_file(project_root.path_join("godot.json"))
				var manifest: Dictionary = mres.value if mres.ok else {}
				var pkg_dir := _resolve_install_root(project_root, manifest).path_join(ej_pkg)
				if not DirAccess.dir_exists_absolute(pkg_dir):
					res = ResultScript.fail("ERR_FS_IO_FAILED", 6, "Package not installed: " + ej_pkg)
				elif dry_run:
					res = ResultScript.success({"dry_run": true, "action": "eject", "package": ej_pkg, "path": pkg_dir})
				else:
					var ej_file := project_root.path_join(".godot_pm/ejected.json")
					CasStoreScript.ensure_gdignore(project_root.path_join(".godot_pm"))
					var ej_doc: Dictionary = {}
					if FileAccess.file_exists(ej_file):
						var parsed_ej = JSON.parse_string(FileAccess.get_file_as_string(ej_file))
						if typeof(parsed_ej) == TYPE_DICTIONARY:
							ej_doc = parsed_ej
					ej_doc[ej_pkg] = Time.get_datetime_string_from_system(true) + "Z"
					var ef := FileAccess.open(ej_file, FileAccess.WRITE)
					if ef == null:
						res = ResultScript.fail("ERR_FS_IO_FAILED", 6, "Cannot write ejected.json")
					else:
						ef.store_string(JSON.stringify(ej_doc, "  ", true) + "\n")
						ef.close()
						res = ResultScript.success({"ejected": ej_pkg, "path": pkg_dir})
		"search":
			var query := (positionals[1] if positionals.size() > 1 else "").to_lower()
			var mres := ManifestScript.load_from_file(project_root.path_join("godot.json"))
			if not mres.ok:
				res = mres
			else:
				var reg_url := str(mres.value.get("registries", {}).get("default", ""))
				if not reg_url.begins_with("file://"):
					res = ResultScript.fail("ERR_UNSUPPORTED_OPERATION", 4, "Fallback search only handles file:// registries")
				else:
					var idx_path := reg_url.substr(7)
					if not FileAccess.file_exists(idx_path):
						res = ResultScript.fail("ERR_REGISTRY_NOT_FOUND", 4, "Registry index not found")
					else:
						var idx_doc = JSON.parse_string(FileAccess.get_file_as_string(idx_path))
						var pkgs_idx: Dictionary = idx_doc.get("packages", {}) if typeof(idx_doc) == TYPE_DICTIONARY else {}
						var matches: Array = []
						var sorted_names := pkgs_idx.keys()
						sorted_names.sort()
						for pname in sorted_names:
							var pinfo: Dictionary = pkgs_idx[pname]
							var hay := (str(pname) + " " + str(pinfo.get("description", ""))).to_lower()
							if query.is_empty() or hay.find(query) != -1:
								matches.append({"name": str(pname), "latest": str(pinfo.get("latest", "")), "description": str(pinfo.get("description", ""))})
						var total := matches.size()
						var start_idx := mini(maxi(0, cursor_val), total)
						var end_idx := mini(start_idx + maxi(0, limit_val), total)
						var slice: Array = []
						for i in range(start_idx, end_idx):
							slice.append(matches[i])
						var truncated: bool = end_idx < total
						res = ResultScript.success({
							"query": query,
							"results": slice,
							"total_count": int(total),
							"truncated": truncated,
							"next_cursor": int(end_idx) if truncated else null,
						})
		"pack":
			var mres := ManifestScript.load_from_file(project_root.path_join("godot.json"))
			if not mres.ok:
				res = mres
			else:
				var manifest: Dictionary = mres.value
				var pkg_name := str(manifest.get("name", "pkg"))
				var pkg_ver := str(manifest.get("version", "0.1.0"))
				var dest_dir := out_dir if not out_dir.is_empty() else project_root.path_join("dist")
				var all_files: Array[String] = []
				_collect_files_recursive(project_root, all_files)
				var warns: Array[String] = []
				var files_meta: Dictionary = {}
				var entries_to_pack: Array = []
				var strict_failed := false
				for fp in all_files:
					var rel := fp.substr(project_root.length()).trim_prefix("/")
					if rel.begins_with(".git/") or rel.begins_with(".godot/") or rel.begins_with(".godot_pm/") or rel.begins_with("dist/"):
						continue
					if rel.ends_with(".gd") and not FileAccess.file_exists(fp + ".uid"):
						warns.append("Missing .uid companion for " + rel)
						if strict:
							res = ResultScript.fail("ERR_MANIFEST_INVALID", 2, "Strict pack failed: missing .uid for " + rel)
							strict_failed = true
							break
					var raw_bytes := FileAccess.get_file_as_bytes(fp)
					files_meta[rel] = {
						"sha256": CasStoreScript.sha256_bytes(raw_bytes),
						"size": int(raw_bytes.size()),
						"executable": false,
					}
					entries_to_pack.append({"arc": "%s-%s/%s" % [pkg_name, pkg_ver, rel], "bytes": raw_bytes})
				if not strict_failed:
					var zip_out := dest_dir.path_join("%s-%s.zip" % [pkg_name, pkg_ver])
					var arch_sha := ""
					if not dry_run:
						DirAccess.make_dir_recursive_absolute(dest_dir)
						var packer := ZIPPacker.new()
						if packer.open(zip_out) != OK:
							res = ResultScript.fail("ERR_FS_IO_FAILED", 6, "Failed creating ZIP archive: " + zip_out)
							strict_failed = true
						else:
							for entry in entries_to_pack:
								packer.start_file(entry["arc"])
								packer.write_file(entry["bytes"])
								packer.close_file()
							packer.close()
							arch_sha = CasStoreScript.sha256_bytes(FileAccess.get_file_as_bytes(zip_out))
					if not strict_failed:
						var pack_data: Dictionary = {
							"archive": zip_out,
							"archive_sha256": arch_sha,
							"file_count": int(entries_to_pack.size()),
							"files": files_meta,
						}
						if dry_run:
							pack_data["dry_run"] = true
						res = ResultScript.success(pack_data, warns)
		"export-prepare":
			var mres := ManifestScript.load_from_file(project_root.path_join("godot.json"))
			var install_root := _resolve_install_root(project_root, mres.value if mres.ok else {})
			var symlinks: Array[String] = []
			var case_conflicts: Array[String] = []
			var seen_lower: Dictionary = {}
			var parent := DirAccess.open(install_root)
			if parent != null:
				parent.list_dir_begin()
				var entry_name := parent.get_next()
				while not entry_name.is_empty():
					if entry_name != "." and entry_name != "..":
						var low := entry_name.to_lower()
						if seen_lower.has(low):
							case_conflicts.append(entry_name)
						seen_lower[low] = true
						if parent.is_link(entry_name):
							symlinks.append(install_root.path_join(entry_name))
					entry_name = parent.get_next()
				parent.list_dir_end()
			res = ResultScript.success({
				"symlinks": symlinks,
				"case_conflicts": case_conflicts,
				"missing_gdextension_libs": [],
				"dereferenced": false,
			})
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
					if manifest.has("dev_dependencies") and typeof(manifest["dev_dependencies"]) == TYPE_DICTIONARY:
						manifest["dev_dependencies"].erase(pkg_id)
					var target_dir := _resolve_install_root(project_root, manifest).path_join(pkg_id)
					if dry_run:
						res = ResultScript.success({"dry_run": true, "action": "remove", "package": pkg_id, "installed": DirAccess.dir_exists_absolute(target_dir)})
					else:
						var rm_res := LinkerScript.safe_remove_path(target_dir)
						if not rm_res.ok:
							res = rm_res
						else:
							var f := FileAccess.open(project_root.path_join("godot.json"), FileAccess.WRITE)
							if f != null:
								f.store_string(JSON.stringify(manifest, "  ", true) + "\n")
								f.close()
							var lock_path := project_root.path_join("godot-lock.json")
							var lock_res := LockfileScript.load_from_file(lock_path)
							if lock_res.ok:
								var lock_doc: Dictionary = lock_res.value
								lock_doc["manifest_hash"] = ManifestScript.compute_manifest_hash(manifest)
								if lock_doc.has("root_dependencies") and typeof(lock_doc["root_dependencies"]) == TYPE_DICTIONARY:
									lock_doc["root_dependencies"].erase(pkg_id)
								if lock_doc.has("packages") and typeof(lock_doc["packages"]) == TYPE_DICTIONARY:
									lock_doc["packages"].erase(pkg_id)
								LockfileScript.save_to_file(lock_path, lock_doc)
							res = ResultScript.success({"removed": pkg_id})
		"exec", "dlx":
			if positionals.size() < 2:
				res = ResultScript.fail("ERR_INVALID_ARGS", 2, "Usage: exec <tool>")
			else:
				var tool_name: String = positionals[1]
				var local_bin := GdxRunnerScript.find_tier1_local_bin(project_root, tool_name)
				if not local_bin.is_empty():
					res = ResultScript.success({
						"tool": tool_name,
						"mode": cmd,
						"tier": "tier1_local",
						"entry_script": local_bin,
						"approved": true,
					})
				else:
					res = ResultScript.fail("ERR_USER_REJECTED", 5, "Remote gdx execution requires native CLI or interactive confirmation")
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
			elif sub == "prune":
				var live_hashes: Dictionary = {}
				var proj_dir := store_root.path_join("projects")
				var pdir := DirAccess.open(proj_dir)
				if pdir != null:
					pdir.list_dir_begin()
					var pfile := pdir.get_next()
					while not pfile.is_empty():
						if pfile.ends_with(".json"):
							var pdoc = JSON.parse_string(FileAccess.get_file_as_string(proj_dir.path_join(pfile)))
							if typeof(pdoc) == TYPE_DICTIONARY and FileAccess.file_exists(str(pdoc.get("lockfile", ""))):
								for h in pdoc.get("referenced_hashes", []):
									live_hashes[str(h)] = true
						pfile = pdir.get_next()
					pdir.list_dir_end()
				var files: Array[String] = []
				_collect_files_recursive(store_root.path_join("files"), files)
				var now_unix := int(Time.get_unix_time_from_system())
				var min_age := 600 if force else maxi(600, max_age_days * 86400)
				var pruned: int = 0
				var retained: int = 0
				for fp in files:
					var sha := fp.get_base_dir().get_file() + fp.get_file()
					if live_hashes.has(sha):
						continue
					var age := now_unix - int(FileAccess.get_modified_time(fp))
					if age < min_age:
						retained += 1
						continue
					if not dry_run:
						DirAccess.remove_absolute(fp)
					pruned += 1
				res = ResultScript.success({
					"pruned": int(pruned),
					"retained_active_window": int(retained),
					"dry_run": dry_run,
				})
			else:
				res = ResultScript.fail("ERR_INVALID_ARGS", 2, "Usage: gdpm store <status|verify|prune>")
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
