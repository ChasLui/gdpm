class_name GdpmResolver
extends RefCounted

const ResultScript := preload("res://addons/gdpm/core/gdpm_result.gd")
const SemVerScript := preload("res://addons/gdpm/core/semver.gd")

static func select_best_version(
	versions_dict: Dictionary,
	constraints: Array[String],
	host_godot_version: String,
	host_engine_flavor: String,
	locked_ver: String = ""
) -> RefCounted:
	var best_ver: String = ""
	var best_sv: RefCounted = null
	var best_meta: Dictionary = {}
	var saw_constraint_match := false
	var saw_godot_mismatch := false
	var saw_flavor_mismatch := false
	var last_required_flavor := ""
	for raw_vstr in versions_dict.keys():
		var vstr := str(raw_vstr)
		if typeof(versions_dict[raw_vstr]) != TYPE_DICTIONARY:
			continue
		var vmeta: Dictionary = versions_dict[raw_vstr]
		if bool(vmeta.get("yanked", false)):
			continue
		var sv := SemVerScript.parse(vstr)
		if sv == null:
			continue
		var ok := true
		for rng in constraints:
			if not SemVerScript.satisfies(vstr, rng):
				ok = false
				break
		if not ok:
			continue
		saw_constraint_match = true
		var gvr: String = str(vmeta.get("godot_version", ">=4.7.0 <5.0.0"))
		if not SemVerScript.satisfies(host_godot_version, gvr):
			saw_godot_mismatch = true
			continue
		var vf: String = str(vmeta.get("engine_flavor", "any"))
		if vf != "any" and host_engine_flavor != "any" and vf != host_engine_flavor:
			saw_flavor_mismatch = true
			last_required_flavor = vf
			continue
		if not locked_ver.is_empty() and vstr == locked_ver:
			return ResultScript.success({"version": vstr, "meta": vmeta})
		if best_sv == null or sv.compare(best_sv) > 0:
			best_sv = sv
			best_ver = vstr
			best_meta = vmeta
	if best_sv == null:
		if saw_flavor_mismatch:
			return ResultScript.fail("ERR_ENGINE_FLAVOR_MISMATCH", 3, "Requires engine_flavor=" + last_required_flavor)
		if saw_godot_mismatch and saw_constraint_match:
			return ResultScript.fail("ERR_GODOT_VERSION_INCOMPATIBLE", 3, "No matching version supports Godot " + host_godot_version)
		return ResultScript.fail("ERR_SEMVER_CONFLICT", 3, "No compatible version satisfies constraints: " + str(constraints))
	return ResultScript.success({"version": best_ver, "meta": best_meta})
