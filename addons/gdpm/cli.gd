extends SceneTree

const ResultScript := preload("res://addons/gdpm/core/gdpm_result.gd")
const ManifestScript := preload("res://addons/gdpm/core/manifest.gd")
const LockfileScript := preload("res://addons/gdpm/core/lockfile.gd")
const CasStoreScript := preload("res://addons/gdpm/core/cas_store.gd")
const LinkerScript := preload("res://addons/gdpm/core/linker.gd")
const InstallerScript := preload("res://addons/gdpm/core/installer.gd")
const SemVerScript := preload("res://addons/gdpm/core/semver.gd")
const GdxRunnerScript := preload("res://addons/gdpm/core/gdx_runner.gd")
const ResolverScript := preload("res://addons/gdpm/core/resolver.gd")
const RegistryAdapterScript := preload("res://addons/gdpm/registries/registry_adapter.gd")
const EditorBridgeScript := preload("res://addons/gdpm/core/editor_bridge.gd")
const DEFAULT_COMMUNITY_REGISTRY_URL := "https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json"

func _initialize() -> void:
	call_deferred("_run_async")

func _default_registry_url() -> String:
	var env_reg := OS.get_environment("GDPM_DEFAULT_REGISTRY").strip_edges()
	if not env_reg.is_empty():
		return env_reg
	return DEFAULT_COMMUNITY_REGISTRY_URL

func _resolve_store_dir(manifest: Dictionary, override_dir: String) -> String:
	if not override_dir.is_empty():
		return override_dir
	var env_store := OS.get_environment("GDPM_STORE_DIR")
	if not env_store.is_empty():
		return env_store
	var manifest_store := str(manifest.get("store_dir", ""))
	if not manifest_store.is_empty():
		return manifest_store
	return CasStoreScript.default_store_dir()

func _resolve_install_root(project_root: String, manifest: Dictionary) -> String:
	var ir := str(manifest.get("install_root", "res://addons"))
	if ir.begins_with("res://"):
		ir = ir.substr(6)
	return project_root.path_join(ir)

func _write_json_atomic(abs_path: String, doc: Variant) -> RefCounted:
	DirAccess.make_dir_recursive_absolute(abs_path.get_base_dir())
	var tmp := "%s.tmp.%d.%d" % [abs_path, OS.get_process_id(), Time.get_ticks_usec()]
	var f := FileAccess.open(tmp, FileAccess.WRITE)
	if f == null:
		return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Cannot write temp file: " + abs_path)
	f.store_string(JSON.stringify(doc, "  ", true) + "\n")
	var write_err := f.get_error()
	f.close()
	if write_err != OK:
		DirAccess.remove_absolute(tmp)
		return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Failed writing temp file: " + abs_path)
	if DirAccess.rename_absolute(tmp, abs_path) != OK:
		DirAccess.remove_absolute(tmp)
		return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Atomic rename failed: " + abs_path)
	return ResultScript.success(abs_path)

func _parse_nonneg_int(raw: String) -> int:
	if raw.is_empty():
		return -1
	for i in range(raw.length()):
		var c := raw.unicode_at(i)
		if c < 48 or c > 57:
			return -1
	return int(raw)

func _host_godot_version(opts: Dictionary = {}) -> String:
	var override_ver := str(opts.get("host_godot_version", "")).strip_edges()
	if not override_ver.is_empty():
		return override_ver
	var info := Engine.get_version_info()
	return "%d.%d.%d" % [int(info.get("major", 4)), int(info.get("minor", 7)), int(info.get("patch", 0))]

func _host_engine_flavor(_manifest: Dictionary, opts: Dictionary = {}) -> String:
	var override_flavor := str(opts.get("host_engine_flavor", "")).strip_edges()
	if not override_flavor.is_empty():
		return override_flavor
	return "mono" if OS.has_feature("dotnet") else "standard"

func _collect_files_recursive(dir_path: String, out_files: Array[String]) -> void:
	var d := DirAccess.open(dir_path)
	if d == null:
		return
	d.include_hidden = true
	d.list_dir_begin()
	var name := d.get_next()
	while not name.is_empty():
		if name != "." and name != "..":
			var child := dir_path.path_join(name)
			if d.is_link(name):
				name = d.get_next()
				continue
			if d.current_is_dir():
				_collect_files_recursive(child, out_files)
			else:
				out_files.append(child)
		name = d.get_next()
	d.list_dir_end()

func _copy_dir_recursive(src_dir: String, dst_dir: String) -> RefCounted:
	var files: Array[String] = []
	_collect_files_recursive(src_dir, files)
	DirAccess.make_dir_recursive_absolute(dst_dir)
	for sf in files:
		var rel := sf.substr(src_dir.length()).trim_prefix("/")
		var target := dst_dir.path_join(rel)
		DirAccess.make_dir_recursive_absolute(target.get_base_dir())
		var rf := FileAccess.get_file_as_bytes(sf)
		var wf := FileAccess.open(target, FileAccess.WRITE)
		if wf == null:
			return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Cannot write copied file: " + target)
		if not rf.is_empty():
			wf.store_buffer(rf)
		var err := wf.get_error()
		wf.close()
		if err != OK:
			return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Failed copying file: " + target)
	return ResultScript.success(dst_dir)

