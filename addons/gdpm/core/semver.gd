class_name GdpmSemVer
extends RefCounted

var major: int = 0
var minor: int = 0
var patch: int = 0
var prerelease: String = ""

static func parse(raw: String) -> GdpmSemVer:
	var s := raw.strip_edges()
	if s.begins_with("v") or s.begins_with("V"):
		s = s.substr(1)
	var plus_idx := s.find("+")
	if plus_idx != -1:
		s = s.substr(0, plus_idx)
	var pre := ""
	var dash_idx := s.find("-")
	if dash_idx != -1:
		pre = s.substr(dash_idx + 1)
		s = s.substr(0, dash_idx)
	var parts := s.split(".")
	if parts.size() < 2 or parts.size() > 3:
		return null
	if not parts[0].is_valid_int() or not parts[1].is_valid_int():
		return null
	var v := GdpmSemVer.new()
	v.major = int(parts[0])
	v.minor = int(parts[1])
	v.patch = int(parts[2]) if parts.size() == 3 and parts[2].is_valid_int() else 0
	v.prerelease = pre
	return v

func compare(other: GdpmSemVer) -> int:
	if major != other.major:
		return -1 if major < other.major else 1
	if minor != other.minor:
		return -1 if minor < other.minor else 1
	if patch != other.patch:
		return -1 if patch < other.patch else 1
	if prerelease.is_empty() and other.prerelease.is_empty():
		return 0
	if prerelease.is_empty():
		return 1
	if other.prerelease.is_empty():
		return -1
	return -1 if prerelease < other.prerelease else (1 if prerelease > other.prerelease else 0)

static func satisfies(ver_str: String, range_expr: String) -> bool:
	var v := parse(ver_str)
	if v == null:
		return false
	for clause in range_expr.split("||"):
		var ok := true
		for tok in clause.strip_edges().split(" ", false):
			if tok == "*" or tok == "latest":
				continue
			elif tok.begins_with("^"):
				var base := parse(tok.substr(1))
				if base == null or v.compare(base) < 0:
					ok = false; break
				var upper := GdpmSemVer.new()
				if base.major > 0:
					upper.major = base.major + 1
				elif base.minor > 0:
					upper.minor = base.minor + 1
				else:
					upper.patch = base.patch + 1
				if v.compare(upper) >= 0:
					ok = false; break
			elif tok.begins_with("~"):
				var base := parse(tok.substr(1))
				if base == null or v.compare(base) < 0:
					ok = false; break
				var upper := GdpmSemVer.new()
				upper.major = base.major
				upper.minor = base.minor + 1
				if v.compare(upper) >= 0:
					ok = false; break
			elif tok.begins_with(">="):
				var base := parse(tok.substr(2))
				if base == null or v.compare(base) < 0:
					ok = false; break
			elif tok.begins_with("<="):
				var base := parse(tok.substr(2))
				if base == null or v.compare(base) > 0:
					ok = false; break
			elif tok.begins_with(">"):
				var base := parse(tok.substr(1))
				if base == null or v.compare(base) <= 0:
					ok = false; break
			elif tok.begins_with("<"):
				var base := parse(tok.substr(1))
				if base == null or v.compare(base) >= 0:
					ok = false; break
			else:
				var base := parse(tok.trim_prefix("="))
				if base == null or v.compare(base) != 0:
					ok = false; break
		if ok:
			return true
	return false
