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

static func _is_valid_ident(ident: String, reject_leading_zero_num: bool) -> bool:
	if ident.is_empty():
		return false
	var all_digits := true
	for i in range(ident.length()):
		var code := ident.unicode_at(i)
		var is_digit := code >= 48 and code <= 57
		var is_upper := code >= 65 and code <= 90
		var is_lower := code >= 97 and code <= 122
		if not is_digit and not is_upper and not is_lower and code != 45:
			return false
		if not is_digit:
			all_digits = false
	if reject_leading_zero_num and all_digits and ident.length() > 1 and ident[0] == "0":
		return false
	return true

static func _is_valid_num_part(part: String) -> bool:
	if not _is_digits_only(part):
		return false
	if part.length() > 1 and part[0] == "0":
		return false
	return true

static func _parse_nonneg_i64(part: String) -> int:
	if not _is_valid_num_part(part):
		return -1
	if part.length() > 19:
		return -1
	if part.length() == 19 and part > "9223372036854775807":
		return -1
	return int(part)

static func _parse_partial(raw: String) -> RefCounted:
	var s := raw.strip_edges()
	if s.begins_with("v") or s.begins_with("V"):
		s = s.substr(1)
	var parts := s.split(".")
	if parts.size() < 1 or parts.size() > 3:
		return null
	var maj := _parse_nonneg_i64(parts[0])
	if maj < 0:
		return null
	var min_v := 0
	var pat_v := 0
	if parts.size() >= 2:
		min_v = _parse_nonneg_i64(parts[1])
		if min_v < 0:
			return null
	if parts.size() == 3:
		pat_v = _parse_nonneg_i64(parts[2])
		if pat_v < 0:
			return null
	var v := new()
	v.major = maj
	v.minor = min_v
	v.patch = pat_v
	v.prerelease = ""
	return v

static func parse(raw: String) -> RefCounted:
	var s := raw.strip_edges()
	if s.begins_with("v") or s.begins_with("V"):
		s = s.substr(1)
	var plus_idx := s.find("+")
	if plus_idx != -1:
		var build := s.substr(plus_idx + 1)
		if build.is_empty():
			return null
		for bident in build.split("."):
			if not _is_valid_ident(bident, false):
				return null
		s = s.substr(0, plus_idx)
	var pre := ""
	var dash_idx := s.find("-")
	if dash_idx != -1:
		pre = s.substr(dash_idx + 1)
		if pre.is_empty():
			return null
		for ident in pre.split("."):
			if not _is_valid_ident(ident, true):
				return null
		s = s.substr(0, dash_idx)
	var parts := s.split(".")
	if parts.size() < 2 or parts.size() > 3:
		return null
	var parsed_major := _parse_nonneg_i64(parts[0])
	var parsed_minor := _parse_nonneg_i64(parts[1])
	if parsed_major < 0 or parsed_minor < 0:
		return null
	var parsed_patch := 0
	if parts.size() == 3:
		parsed_patch = _parse_nonneg_i64(parts[2])
		if parsed_patch < 0:
			return null
	var v := new()
	v.major = parsed_major
	v.minor = parsed_minor
	v.patch = parsed_patch
	v.prerelease = pre
	return v

static func _compare_numeric_strings(left: String, right: String) -> int:
	var a := left.lstrip("0")
	var b := right.lstrip("0")
	if a.is_empty():
		a = "0"
	if b.is_empty():
		b = "0"
	if a.length() != b.length():
		return -1 if a.length() < b.length() else 1
	if a == b:
		return 0
	return -1 if a < b else 1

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
			var cmp := _compare_numeric_strings(lp, rp)
			if cmp != 0:
				return cmp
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

static func _split_ws(text: String) -> Array[String]:
	var normalized := text.replace("\t", " ")
	var out: Array[String] = []
	for tok in normalized.split(" ", false):
		if not tok.is_empty():
			out.append(tok)
	return out