func _load_ejected_set(project_root: String) -> Dictionary:
	var ej_file := project_root.path_join(".godot_pm/ejected.json")
	if not FileAccess.file_exists(ej_file):
		return {}
	var parsed = JSON.parse_string(FileAccess.get_file_as_string(ej_file))
	if typeof(parsed) != TYPE_DICTIONARY:
		return {}
	return parsed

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

func _file_url_to_path(url: String) -> String:
	var p := url.substr(7)
	if OS.get_name() == "Windows" and p.length() >= 3 and p[0] == "/" and p[2] == ":":
		p = p.substr(1)
	return p

func _load_registry_pkg_meta(reg_url: String, pkg_id: String) -> RefCounted:
	if not reg_url.begins_with("file://"):
		return ResultScript.fail("ERR_UNSUPPORTED_OPERATION", 4, "Fallback CLI only handles file:// registries synchronously")
	var idx_path := _file_url_to_path(reg_url)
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
		if not ManifestScript.is_safe_rel_path(shard_rel):
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Unsafe registry shard path")
		var shard_path := idx_path.get_base_dir().path_join(shard_rel)
		if not FileAccess.file_exists(shard_path):
			return ResultScript.fail("ERR_REGISTRY_NOT_FOUND", 4, "Sharded package metadata not found: " + pkg_id)
		var shard_doc = JSON.parse_string(FileAccess.get_file_as_string(shard_path))
		if typeof(shard_doc) != TYPE_DICTIONARY:
			return ResultScript.fail("ERR_SCHEMA_INVALID", 4, "Invalid sharded package JSON: " + pkg_id)
		return ResultScript.success(shard_doc)
	return ResultScript.fail("ERR_SCHEMA_INVALID", 4, "Unknown registry layout: " + layout)

func _install_local_pkg(project_root: String, install_root: String, pkg_id: String, local_rel: String, use_link: bool) -> RefCounted:
	var local_abs := project_root.path_join(local_rel).simplify_path()
	if not DirAccess.dir_exists_absolute(local_abs):
		return ResultScript.fail("ERR_LOCAL_DEP_MISSING", 6, "Local dependency path not found: " + local_abs)
	var dst := install_root.path_join(pkg_id)
	DirAccess.make_dir_recursive_absolute(install_root)
	if use_link:
		var rm_res := LinkerScript.safe_remove_path(dst)
		if not rm_res.ok:
			return rm_res
		return LinkerScript.create_dir_link(dst, local_abs)
	var staging := project_root.path_join(".godot_pm/staging").path_join("%s_local_%d_%d" % [pkg_id, OS.get_process_id(), Time.get_ticks_usec()])
	LinkerScript.safe_remove_path(staging)
	var cp_res := _copy_dir_recursive(local_abs, staging)
	if not cp_res.ok:
		LinkerScript.safe_remove_path(staging)
		return cp_res
	return InstallerScript.atomic_swap_package(project_root, install_root, pkg_id, staging)

func _cmd_install(project_root: String, store_override: String, is_ci: bool, offline: bool, dry_run: bool, production: bool, host_opts: Dictionary = {}) -> RefCounted:
	var mres := ManifestScript.load_from_file(project_root.path_join("godot.json"))
	if not mres.ok:
		return mres
	var manifest: Dictionary = mres.value
	var mhash := ManifestScript.compute_manifest_hash(manifest)
	var store_root := _resolve_store_dir(manifest, store_override)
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
	var ejected := _load_ejected_set(project_root)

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
	var warnings: Array[String] = []
	var installed_count: int = 0
	var cas_hits: int = 0
	var downloaded_count: int = 0
	var host_ver := _host_godot_version(host_opts)
	var host_flavor := _host_engine_flavor(manifest, host_opts)
	var locked_pkgs_map: Dictionary = lock_res.value.get("packages", {}) if lock_res.ok else {}

	if offline:
		if not lock_res.ok:
			return ResultScript.fail("ERR_NETWORK_TIMEOUT", 4, "Offline mode requires an existing valid godot-lock.json")
		for pkg_key in locked_pkgs_map.keys():
			var pkg_id := str(pkg_key)
			if not ManifestScript.is_valid_pkg_id(pkg_id):
				return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Invalid package id in lockfile: " + pkg_id)
			if ejected.has(pkg_id):
				warnings.append("Skipped ejected package: " + pkg_id)
				continue
			var lp: Dictionary = locked_pkgs_map[pkg_key]
			if production and bool(lp.get("dev", false)):
				continue
			if str(lp.get("source", "registry")) == "local":
				var loc_res := _install_local_pkg(project_root, install_root, pkg_id, str(lp.get("local_path", "")), bool(lp.get("link", false)))
				if not loc_res.ok:
					return loc_res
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
			if ejected.has(pkg_id):
				warnings.append("Skipped ejected package: " + pkg_id)
				if locked_pkgs_map.has(pkg_id):
					new_packages[pkg_id] = locked_pkgs_map[pkg_id]
				root_deps[pkg_id] = ("local:" + str(spec.get("path", ""))) if source == "local" else str(spec.get("version", "*"))
				continue
			if source == "local":
				var local_rel := str(spec.get("path", ""))
				root_deps[pkg_id] = "local:" + local_rel
				var loc_res := _install_local_pkg(project_root, install_root, pkg_id, local_rel, bool(spec.get("link", false)))
				if not loc_res.ok:
					return loc_res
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
			var locked_ver := ""
			if is_ci and locked_pkgs_map.has(pkg_id) and typeof(locked_pkgs_map[pkg_id]) == TYPE_DICTIONARY:
				locked_ver = str(locked_pkgs_map[pkg_id].get("version", ""))
			var versions: Dictionary = pkg_meta.get("versions", {})
			var constraints: Array[String] = [locked_ver if (is_ci and not locked_ver.is_empty()) else effective_range]
			var sel_res := ResolverScript.select_best_version(versions, constraints, host_ver, host_flavor, locked_ver)
			if not sel_res.ok:
				return sel_res
			var best_ver: String = str(sel_res.value["version"])
			var best_meta: Dictionary = sel_res.value["meta"]
			var dl_url := str(best_meta.get("download_url", ""))
			var _safe_headers := RegistryAdapterScript.strip_cross_host_auth(PackedStringArray(), reg_url, dl_url)
			if not dl_url.begins_with("file://"):
				return ResultScript.fail("ERR_UNSUPPORTED_OPERATION", 4, "Fallback CLI only handles file:// registries synchronously")
			var zip_path := _file_url_to_path(dl_url)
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

	if not is_ci and not offline:
		var lock_dict := {
			"gdpm_version": "0.2.0",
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
	}, warnings)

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

