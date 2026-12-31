class_name GdpmInstaller
extends RefCounted

const ResultScript := preload("res://addons/gdpm/core/gdpm_result.gd")
const ManifestScript := preload("res://addons/gdpm/core/manifest.gd")
const CasStoreScript := preload("res://addons/gdpm/core/cas_store.gd")
const LinkerScript := preload("res://addons/gdpm/core/linker.gd")
const EditorBridgeScript := preload("res://addons/gdpm/core/editor_bridge.gd")

const MAX_ZIP_ENTRIES := 20000
const MAX_SINGLE_FILE_BYTES := 268435456
const MAX_TOTAL_BYTES := 1073741824
const MAX_COMPRESSION_RATIO := 100

static func validate_safe_rel_path(raw: String) -> RefCounted:
	if not ManifestScript.is_safe_rel_path(raw):
		return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Unsafe path forbidden: " + raw)
	return ResultScript.success(true)

static func _inspect_zip_central_directory(zip_path: String) -> RefCounted:
	var f := FileAccess.open(zip_path, FileAccess.READ)
	if f == null:
		return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Cannot read ZIP archive: " + zip_path)
	var file_len := f.get_length()
	if file_len < 22:
		f.close()
		return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Truncated ZIP archive")
	var scan_len := mini(file_len, 65557)
	f.seek(file_len - scan_len)
	var tail := f.get_buffer(scan_len)
	var eocd_rel := -1
	for pos in range(tail.size() - 22, -1, -1):
		if tail.decode_u32(pos) == 0x06054b50:
			var comment_len := tail.decode_u16(pos + 20)
			if pos + 22 + comment_len == tail.size():
				eocd_rel = pos
				break
	if eocd_rel == -1:
		f.close()
		return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Missing valid ZIP EOCD record")
	var eocd_abs := file_len - scan_len + eocd_rel
	var entries_on_disk := tail.decode_u16(eocd_rel + 8)
	var entry_count := tail.decode_u16(eocd_rel + 10)
	var cd_size := tail.decode_u32(eocd_rel + 12)
	var cd_offset := tail.decode_u32(eocd_rel + 16)
	if entries_on_disk != entry_count or entry_count == 0xFFFF or entries_on_disk == 0xFFFF:
		f.close()
		return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Ambiguous or ZIP64 central directory entry count")
	if entry_count > MAX_ZIP_ENTRIES:
		f.close()
		return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "ZIP Bomb: entry count exceeds limit")
	if cd_size == 0xFFFFFFFF or cd_offset == 0xFFFFFFFF or cd_offset + cd_size > eocd_abs:
		f.close()
		return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Invalid ZIP central directory bounds")
	f.seek(cd_offset)
	var cd := f.get_buffer(cd_size)
	if cd.size() != cd_size:
		f.close()
		return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Short read of ZIP central directory")
	var off := 0
	var total_uncomp := 0
	var total_comp := 0
	for _i in range(entry_count):
		if off + 46 > cd.size() or cd.decode_u32(off) != 0x02014b50:
			f.close()
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Corrupt ZIP central directory entry")
		var version_made_by := cd.decode_u16(off + 4)
		var gp_flags := cd.decode_u16(off + 8)
		var method := cd.decode_u16(off + 10)
		var crc32 := cd.decode_u32(off + 16)
		var comp_size := cd.decode_u32(off + 20)
		var uncomp_size := cd.decode_u32(off + 24)
		var name_len := cd.decode_u16(off + 28)
		var extra_len := cd.decode_u16(off + 30)
		var comment_len := cd.decode_u16(off + 32)
		var external_attr := cd.decode_u32(off + 38)
		var local_off := cd.decode_u32(off + 42)
		var next_off := off + 46 + name_len + extra_len + comment_len
		if next_off > cd.size():
			f.close()
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Truncated ZIP entry header")
		if (gp_flags & 1) != 0:
			f.close()
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Encrypted ZIP entries forbidden")
		if (external_attr & 0x0400) != 0:
			f.close()
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "ZIP reparse point entry forbidden")
		var made_os := version_made_by >> 8
		var unix_mode := (external_attr >> 16) & 0xF000
		if (made_os == 3 or made_os == 19) and unix_mode != 0 and unix_mode != 0x8000 and unix_mode != 0x4000:
			f.close()
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "ZIP special/symlink entry forbidden")
		var entry_name := cd.slice(off + 46, off + 46 + name_len).get_string_from_utf8()
		if entry_name.ends_with("/") and (uncomp_size > 0 or comp_size > 0):
			f.close()
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Non-empty ZIP directory entry forbidden")
		if local_off + 30 > cd_offset:
			f.close()
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Invalid ZIP local file header offset")
		f.seek(local_off)
		var lfh := f.get_buffer(30)
		if lfh.size() != 30 or lfh.decode_u32(0) != 0x04034b50:
			f.close()
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Invalid ZIP local file header signature")
		var lfh_flags := lfh.decode_u16(6)
		var lfh_method := lfh.decode_u16(8)
		var lfh_crc := lfh.decode_u32(14)
		var lfh_comp := lfh.decode_u32(18)
		var lfh_uncomp := lfh.decode_u32(22)
		if (lfh_flags & 1) != 0 or lfh_method != method:
			f.close()
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "ZIP LFH/CD header mismatch")
		if (lfh_flags & 8) == 0 and (lfh_crc != crc32 or lfh_comp != comp_size or lfh_uncomp != uncomp_size):
			f.close()
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "ZIP LFH/CD size or CRC mismatch")
		if uncomp_size > MAX_SINGLE_FILE_BYTES:
			f.close()
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "ZIP Bomb: single file exceeds size limit")
		if method == 8 and uncomp_size >= 65536 and (comp_size == 0 or uncomp_size > comp_size * MAX_COMPRESSION_RATIO):
			f.close()
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "ZIP Bomb: decompression ratio exceeds limit")
		total_uncomp += uncomp_size
		total_comp += comp_size
		if total_uncomp > MAX_TOTAL_BYTES:
			f.close()
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "ZIP Bomb: total uncompressed size exceeds limit")
		if total_uncomp >= 65536 and (total_comp == 0 or total_uncomp > total_comp * MAX_COMPRESSION_RATIO):
			f.close()
			return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "ZIP Bomb: aggregate decompression ratio exceeds limit")
		off = next_off
	f.close()
	return ResultScript.success(true)

