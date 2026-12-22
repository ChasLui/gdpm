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
	for vstr in versions_dict.keys():
		var vmeta: Dictionary = versions_dict[vstr]
		if vmeta.get("yanked", false):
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
		var gvr: String = vmeta.get("godot_version", ">=4.7.0 <5.0.0")
		if not SemVerScript.satisfies(host_godot_version, gvr):
			continue
		var vf: String = vmeta.get("engine_flavor", "any")
		if vf != "any" and vf != host_engine_flavor:
			return ResultScript.fail("ERR_ENGINE_FLAVOR_MISMATCH", 3, "Requires engine_flavor=" + vf)
		if not locked_ver.is_empty() and vstr == locked_ver:
			return ResultScript.success({"version": vstr, "meta": vmeta})
		if best_sv == null or sv.compare(best_sv) > 0:
			best_sv = sv
			best_ver = vstr
			best_meta = vmeta
	if best_sv == null:
		return ResultScript.fail("ERR_SEMVER_CONFLICT", 3, "No compatible version satisfies constraints: " + str(constraints))
	return ResultScript.success({"version": best_ver, "meta": best_meta})