func _cmd_init(opts: Dictionary) -> RefCounted:
	var project_root: String = opts["project_root"]
	var manifest_path := project_root.path_join("godot.json")
	if not opts["force"] and FileAccess.file_exists(manifest_path):
		return ResultScript.fail("ERR_USER_REJECTED", 5, "godot.json already exists; pass --force to overwrite")
	CasStoreScript.ensure_gdignore(project_root.path_join(".godot_pm"))
	var registries: Dictionary = {}
	if not bool(opts["no_default_registry"]):
		registries["default"] = _default_registry_url()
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
		"registries": registries,
		"dependencies": {},
		"dev_dependencies": {},
		"overrides": {},
	}
	var wres := _write_json_atomic(manifest_path, init_doc)
	return ResultScript.success({"manifest": manifest_path}) if wres.ok else wres

func _cmd_validate(opts: Dictionary) -> RefCounted:
	var pos: Array = opts["positionals"]
	var target: String = str(pos[1]) if pos.size() > 1 else str(opts["project_root"]).path_join("godot.json")
	if target.get_file() == "godot-lock.json":
		if not FileAccess.file_exists(target):
			return ResultScript.fail("ERR_MANIFEST_INVALID", 2, "Cannot read file: " + target)
		var parsed = JSON.parse_string(FileAccess.get_file_as_string(target))
		if typeof(parsed) != TYPE_DICTIONARY:
			return ResultScript.fail("ERR_MANIFEST_INVALID", 2, "Invalid lockfile JSON")
		var lval := ManifestScript.validate_lockfile(parsed)
		return ResultScript.success({"file": target, "schema": "lock", "valid": true}) if lval.ok else lval
	var vres := ManifestScript.load_from_file(target)
	return ResultScript.success({"file": target, "schema": "godot", "valid": true}) if vres.ok else vres

func _cmd_list(opts: Dictionary) -> RefCounted:
	var project_root: String = opts["project_root"]
	var mres := ManifestScript.load_from_file(project_root.path_join("godot.json"))
	if not mres.ok:
		return mres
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
	if opts["has_pagination"]:
		var page := _paginate_dict(pkgs, opts["limit"], opts["cursor"])
		payload["packages"] = page["items"]
		payload["total_count"] = page["total_count"]
		payload["truncated"] = page["truncated"]
		payload["next_cursor"] = page["next_cursor"]
	else:
		payload["packages"] = pkgs
	return ResultScript.success(payload)