static func satisfies(ver_str: String, range_expr: String) -> bool:
	var v := parse(ver_str)
	if v == null:
		return false
	if range_expr.strip_edges().is_empty():
		return false
	for raw_clause in range_expr.split("||"):
		var normalized_clause := raw_clause.replace(",", " ").strip_edges()
		var tokens := _split_ws(normalized_clause)
		if tokens.is_empty():
			return false
		var ok := true
		var has_wildcard := false
		var has_matching_pre := false
		var i := 0
		while i < tokens.size():
			var tok := tokens[i]
			if tok == "^" or tok == "~" or tok == ">=" or tok == "<=" or tok == ">" or tok == "<" or tok == "=" or tok == "==":
				if i + 1 >= tokens.size():
					ok = false
					break
				tok = tok + tokens[i + 1]
				i += 1
			i += 1
			if tok == "*" or tok == "latest" or tok == "x" or tok == "X":
				has_wildcard = true
				continue
			if tok.begins_with("^"):
				var base := parse(tok.substr(1))
				if base == null:
					base = _parse_partial(tok.substr(1))
				if base == null or v.compare(base) < 0:
					ok = false
					break
				if not base.prerelease.is_empty() and base.major == v.major and base.minor == v.minor and base.patch == v.patch:
					has_matching_pre = true
				var upper := new()
				upper.prerelease = "0"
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
				if base == null:
					base = _parse_partial(tok.substr(1))
				if base == null or v.compare(base) < 0:
					ok = false
					break
				if not base.prerelease.is_empty() and base.major == v.major and base.minor == v.minor and base.patch == v.patch:
					has_matching_pre = true
				var upper := new()
				upper.major = base.major
				upper.minor = base.minor + 1
				upper.prerelease = "0"
				if v.compare(upper) >= 0:
					ok = false
					break
			elif tok.begins_with(">="):
				var base := parse(tok.substr(2))
				if base == null:
					base = _parse_partial(tok.substr(2))
				if base == null or v.compare(base) < 0:
					ok = false
					break
				if not base.prerelease.is_empty() and base.major == v.major and base.minor == v.minor and base.patch == v.patch:
					has_matching_pre = true
			elif tok.begins_with("<="):
				var base := parse(tok.substr(2))
				if base == null:
					base = _parse_partial(tok.substr(2))
				if base == null or v.compare(base) > 0:
					ok = false
					break
				if not base.prerelease.is_empty() and base.major == v.major and base.minor == v.minor and base.patch == v.patch:
					has_matching_pre = true
			elif tok.begins_with(">"):
				var base := parse(tok.substr(1))
				if base == null:
					base = _parse_partial(tok.substr(1))
				if base == null or v.compare(base) <= 0:
					ok = false
					break
				if not base.prerelease.is_empty() and base.major == v.major and base.minor == v.minor and base.patch == v.patch:
					has_matching_pre = true
			elif tok.begins_with("<"):
				var base := parse(tok.substr(1))
				if base == null:
					base = _parse_partial(tok.substr(1))
				if base == null or v.compare(base) >= 0:
					ok = false
					break
				if not base.prerelease.is_empty() and base.major == v.major and base.minor == v.minor and base.patch == v.patch:
					has_matching_pre = true
			else:
				var cleaned := tok.trim_prefix("==").trim_prefix("=")
				var parts := cleaned.split(".")
				if parts.size() >= 2 and (parts[1] == "x" or parts[1] == "X" or parts[1] == "*"):
					var maj_x := _parse_nonneg_i64(parts[0].trim_prefix("v").trim_prefix("V"))
					if maj_x < 0 or v.major != maj_x:
						ok = false
						break
					continue
				if parts.size() == 3 and (parts[2] == "x" or parts[2] == "X" or parts[2] == "*"):
					var maj_p := _parse_nonneg_i64(parts[0].trim_prefix("v").trim_prefix("V"))
					var min_p := _parse_nonneg_i64(parts[1])
					if maj_p < 0 or min_p < 0 or v.major != maj_p or v.minor != min_p:
						ok = false
						break
					continue
				var base := parse(cleaned)
				if base == null or v.compare(base) != 0:
					ok = false
					break
				if not base.prerelease.is_empty() and base.major == v.major and base.minor == v.minor and base.patch == v.patch:
					has_matching_pre = true
		if ok and (v.prerelease.is_empty() or has_wildcard or has_matching_pre):
			return true
	return false
