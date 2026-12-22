class_name GdpmInstaller
extends RefCounted

const ResultScript := preload("res://addons/gdpm/core/gdpm_result.gd")
const ManifestScript := preload("res://addons/gdpm/core/manifest.gd")
const CasStoreScript := preload("res://addons/gdpm/core/cas_store.gd")
const LinkerScript := preload("res://addons/gdpm/core/linker.gd")
const EditorBridgeScript := preload("res://addons/gdpm/core/editor_bridge.gd")

const RESERVED_WIN_NAMES := [
	"con", "prn", "aux", "nul",
	"com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
	"lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9",
]

static func validate_safe_rel_path(raw: String) -> RefCounted:
	if raw.is_empty():
		return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Empty path")
	if raw.begins_with("/") or raw.begins_with("\\"):
		return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Absolute path forbidden: " + raw)
	if raw.length() >= 2 and raw[1] == ":":
		return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Drive letter path forbidden: " + raw)
	if raw.find("\\") != -1:
		return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Backslash forbidden in ZIP path: " + raw)
	for char_index in range(raw.length()):
		if raw.unicode_at(char_index) == 0:
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "NUL byte forbidden in path")
	var parts := raw.split("/")
	for i in range(parts.size()):
		var seg: String = parts[i]
		if seg == ".." or seg == ".":
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Unsafe path segment forbidden: " + raw)
		if seg.is_empty() and i < parts.size() - 1:
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Duplicate slash forbidden: " + raw)
		if not seg.is_empty():
			var base := seg.split(".")[0].to_lower()
			if base in RESERVED_WIN_NAMES:
				return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Windows reserved device name forbidden: " + seg)
	return ResultScript.success(true)

static func _sha256_file(abs_path: String) -> String:
	var f := FileAccess.open(abs_path, FileAccess.READ)
	if f == null:
		return ""
	var ctx := HashingContext.new()
	ctx.start(HashingContext.HASH_SHA256)
	while f.get_position() < f.get_length():
		ctx.update(f.get_buffer(65536))
	f.close()
	return ctx.finish().hex_encode()

static func atomic_swap_package(project_root: String, install_root: String, pkg_id: String, staging_dir: String) -> RefCounted:
	if pkg_id == "gdpm" and EditorBridgeScript.is_editor_runtime():
		return ResultScript.fail("ERR_SELF_UPDATE_IN_EDITOR", 6, "Cannot hot-upgrade gdpm inside Godot Editor")
	var dest := install_root.path_join(pkg_id)
	var backup := project_root.path_join(".godot_pm/backup").path_join("%s_nonce_%d" % [pkg_id, OS.get_process_id()])
	DirAccess.make_dir_recursive_absolute(install_root)
	var had_backup := false
	if DirAccess.dir_exists_absolute(dest):
		var parent := DirAccess.open(install_root)
		if parent != null and parent.is_link(pkg_id):
			LinkerScript.safe_remove_path(dest)
		else:
			DirAccess.make_dir_recursive_absolute(backup.get_base_dir())
			LinkerScript.safe_remove_path(backup)
			if DirAccess.rename_absolute(dest, backup) != OK:
				return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Failed to move existing package to backup")
			had_backup = true
	if DirAccess.rename_absolute(staging_dir, dest) != OK:
		if had_backup:
			DirAccess.rename_absolute(backup, dest)
		return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Atomic swap failed; rolled back backup")
	if had_backup:
		LinkerScript.safe_remove_path(backup)
	return ResultScript.success(dest)