func _cmd_add(opts: Dictionary) -> RefCounted:
	var pos: Array = opts["positionals"]
	if pos.size() < 2:
		return ResultScript.fail("ERR_INVALID_ARGS", 2, "Usage: add <pkg>[@range] [--dev] [--local <path>]")
	var spec_raw := str(pos[1])
	var local_path: String = opts["local_path"]
	if local_path.is_empty() and spec_raw.begins_with("registry:"):
		spec_raw = spec_raw.substr(9)
	var pkg_id := spec_raw
	var ver_range := "^1.0.0"
	var version_omitted := true
	var at_pos := spec_raw.find("@")
	if at_pos != -1:
		pkg_id = spec_raw.substr(0, at_pos)
		ver_range = spec_raw.substr(at_pos + 1)
		version_omitted = false
	if not ManifestScript.is_valid_pkg_id(pkg_id):
		return ResultScript.fail("ERR_INVALID_ARGS", 2, "Invalid package id: " + pkg_id)
	var project_root: String = opts["project_root"]
	var mpath := project_root.path_join("godot.json")
	var mres := ManifestScript.load_from_file(mpath)
	if not mres.ok:
		return mres
	var manifest: Dictionary = mres.value
	if local_path.is_empty():
		if version_omitted:
			var reg_url := str(manifest.get("registries", {}).get("default", ""))
			if reg_url.is_empty():
				return ResultScript.fail("ERR_MANIFEST_INVALID", 2, "Unknown registry alias: default")
			var meta_res := _load_registry_pkg_meta(reg_url, pkg_id)
			if not meta_res.ok:
				return meta_res
			var pkg_meta: Dictionary = meta_res.value
			var versions_dict: Dictionary = pkg_meta.get("versions", {}) if typeof(pkg_meta.get("versions", {})) == TYPE_DICTIONARY else {}
			var any_constraints: Array[String] = ["*"]
			var sel_res := ResolverScript.select_best_version(
				versions_dict,
				any_constraints,
				_host_godot_version(opts),
				_host_engine_flavor(manifest, opts),
				""
			)
			if not sel_res.ok:
				return sel_res
			var best_ver := str(sel_res.value["version"])
			ver_range = best_ver if bool(opts["exact"]) else ("^" + best_ver)
		elif bool(opts["exact"]) and (ver_range.begins_with("^") or ver_range.begins_with("~")):
			ver_range = ver_range.substr(1)
	var target_field := "dev_dependencies" if opts["is_dev"] else "dependencies"
	if opts["dry_run"]:
		return ResultScript.success({
			"dry_run": true,
			"action": "add",
			"package": pkg_id,
			"version_range": ver_range,
			"target_field": target_field,
			"source": "registry" if local_path.is_empty() else "local",
		})
	var old_raw := FileAccess.get_file_as_string(mpath)
	if not manifest.has(target_field) or typeof(manifest[target_field]) != TYPE_DICTIONARY:
		manifest[target_field] = {}
	if not local_path.is_empty():
		manifest[target_field][pkg_id] = {"source": "local", "path": local_path, "link": opts["use_link"], "auto_enable": false}
	else:
		manifest[target_field][pkg_id] = {"source": "registry", "version": ver_range, "auto_enable": false}
	var wres := _write_json_atomic(mpath, manifest)
	if not wres.ok:
		return wres
	var ires := _cmd_install(project_root, opts["store_override"], false, opts["offline"], false, opts["production"], opts)
	if not ires.ok:
		var rb := FileAccess.open(mpath, FileAccess.WRITE)
		if rb != null:
			rb.store_string(old_raw)
			rb.close()
	return ires

func _cmd_override(opts: Dictionary) -> RefCounted:
	var pos: Array = opts["positionals"]
	var remove_flag: bool = opts["remove_flag"]
	if pos.size() < 2 or (not remove_flag and pos.size() < 3):
		return ResultScript.fail("ERR_INVALID_ARGS", 2, "Usage: override <pkg> <version> [--remove]")
	var ov_pkg := str(pos[1])
	var ov_ver := str(pos[2]) if pos.size() >= 3 else ""
	var mpath := str(opts["project_root"]).path_join("godot.json")
	var mres := ManifestScript.load_from_file(mpath)
	if not mres.ok:
		return mres
	if not ManifestScript.is_valid_pkg_id(ov_pkg):
		return ResultScript.fail("ERR_INVALID_ARGS", 2, "Invalid package id: " + ov_pkg)
	var manifest: Dictionary = mres.value
	if not manifest.has("overrides") or typeof(manifest["overrides"]) != TYPE_DICTIONARY:
		manifest["overrides"] = {}
	if remove_flag:
		manifest["overrides"].erase(ov_pkg)
	else:
		manifest["overrides"][ov_pkg] = ov_ver
	var wres := _write_json_atomic(mpath, manifest)
	if not wres.ok:
		return wres
	var out_ov: Dictionary = {"package": ov_pkg, "removed": remove_flag}
	if not remove_flag:
		out_ov["version"] = ov_ver
	return ResultScript.success(out_ov)

func _cmd_eject(opts: Dictionary) -> RefCounted:
	var pos: Array = opts["positionals"]
	if pos.size() < 2:
		return ResultScript.fail("ERR_INVALID_ARGS", 2, "Usage: eject <pkg>")
	var ej_pkg := str(pos[1])
	if not ManifestScript.is_valid_pkg_id(ej_pkg):
		return ResultScript.fail("ERR_INVALID_ARGS", 2, "Invalid package id: " + ej_pkg)
	var project_root: String = opts["project_root"]
	var mres := ManifestScript.load_from_file(project_root.path_join("godot.json"))
	var manifest: Dictionary = mres.value if mres.ok else {}
	var install_root := _resolve_install_root(project_root, manifest)
	var pkg_dir := install_root.path_join(ej_pkg)
	if not DirAccess.dir_exists_absolute(pkg_dir) and not LinkerScript.is_link_path(pkg_dir):
		return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Package not installed: " + ej_pkg)
	if opts["dry_run"]:
		return ResultScript.success({"dry_run": true, "action": "eject", "package": ej_pkg, "path": pkg_dir})
	var staging := project_root.path_join(".godot_pm/staging").path_join("%s_eject_%d_%d" % [ej_pkg, OS.get_process_id(), Time.get_ticks_usec()])
	LinkerScript.safe_remove_path(staging)
	var cp_res := _copy_dir_recursive(pkg_dir, staging)
	if not cp_res.ok:
		LinkerScript.safe_remove_path(staging)
		return cp_res
	var swap_res := InstallerScript.atomic_swap_package(project_root, install_root, ej_pkg, staging)
	if not swap_res.ok:
		return swap_res
	CasStoreScript.ensure_gdignore(project_root.path_join(".godot_pm"))
	var ej_file := project_root.path_join(".godot_pm/ejected.json")
	var ej_doc := _load_ejected_set(project_root)
	ej_doc[ej_pkg] = Time.get_datetime_string_from_system(true) + "Z"
	var wres := _write_json_atomic(ej_file, ej_doc)
	if not wres.ok:
		return wres
	return ResultScript.success({"ejected": ej_pkg, "path": pkg_dir})

