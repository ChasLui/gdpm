class_name GdpmInstaller
extends RefCounted

# Pure GDScript Staging + Swap Transaction Orchestrator (mirrors core_cpp/src/engine.cpp)
static func atomic_swap_package(project_root: String, install_root: String, pkg_id: String, staging_dir: String) -> GdpmResult:
	if pkg_id == "gdpm" and GdpmEditorBridge.is_editor_runtime():
		return GdpmResult.fail("ERR_SELF_UPDATE_IN_EDITOR", 6, "Cannot hot-upgrade gdpm inside Godot Editor")
	var dest := install_root.path_join(pkg_id)
	var backup := project_root.path_join(".godot_pm/backup").path_join("%s_nonce_%d" % [pkg_id, OS.get_process_id()])
	DirAccess.make_dir_recursive_absolute(install_root)
	var had_backup := false
	if DirAccess.dir_exists_absolute(dest):
		var parent := DirAccess.open(install_root)
		if parent != null and parent.is_link(pkg_id):
			GdpmLinker.safe_remove_path(dest)
		else:
			DirAccess.make_dir_recursive_absolute(backup.get_base_dir())
			GdpmLinker.safe_remove_path(backup)
			if DirAccess.rename_absolute(dest, backup) != OK:
				return GdpmResult.fail("ERR_FS_IO_FAILED", 6, "Failed to move existing package to backup")
			had_backup = true
	if DirAccess.rename_absolute(staging_dir, dest) != OK:
		if had_backup:
			DirAccess.rename_absolute(backup, dest)
		return GdpmResult.fail("ERR_FS_IO_FAILED", 6, "Atomic swap failed; rolled back backup")
	if had_backup:
		GdpmLinker.safe_remove_path(backup)
	return GdpmResult.success(dest)
