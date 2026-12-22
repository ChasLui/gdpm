class_name GdpmSemVer
extends RefCounted

var major: int = 0
var minor: int = 0
var patch: int = 0
var prerelease: String = ""

static func _is_digits_only(text: String) -> bool:
	if text.is_empty():
		return false
	for i in range(text.length()):
		var code := text.unicode_at(i)
		if code < 48 or code > 57:
			return false
	return true

static func _is_valid_prerelease_id(ident: String) -> bool:
	if ident.is_empty():
		return false
	for i in range(ident.length()):
		var code := ident.unicode_at(i)
		var is_digit := code >= 48 and code <= 57
		var is_upper := code >= 65 and code <= 90
		var is_lower := code >= 97 and code <= 122
		if not is_digit and not is_upper and not is_lower and code != 45:
			return false
	return true

static func parse(raw: String) -> RefCounted:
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
		if pre.is_empty():
			return null
		for ident in pre.split("."):
			if not _is_valid_prerelease_id(ident):
				return null
		s = s.substr(0, dash_idx)
	var parts := s.split(".")
	if parts.size() < 2 or parts.size() > 3:
		return null
	if not _is_digits_only(parts[0]) or not _is_digits_only(parts[1]):
		return null
	var parsed_patch := 0
	if parts.size() == 3:
		if not _is_digits_only(parts[2]):
			return null
		parsed_patch = int(parts[2])
	var v := new()
	v.major = int(parts[0])
	v.minor = int(parts[1])
	v.patch = parsed_patch
	v.prerelease = pre
	return v

static func _compare_prerelease(left: String, right: String) -> int:
	if left == right:
		return 0
	if left.is_empty():
		return 1
	if right.is_empty():
		return -1
	var left_parts := left.split(".")
	var right_parts := right.split(".")
	var limit := mini(left_parts.size(), right_parts.size())
	for i in range(limit):
		var lp: String = left_parts[i]
		var rp: String = right_parts[i]
		if lp == rp:
			continue
		var l_num := _is_digits_only(lp)
		var r_num := _is_digits_only(rp)
		if l_num and r_num:
			var lv := int(lp)
			var rv := int(rp)
			if lv != rv:
				return -1 if lv < rv else 1
		elif l_num != r_num:
			return -1 if l_num else 1
		else:
			return -1 if lp < rp else 1
	if left_parts.size() != right_parts.size():
		return -1 if left_parts.size() < right_parts.size() else 1
	return 0

func compare(other: RefCounted) -> int:
	if major != other.major:
		return -1 if major < other.major else 1
	if minor != other.minor:
		return -1 if minor < other.minor else 1
	if patch != other.patch:
		return -1 if patch < other.patch else 1
	return _compare_prerelease(prerelease, other.prerelease)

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
					ok = false
					break
				var upper := new()
				if base.major > 0:
					upper.major = base.major + 1
				elif base.minor > 0:
					upper.minor = base.minor + 1
				else:
					upper.patch = base.patch + 1
				if v.compare(upper) >= 0:
					ok = false
					break
			elif tok.begins_with("~"):
				var base := parse(tok.substr(1))
				if base == null or v.compare(base) < 0:
					ok = false
					break
				var upper := new()
				upper.major = base.major
				upper.minor = base.minor + 1
				if v.compare(upper) >= 0:
					ok = false
					break
			elif tok.begins_with(">="):
				var base := parse(tok.substr(2))
				if base == null or v.compare(base) < 0:
					ok = false
					break
			elif tok.begins_with("<="):
				var base := parse(tok.substr(2))
				if base == null or v.compare(base) > 0:
					ok = false
					break
			elif tok.begins_with(">"):
				var base := parse(tok.substr(1))
				if base == null or v.compare(base) <= 0:
					ok = false
					break
			elif tok.begins_with("<"):
				var base := parse(tok.substr(1))
				if base == null or v.compare(base) >= 0:
					ok = false
					break
			else:
				var base := parse(tok.trim_prefix("="))
				if base == null or v.compare(base) != 0:
					ok = false
					break
		if ok:
			return true
	return false
