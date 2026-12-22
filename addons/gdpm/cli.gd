extends SceneTree

# Headless SceneTree CLI entrypoint (avoids GH-#114461 by reading OS.get_cmdline_user_args()
# and avoids Godot 4 _initialize() tick trap via call_deferred("_run_async"))
func _initialize() -> void:
	call_deferred("_run_async")

func _run_async() -> void:
	var t0 := Time.get_ticks_msec()
	var args := OS.get_cmdline_user_args()
	var json_mode := "--json" in args
	var cmd := args[0] if args.size() > 0 else "help"
	var project_root := ProjectSettings.globalize_path("res://")

	var res: GdpmResult
	match cmd:
		"validate":
			var target := project_root.path_join("godot.json")
			res = GdpmManifest.load_from_file(target)
		"list", "inspect":
			var mres := GdpmManifest.load_from_file(project_root.path_join("godot.json"))
			if not mres.ok:
				res = mres
			else:
				var mhash := GdpmManifest.compute_manifest_hash(mres.value)
				res = GdpmResult.success({"name": mres.value.get("name"), "manifest_hash": mhash})
		"help", "--help", "-h":
			print("gdpm 0.1.0 (Pure GDScript Fallback CLI)")
			quit(0)
			return
		_:
			res = GdpmResult.fail("ERR_INVALID_ARGS", 2, "Unknown or unsupported fallback command: " + cmd)

	var dt := Time.get_ticks_msec() - t0
	if json_mode:
		print(JSON.stringify(res.to_envelope(cmd, dt), "", true))
	elif not res.ok:
		printerr("[gdpm ERROR] %s: %s" % [res.error_code, res.message])
	quit(res.exit_code)