func _cmd_search(opts: Dictionary) -> RefCounted:
	var pos: Array = opts["positionals"]
	var query := (str(pos[1]) if pos.size() > 1 else "").to_lower()
	var tag_filter := str(opts["tag_filter"]).to_lower()
	var source_filter := str(opts["source_filter"]).to_lower()
	var compatible_only := bool(opts["compatible_only"])
	var host_ver := _host_godot_version(opts)
	var manifest_path := str(opts["project_root"]).path_join("godot.json")
	var reg_url := ""
	if FileAccess.file_exists(manifest_path):
		var mres := ManifestScript.load_from_file(manifest_path)
		if not mres.ok:
			return mres
		var regs = mres.value.get("registries", {})
		if typeof(regs) == TYPE_DICTIONARY:
			reg_url = str(regs.get("default", ""))
	if reg_url.is_empty():
		reg_url = _default_registry_url()
	if not reg_url.begins_with("file://"):
		return ResultScript.fail("ERR_UNSUPPORTED_OPERATION", 4, "Fallback search only handles file:// registries")
	var idx_path := _file_url_to_path(reg_url)
	if not FileAccess.file_exists(idx_path):
		return ResultScript.fail("ERR_REGISTRY_NOT_FOUND", 4, "Registry index not found")
	var idx_doc = JSON.parse_string(FileAccess.get_file_as_string(idx_path))
	var pkgs_idx: Dictionary = idx_doc.get("packages", {}) if typeof(idx_doc) == TYPE_DICTIONARY else {}
	var scored: Array = []
	for raw_pname in pkgs_idx.keys():
		var pname := str(raw_pname)
		var pinfo_raw = pkgs_idx[raw_pname]
		if typeof(pinfo_raw) != TYPE_DICTIONARY:
			continue
		var pinfo: Dictionary = pinfo_raw
		var desc := str(pinfo.get("description", ""))
		var godot_versions := str(pinfo.get("godot_versions", ""))
		var bridge_source := str(pinfo.get("bridge_source", ""))
		var tags_raw = pinfo.get("tags", null)
		var has_tags_arr: bool = typeof(tags_raw) == TYPE_ARRAY
		var tags_low: Array[String] = []
		if has_tags_arr:
			for tv in tags_raw:
				if typeof(tv) == TYPE_STRING:
					tags_low.append(str(tv).to_lower())
		if not tag_filter.is_empty() and not tags_low.has(tag_filter):
			continue
		if not source_filter.is_empty():
			if source_filter == "native":
				if not bridge_source.is_empty():
					continue
			elif bridge_source.to_lower() != source_filter:
				continue
		if compatible_only and not godot_versions.is_empty():
			if not SemVerScript.satisfies(host_ver, godot_versions):
				continue
		var rank := -1
		if query.is_empty():
			rank = 0
		else:
			var pname_low := pname.to_lower()
			var desc_low := desc.to_lower()
			if pname_low == query:
				rank = 0
			elif pname_low.begins_with(query):
				rank = 1
			elif pname_low.find(query) != -1:
				rank = 2
			else:
				for tl in tags_low:
					if tl == query:
						rank = 3
						break
					if tl.find(query) != -1 and rank < 0:
						rank = 4
				if rank < 0 and desc_low.find(query) != -1:
					rank = 5
		if rank < 0:
			continue
		var item: Dictionary = {
			"name": pname,
			"latest": str(pinfo.get("latest", "")),
			"description": desc,
		}
		if has_tags_arr:
			item["tags"] = tags_raw
		if not godot_versions.is_empty():
			item["godot_versions"] = godot_versions
		if not bridge_source.is_empty():
			item["bridge_source"] = bridge_source
		scored.append({"rank": rank, "name": pname, "item": item})
	scored.sort_custom(func(a, b):
		if a["rank"] != b["rank"]:
			return a["rank"] < b["rank"]
		return a["name"] < b["name"]
	)
	var matches: Array = []
	for entry in scored:
		matches.append(entry["item"])
	var total := matches.size()
	var start_idx := mini(maxi(0, opts["cursor"]), total)
	var end_idx := mini(start_idx + maxi(0, opts["limit"]), total)
	var slice: Array = []
	for i in range(start_idx, end_idx):
		slice.append(matches[i])
	var truncated: bool = end_idx < total
	return ResultScript.success({
		"query": query,
		"results": slice,
		"total_count": int(total),
		"truncated": truncated,
		"next_cursor": int(end_idx) if truncated else null,
	})

