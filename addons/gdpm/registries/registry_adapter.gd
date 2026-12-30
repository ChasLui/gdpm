class_name GdpmRegistryAdapter
extends RefCounted

func get_adapter_id() -> String:
	return "base"

func get_capabilities() -> Dictionary:
	return {
		"supports_semver_list": false,
		"supports_transitive_deps": false,
		"supports_search": false,
		"supports_sha256": false,
		"experimental": false,
	}

static func extract_host_port(url: String) -> String:
	var idx := url.find("://")
	if idx == -1:
		return ""
	var scheme := url.substr(0, idx).to_lower()
	var rest := url.substr(idx + 3)
	var stop := rest.length()
	for delim in ["/", "?", "#"]:
		var pos := rest.find(delim)
		if pos != -1 and pos < stop:
			stop = pos
	var authority := rest.substr(0, stop)
	var at_pos := authority.rfind("@")
	if at_pos != -1:
		authority = authority.substr(at_pos + 1)
	if authority.is_empty():
		return ""
	return scheme + "://" + authority.to_lower()

static func strip_cross_host_auth(headers: PackedStringArray, from_url: String, to_url: String) -> PackedStringArray:
	var from_origin := extract_host_port(from_url)
	var to_origin := extract_host_port(to_url)
	if not from_origin.is_empty() and from_origin == to_origin:
		return headers
	var safe := PackedStringArray()
	for h in headers:
		var low := h.to_lower()
		if low.begins_with("authorization:") or low.begins_with("proxy-authorization:") or low.begins_with("cookie:"):
			continue
		safe.append(h)
	return safe