static func _synthesize_missing_uids(staging: String, pkg_id: String, files_meta: Dictionary) -> void:
	for rel_key in files_meta.keys():
		var rel_str := str(rel_key)
		if (rel_str.ends_with(".gd") or rel_str.ends_with(".gdshader")) and not files_meta.has(rel_str + ".uid"):
			var uid_f := FileAccess.open(staging.path_join(rel_str + ".uid"), FileAccess.WRITE)
			if uid_f != null:
				uid_f.store_string(ManifestScript.synthesize_godot_uid(pkg_id, rel_str) + "\n")
				uid_f.close()

static func _sha256_file(abs_path: String) -> String:
	var f := FileAccess.open(abs_path, FileAccess.READ)
	if f == null:
		return ""
	var ctx := HashingContext.new()
	ctx.start(HashingContext.HASH_SHA256)
	while f.get_position() < f.get_length():
		var chunk := f.get_buffer(65536)
		if not chunk.is_empty():
			ctx.update(chunk)
	f.close()
	return ctx.finish().hex_encode()

static func atomic_swap_package(project_root: String, install_root: String, pkg_id: String, staging_dir: String) -> RefCounted:
	if pkg_id == "gdpm" and EditorBridgeScript.is_editor_runtime():
		LinkerScript.safe_remove_path(staging_dir)
		return ResultScript.fail("ERR_SELF_UPDATE_IN_EDITOR", 6, "Cannot hot-upgrade gdpm inside Godot Editor")
	var dest := install_root.path_join(pkg_id)
	var backup := project_root.path_join(".godot_pm/backup").path_join("%s_nonce_%d_%d" % [pkg_id, OS.get_process_id(), Time.get_ticks_usec()])
	DirAccess.make_dir_recursive_absolute(install_root)
	var had_backup := false
	if LinkerScript.is_link_path(dest):
		var rm_res := LinkerScript.safe_remove_path(dest)
		if not rm_res.ok:
			LinkerScript.safe_remove_path(staging_dir)
			return rm_res
	elif DirAccess.dir_exists_absolute(dest):
		DirAccess.make_dir_recursive_absolute(backup.get_base_dir())
		LinkerScript.safe_remove_path(backup)
		if DirAccess.rename_absolute(dest, backup) != OK:
			LinkerScript.safe_remove_path(staging_dir)
			return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Failed to move existing package to backup")
		had_backup = true
	if DirAccess.rename_absolute(staging_dir, dest) != OK:
		LinkerScript.safe_remove_path(staging_dir)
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

	var cd_check := _inspect_zip_central_directory(zip_path)
	if not cd_check.ok:
		return cd_check

	var reader := ZIPReader.new()
	if reader.open(zip_path) != OK:
		return ResultScript.fail("ERR_ZIP_SECURITY_VIOLATION", 5, "Invalid or corrupt ZIP archive: " + zip_path)

	var file_list := reader.get_files()
	if file_list.size() > MAX_ZIP_ENTRIES:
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

	var staging := project_root.path_join(".godot_pm/staging").path_join("%s_nonce_%d_%d" % [pkg_id, OS.get_process_id(), Time.get_ticks_usec()])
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
		if content.size() > MAX_SINGLE_FILE_BYTES or total_bytes > MAX_TOTAL_BYTES:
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
		if not content.is_empty():
			out_f.store_buffer(content)
		var write_err := out_f.get_error()
		out_f.close()
		if write_err != OK:
			reader.close()
			LinkerScript.safe_remove_path(staging)
			return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Failed flushing staged file: " + rel)

		files_meta[rel] = {
			"sha256": digest,
			"size": int(content.size()),
			"executable": false,
		}
	reader.close()

	if files_meta.is_empty():
		LinkerScript.safe_remove_path(staging)
		return ResultScript.fail("ERR_SCHEMA_INVALID", 4, "Archive for '%s' extracted 0 files (subfolder='%s', strip_single_root=%s)" % [pkg_id, subfolder, str(strip_single_root)])

	_synthesize_missing_uids(staging, pkg_id, files_meta)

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
	var staging := project_root.path_join(".godot_pm/staging").path_join("%s_cas_%d_%d" % [pkg_id, OS.get_process_id(), Time.get_ticks_usec()])
	LinkerScript.safe_remove_path(staging)
	DirAccess.make_dir_recursive_absolute(staging)
	var cas_hashes := PackedStringArray()
	for rel_key in files_meta.keys():
		var rel := str(rel_key)
		var path_check := validate_safe_rel_path(rel)
		if not path_check.ok:
			LinkerScript.safe_remove_path(staging)
			return path_check
		if typeof(files_meta[rel_key]) != TYPE_DICTIONARY:
			LinkerScript.safe_remove_path(staging)
			return ResultScript.fail("ERR_MANIFEST_INVALID", 2, "Invalid file metadata for " + rel)
		var fm: Dictionary = files_meta[rel_key]
		var sha: String = str(fm.get("sha256", ""))
		if not ManifestScript.is_hex64(sha):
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
		if not data.is_empty():
			out_f.store_buffer(data)
		var write_err := out_f.get_error()
		out_f.close()
		if write_err != OK:
			LinkerScript.safe_remove_path(staging)
			return ResultScript.fail("ERR_FS_IO_FAILED", 6, "Failed flushing file from CAS: " + rel)
		cas_hashes.append(sha)

	_synthesize_missing_uids(staging, pkg_id, files_meta)

	var swap_res := atomic_swap_package(project_root, install_root, pkg_id, staging)
	if not swap_res.ok:
		return swap_res
	return ResultScript.success({"cas_hashes": Array(cas_hashes), "path": swap_res.value})