func _cmd_pack(opts: Dictionary) -> RefCounted:
	var project_root: String = opts["project_root"]
	var mres := ManifestScript.load_from_file(project_root.path_join("godot.json"))
	if not mres.ok:
		return mres
	var manifest: Dictionary = mres.value
	var pkg_name := str(manifest.get("name", "pkg"))
	var pkg_ver := str(manifest.get("version", "0.1.0"))
	var out_dir: String = opts["out_dir"]
	var dest_dir := out_dir if not out_dir.is_empty() else project_root.path_join("dist")
	var dest_norm := CasStoreScript.normalize_path_key(dest_dir)
	var all_files: Array[String] = []
	_collect_files_recursive(project_root, all_files)
	var warns: Array[String] = []
	var files_meta: Dictionary = {}
	var entries_to_pack: Array = []
	for fp in all_files:
		var rel := fp.substr(project_root.length()).trim_prefix("/")
		var base_name := rel.get_file()
		if rel.begins_with(".git/") or rel.begins_with(".godot/") or rel.begins_with(".godot_pm/") or rel.begins_with("dist/"):
			continue
		if base_name == ".gdpmrc" or base_name == ".env" or base_name.begins_with(".env."):
			continue
		if CasStoreScript.normalize_path_key(fp).begins_with(dest_norm + "/"):
			continue
		if rel.ends_with(".gd") and not FileAccess.file_exists(fp + ".uid"):
			warns.append("Missing .uid companion for " + rel)
			if opts["strict"]:
				return ResultScript.fail("ERR_MANIFEST_INVALID", 2, "Strict pack failed: missing .uid for " + rel)
		var raw_bytes := FileAccess.get_file_as_bytes(fp)
		files_meta[rel] = {
			"sha256": CasStoreScript.sha256_bytes(raw_bytes),
			"size": int(raw_bytes.size()),
			"executable": false,
		}
		entries_to_pack.append({"arc": "%s-%s/%s" % [pkg_name, pkg_ver, rel], "bytes": raw_bytes})
	var zip_out := dest_dir.path_join("%s-%s.zip" % [pkg_name, pkg_ver])
	var arch_sha := ""
	if not opts["dry_run"]:
		DirAccess.make_dir_recursive_absolute(dest_dir)
		var packer := ZIPPacker.new()
		if packer.open(zip_out) != OK:
			return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Failed creating ZIP archive: " + zip_out)
		for entry in entries_to_pack:
			packer.start_file(entry["arc"])
			packer.write_file(entry["bytes"])
			packer.close_file()
		packer.close()
		arch_sha = CasStoreScript.sha256_bytes(FileAccess.get_file_as_bytes(zip_out))
	var pack_data: Dictionary = {
		"archive": zip_out,
		"archive_sha256": arch_sha,
		"file_count": int(entries_to_pack.size()),
		"files": files_meta,
	}
	if opts["dry_run"]:
		pack_data["dry_run"] = true
	return ResultScript.success(pack_data, warns)

func _cmd_export_prepare(opts: Dictionary) -> RefCounted:
	var project_root: String = opts["project_root"]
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
	return ResultScript.success({
		"symlinks": symlinks,
		"case_conflicts": case_conflicts,
		"missing_gdextension_libs": [],
		"dereferenced": false,
	})

func _cmd_remove(opts: Dictionary) -> RefCounted:
	var pos: Array = opts["positionals"]
	if pos.size() < 2:
		return ResultScript.fail("ERR_INVALID_ARGS", 2, "Usage: remove <pkg>")
	var pkg_id := str(pos[1])
	if not ManifestScript.is_valid_pkg_id(pkg_id):
		return ResultScript.fail("ERR_INVALID_ARGS", 2, "Invalid package id: " + pkg_id)
	if pkg_id == "gdpm" and EditorBridgeScript.is_editor_runtime():
		return ResultScript.fail("ERR_SELF_UPDATE_IN_EDITOR", 6, "Cannot remove gdpm inside Godot Editor")
	var project_root: String = opts["project_root"]
	var mres := ManifestScript.load_from_file(project_root.path_join("godot.json"))
	if not mres.ok:
		return mres
	var manifest: Dictionary = mres.value
	if manifest.has("dependencies") and typeof(manifest["dependencies"]) == TYPE_DICTIONARY:
		manifest["dependencies"].erase(pkg_id)
	if manifest.has("dev_dependencies") and typeof(manifest["dev_dependencies"]) == TYPE_DICTIONARY:
		manifest["dev_dependencies"].erase(pkg_id)
	var target_dir := _resolve_install_root(project_root, manifest).path_join(pkg_id)
	if opts["dry_run"]:
		return ResultScript.success({"dry_run": true, "action": "remove", "package": pkg_id, "installed": DirAccess.dir_exists_absolute(target_dir) or LinkerScript.is_link_path(target_dir)})
	var rm_res := LinkerScript.safe_remove_path(target_dir)
	if not rm_res.ok:
		return rm_res
	var wres := _write_json_atomic(project_root.path_join("godot.json"), manifest)
	if not wres.ok:
		return wres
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
	var ej_file := project_root.path_join(".godot_pm/ejected.json")
	var ej_doc := _load_ejected_set(project_root)
	if ej_doc.has(pkg_id):
		ej_doc.erase(pkg_id)
		_write_json_atomic(ej_file, ej_doc)
	return ResultScript.success({"removed": pkg_id})