static func extract_and_install_zip(
	project_root: String,
	install_root: String,
	store_root: String,
	pkg_id: String,
	zip_path: String,
	expected_archive_sha256: String = "",
	strip_single_root: bool = true,
	subfolder: String = "",
	exclude_patterns: Array = []
) -> RefCounted:
	var actual_sha := _sha256_file(zip_path)
	if actual_sha.is_empty():
		return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Cannot read ZIP archive: " + zip_path)
	if not expected_archive_sha256.is_empty() and actual_sha != expected_archive_sha256:
		return ResultScript.fail("ERR_HASH_MISMATCH", 5, "Archive SHA-256 mismatch for " + pkg_id)

	var reader := ZIPReader.new()
	if reader.open(zip_path) != OK:
		return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Invalid or corrupt ZIP archive: " + zip_path)

	var file_list := reader.get_files()
	if file_list.size() > 20000:
		reader.close()
		return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "ZIP Bomb: entry count exceeds limit")

	var seen_exact: Dictionary = {}
	var seen_lower: Dictionary = {}
	var file_entries: Array[String] = []
	for raw_name in file_list:
		var path_check := validate_safe_rel_path(raw_name)
		if not path_check.ok:
			reader.close()
			return path_check
		if raw_name.ends_with("/"):
			continue
		if seen_exact.has(raw_name):
			reader.close()
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Duplicate ZIP entry: " + raw_name)
		var lower_name := raw_name.to_lower()
		if seen_lower.has(lower_name):
			reader.close()
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Case-insensitive collision in ZIP: " + raw_name)
		seen_exact[raw_name] = true
		seen_lower[lower_name] = true
		file_entries.append(raw_name)

	var root_prefix := ""
	if strip_single_root and not file_entries.is_empty():
		var slash_idx := file_entries[0].find("/")
		if slash_idx != -1:
			var cand := file_entries[0].substr(0, slash_idx + 1)
			var all_share := true
			for name in file_entries:
				if not name.begins_with(cand):
					all_share = false
					break
			if all_share:
				root_prefix = cand

	var staging := project_root.path_join(".godot_pm/staging").path_join("%s_nonce_%d" % [pkg_id, OS.get_process_id()])
	LinkerScript.safe_remove_path(staging)
	DirAccess.make_dir_recursive_absolute(staging)

	var total_bytes: int = 0
	var files_meta: Dictionary = {}
	var cas_hashes := PackedStringArray()
	for raw_name in file_entries:
		var rel := raw_name
		if not root_prefix.is_empty() and rel.begins_with(root_prefix):
			rel = rel.substr(root_prefix.length())
		if not subfolder.is_empty():
			var sf := subfolder if subfolder.ends_with("/") else (subfolder + "/")
			if not rel.begins_with(sf):
				continue
			rel = rel.substr(sf.length())
		if rel.is_empty():
			continue
		var excluded := false
		for pat in exclude_patterns:
			if rel.match(str(pat)):
				excluded = true
				break
		if excluded:
			continue

		var content := reader.read_file(raw_name)
		total_bytes += content.size()
		if content.size() > 268435456 or total_bytes > 1073741824:
			reader.close()
			LinkerScript.safe_remove_path(staging)
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "ZIP Bomb: uncompressed size exceeds limit")

		var ingest_res := CasStoreScript.ingest_bytes(store_root, content)
		if not ingest_res.ok:
			reader.close()
			LinkerScript.safe_remove_path(staging)
			return ingest_res
		var digest: String = ingest_res.value
		cas_hashes.append(digest)

		var target_file := staging.path_join(rel)
		DirAccess.make_dir_recursive_absolute(target_file.get_base_dir())
		var out_f := FileAccess.open(target_file, FileAccess.WRITE)
		if out_f == null:
			reader.close()
			LinkerScript.safe_remove_path(staging)
			return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Failed writing staged file: " + rel)
		out_f.store_buffer(content)
		out_f.close()

		files_meta[rel] = {
			"sha256": digest,
			"size": int(content.size()),
			"executable": false,
		}
	reader.close()

	for rel_key in files_meta.keys():
		var rel_str := str(rel_key)
		if (rel_str.ends_with(".gd") or rel_str.ends_with(".gdshader")) and not files_meta.has(rel_str + ".uid"):
			var uid_f := FileAccess.open(staging.path_join(rel_str + ".uid"), FileAccess.WRITE)
			if uid_f != null:
				uid_f.store_string(ManifestScript.synthesize_godot_uid(pkg_id, rel_str) + "\n")
				uid_f.close()

	var swap_res := atomic_swap_package(project_root, install_root, pkg_id, staging)
	if not swap_res.ok:
		return swap_res
	return ResultScript.success({
		"archive_sha256": actual_sha,
		"files": files_meta,
		"cas_hashes": Array(cas_hashes),
		"path": swap_res.value,
	})

static func install_from_lockfile_cas(
	project_root: String,
	install_root: String,
	store_root: String,
	pkg_id: String,
	files_meta: Dictionary
) -> RefCounted:
	var staging := project_root.path_join(".godot_pm/staging").path_join("%s_cas_%d" % [pkg_id, OS.get_process_id()])
	LinkerScript.safe_remove_path(staging)
	DirAccess.make_dir_recursive_absolute(staging)
	var cas_hashes := PackedStringArray()
	for rel_key in files_meta.keys():
		var rel := str(rel_key)
		var path_check := validate_safe_rel_path(rel)
		if not path_check.ok:
			LinkerScript.safe_remove_path(staging)
			return path_check
		var fm: Dictionary = files_meta[rel_key]
		var sha: String = str(fm.get("sha256", ""))
		if sha.length() != 64:
			LinkerScript.safe_remove_path(staging)
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Invalid sha256 in lockfile for " + rel)
		var blob := CasStoreScript.blob_path(store_root, sha)
		if not FileAccess.file_exists(blob):
			LinkerScript.safe_remove_path(staging)
			return ResultScript.fail("ERR_HASH_MISMATCH", 5, "Missing CAS blob for offline install: " + sha)
		var data := FileAccess.get_file_as_bytes(blob)
		if CasStoreScript.sha256_bytes(data) != sha:
			LinkerScript.safe_remove_path(staging)
			return ResultScript.fail("ERR_HASH_MISMATCH", 5, "Corrupted CAS blob: " + sha)
		var dst := staging.path_join(rel)
		DirAccess.make_dir_recursive_absolute(dst.get_base_dir())
		var out_f := FileAccess.open(dst, FileAccess.WRITE)
		if out_f == null:
			LinkerScript.safe_remove_path(staging)
			return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Failed restoring file from CAS: " + rel)
		out_f.store_buffer(data)
		out_f.close()
		cas_hashes.append(sha)

	for rel_key in files_meta.keys():
		var rel_str := str(rel_key)
		if (rel_str.ends_with(".gd") or rel_str.ends_with(".gdshader")) and not files_meta.has(rel_str + ".uid"):
			var uid_f := FileAccess.open(staging.path_join(rel_str + ".uid"), FileAccess.WRITE)
			if uid_f != null:
				uid_f.store_string(ManifestScript.synthesize_godot_uid(pkg_id, rel_str) + "\n")
				uid_f.close()

	var swap_res := atomic_swap_package(project_root, install_root, pkg_id, staging)
	if not swap_res.ok:
		return swap_res
	return ResultScript.success({"cas_hashes": Array(cas_hashes), "path": swap_res.value})
