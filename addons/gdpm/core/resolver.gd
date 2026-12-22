class_name GdpmResolver
extends RefCounted

# Pure GDScript Flat Single-Version SemVer Resolver (mirrors core_cpp/src/resolver.hpp)
static func select_best_version(
	versions_dict: Dictionary,
	constraints: Array[String],
	host_godot_version: String,
	host_engine_flavor: String,
	locked_ver: String = ""
) -> GdpmResult:
	var best_ver: String = ""
	var best_sv: GdpmSemVer = null
	var best_meta: Dictionary = {}
	for vstr in versions_dict.keys():
		var vmeta: Dictionary = versions_dict[vstr]
		if vmeta.get("yanked", false):
			continue
		var sv := GdpmSemVer.parse(vstr)
		if sv == null:
			continue
		var ok := true
		for rng in constraints:
			if not GdpmSemVer.satisfies(vstr, rng):
				ok = false
				break
		if not ok:
			continue
		var gvr: String = vmeta.get("godot_version", ">=4.7.0 <5.0.0")
		if not GdpmSemVer.satisfies(host_godot_version, gvr):
			continue
		var vf: String = vmeta.get("engine_flavor", "any")
		if vf != "any" and vf != host_engine_flavor:
			return GdpmResult.fail("ERR_ENGINE_FLAVOR_MISMATCH", 3, "Requires engine_flavor=" + vf)
		if not locked_ver.is_empty() and vstr == locked_ver:
			return GdpmResult.success({"version": vstr, "meta": vmeta})
		if best_sv == null or sv.compare(best_sv) > 0:
			best_sv = sv
			best_ver = vstr
			best_meta = vmeta
	if best_sv == null:
		return GdpmResult.fail("ERR_SEMVER_CONFLICT", 3, "No compatible version satisfies constraints: " + str(constraints))
	return GdpmResult.success({"version": best_ver, "meta": best_meta})