func _cmd_exec(cmd: String, opts: Dictionary) -> RefCounted:
	var pos: Array = opts["positionals"]
	if pos.size() < 2:
		return ResultScript.fail("ERR_INVALID_ARGS", 2, "Usage: exec <tool>")
	var tool_name := str(pos[1])
	var local_bin := GdxRunnerScript.find_tier1_local_bin(opts["project_root"], tool_name)
	if not local_bin.is_empty():
		return ResultScript.success({
			"tool": tool_name,
			"mode": cmd,
			"tier": "tier1_local",
			"entry_script": local_bin,
			"approved": true,
		})
	return ResultScript.fail("ERR_USER_REJECTED", 5, "Remote gdx execution requires native CLI or interactive confirmation")

func _cmd_store(opts: Dictionary) -> RefCounted:
	var pos: Array = opts["positionals"]
	var sub := str(pos[1]) if pos.size() > 1 else ""
	var project_root: String = opts["project_root"]
	var m_opt := ManifestScript.load_from_file(project_root.path_join("godot.json"))
	var store_root := _resolve_store_dir(m_opt.value if m_opt.ok else {}, opts["store_override"])
	if sub == "status":
		var files: Array[String] = []
		_collect_files_recursive(store_root.path_join("files"), files)
		var total_bytes: int = 0
		for fp in files:
			total_bytes += FileAccess.get_size(fp)
		return ResultScript.success({
			"store_root": store_root,
			"objects": int(files.size()),
			"total_bytes": int(total_bytes),
		})
	if sub == "verify":
		var files: Array[String] = []
		_collect_files_recursive(store_root.path_join("files"), files)
		var bad: Array[String] = []
		for fp in files:
			var pdir_name := fp.get_base_dir().get_file()
			var fname := fp.get_file()
			var expected := pdir_name + fname
			if pdir_name.length() != 2 or fname.length() != 62 or not ManifestScript.is_hex64(expected):
				bad.append(expected)
				continue
			var actual := CasStoreScript.sha256_bytes(FileAccess.get_file_as_bytes(fp))
			if actual != expected:
				bad.append(expected)
		if bad.is_empty():
			return ResultScript.success({
				"store_root": store_root,
				"checked": int(files.size()),
				"corrupted": int(0),
			})
		return ResultScript.fail("ERR_HASH_MISMATCH", 5, "Corrupted CAS blobs detected", {"corrupted": bad})
	if sub == "prune":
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
		var max_age_days: int = mini(int(opts["max_age_days"]), 106751991)
		var min_age := 600 if opts["force"] else maxi(600, max_age_days * 86400)
		var pruned: int = 0
		var retained: int = 0
		var errors: int = 0
		for fp in files:
			var sha := fp.get_base_dir().get_file() + fp.get_file()
			if live_hashes.has(sha):
				continue
			var mtime := int(FileAccess.get_modified_time(fp))
			if mtime <= 0:
				retained += 1
				continue
			var age := now_unix - mtime
			if age < min_age:
				retained += 1
				continue
			if not opts["dry_run"]:
				if DirAccess.remove_absolute(fp) != OK:
					errors += 1
					continue
			pruned += 1
		var out_prune: Dictionary = {
			"pruned": int(pruned),
			"retained_active_window": int(retained),
			"errors": int(errors),
			"dry_run": opts["dry_run"],
		}
		if errors > 0:
			return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Failed removing one or more CAS blobs", out_prune)
		return ResultScript.success(out_prune)
	return ResultScript.fail("ERR_INVALID_ARGS", 2, "Usage: gdpm store <status|verify|prune>")

func _cmd_semver_check(opts: Dictionary) -> RefCounted:
	var pos: Array = opts["positionals"]
	if pos.size() < 3:
		return ResultScript.fail("ERR_INVALID_ARGS", 2, "Usage: semver_check <left> <right>")
	var left_sv := SemVerScript.parse(str(pos[1]))
	var right_sv := SemVerScript.parse(str(pos[2]))
	if left_sv == null or right_sv == null:
		return ResultScript.fail("ERR_INVALID_ARGS", 2, "Invalid SemVer literal")
	return ResultScript.success({"compare": int(left_sv.compare(right_sv))})

func _parse_args(args: PackedStringArray) -> Dictionary:
	var opts := {
		"json_mode": false,
		"offline": false,
		"dry_run": false,
		"force": false,
		"production": false,
		"is_dev": false,
		"use_link": false,
		"remove_flag": false,
		"strict": false,
		"exact": false,
		"no_default_registry": false,
		"compatible_only": false,
		"has_pagination": false,
		"limit": 50,
		"cursor": 0,
		"max_age_days": 14,
		"project_root": ProjectSettings.globalize_path("res://"),
		"store_override": "",
		"fields_csv": "",
		"local_path": "",
		"out_dir": "",
		"tag_filter": "",
		"source_filter": "",
		"host_godot_version": "",
		"host_engine_flavor": "",
		"positionals": [],
		"error": "",
	}
	var idx := 0
	var after_dashdash := false
	while idx < args.size():
		var arg: String = args[idx]
		if after_dashdash:
			opts["positionals"].append(arg)
			idx += 1
			continue
		if arg == "--":
			after_dashdash = true
			idx += 1
			continue
		var flag_name := arg
		var eq_val := ""
		var has_eq := false
		if arg.begins_with("--"):
			var eq_idx := arg.find("=")
			if eq_idx != -1:
				flag_name = arg.substr(0, eq_idx)
				eq_val = arg.substr(eq_idx + 1)
				has_eq = true
		if flag_name == "--json":
			opts["json_mode"] = true
		elif flag_name == "--offline":
			opts["offline"] = true
		elif flag_name == "--dry-run":
			opts["dry_run"] = true
		elif flag_name == "--force":
			opts["force"] = true
		elif flag_name == "--production":
			opts["production"] = true
		elif flag_name == "--dev":
			opts["is_dev"] = true
		elif flag_name == "--link":
			opts["use_link"] = true
		elif flag_name == "--remove":
			opts["remove_flag"] = true
		elif flag_name == "--strict":
			opts["strict"] = true
		elif flag_name == "--exact":
			opts["exact"] = true
		elif flag_name == "--no-default-registry":
			opts["no_default_registry"] = true
		elif flag_name == "--compatible":
			opts["compatible_only"] = true
		elif flag_name in ["--project", "--store-dir", "--fields", "--local", "--out", "--tag", "--source", "--host-godot-version", "--host-engine-flavor", "--limit", "--cursor", "--max-age"]:
			var val := eq_val
			if not has_eq:
				if idx + 1 >= args.size():
					opts["error"] = "Missing value for flag: " + flag_name
					return opts
				idx += 1
				val = args[idx]
			if flag_name == "--project":
				opts["project_root"] = val
			elif flag_name == "--store-dir":
				opts["store_override"] = val
			elif flag_name == "--fields":
				opts["fields_csv"] = val
			elif flag_name == "--local":
				opts["local_path"] = val
			elif flag_name == "--out":
				opts["out_dir"] = val
			elif flag_name == "--tag":
				opts["tag_filter"] = val
			elif flag_name == "--source":
				opts["source_filter"] = val
			elif flag_name == "--host-godot-version":
				opts["host_godot_version"] = val
			elif flag_name == "--host-engine-flavor":
				opts["host_engine_flavor"] = val
			else:
				var parsed_int := _parse_nonneg_int(val)
				if parsed_int < 0:
					opts["error"] = "Expected non-negative integer for %s: %s" % [flag_name, val]
					return opts
				if flag_name == "--limit":
					opts["limit"] = parsed_int
					opts["has_pagination"] = true
				elif flag_name == "--cursor":
					opts["cursor"] = parsed_int
					opts["has_pagination"] = true
				elif flag_name == "--max-age":
					opts["max_age_days"] = parsed_int
		elif arg.begins_with("-") and arg.length() >= 2:
			opts["error"] = "Unknown flag: " + arg
			return opts
		else:
			opts["positionals"].append(arg)
		idx += 1
	return opts

func _run_async() -> void:
	var t0 := Time.get_ticks_msec()
	var opts := _parse_args(OS.get_cmdline_user_args())
	var pos: Array = opts["positionals"]
	var cmd := str(pos[0]) if not pos.is_empty() else "help"
	var res: RefCounted
	if not str(opts["error"]).is_empty():
		res = ResultScript.fail("ERR_INVALID_ARGS", 2, str(opts["error"]))
	else:
		match cmd:
			"help", "--help", "-h":
				print("gdpm 0.2.0 (Pure GDScript Fallback CLI)")
				quit(0)
				return
			"init":
				res = _cmd_init(opts)
			"validate":
				res = _cmd_validate(opts)
			"list", "inspect":
				res = _cmd_list(opts)
			"plan":
				res = _cmd_install(opts["project_root"], opts["store_override"], false, opts["offline"], true, opts["production"], opts)
			"install", "i":
				res = _cmd_install(opts["project_root"], opts["store_override"], false, opts["offline"], opts["dry_run"], opts["production"], opts)
			"ci-install", "ci":
				res = _cmd_install(opts["project_root"], opts["store_override"], true, opts["offline"], opts["dry_run"], opts["production"], opts)
			"add":
				res = _cmd_add(opts)
			"override":
				res = _cmd_override(opts)
			"eject":
				res = _cmd_eject(opts)
			"search":
				res = _cmd_search(opts)
			"pack":
				res = _cmd_pack(opts)
			"export-prepare":
				res = _cmd_export_prepare(opts)
			"remove", "rm":
				res = _cmd_remove(opts)
			"exec", "dlx":
				res = _cmd_exec(cmd, opts)
			"store":
				res = _cmd_store(opts)
			"semver_check":
				res = _cmd_semver_check(opts)
			_:
				res = ResultScript.fail("ERR_INVALID_ARGS", 2, "Unknown or unsupported fallback command: " + cmd)

	var fields_csv: String = opts["fields_csv"]
	if res.ok and not fields_csv.is_empty():
		var projected := _project_fields(res.value, fields_csv) if typeof(res.value) == TYPE_DICTIONARY else {}
		if fields_csv.strip_edges().is_empty():
			res = ResultScript.fail("ERR_INVALID_ARGS", 2, "Invalid --fields selector: empty")
		elif typeof(res.value) == TYPE_DICTIONARY:
			res.value = projected

	var dt := Time.get_ticks_msec() - t0
	if opts["json_mode"]:
		print(JSON.stringify(res.to_envelope(cmd, dt), "", true))
	elif not res.ok:
		printerr("[gdpm ERROR] %s: %s" % [res.error_code, res.message])
	quit(res.exit_code)
