class_name GdpmRegistryAdapter
extends RefCounted

# Base contract for all 4 registry adapters (registry, github, assetlib, asset_store)
# Enforces max_redirects = 0 on authenticated requests to strip Authorization/Cookie across hosts (SEC-05).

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
	var rest := url.substr(idx + 3)
	var slash := rest.find("/")
	return rest if slash == -1 else rest.substr(0, slash)

static func strip_cross_host_auth(headers: PackedStringArray, from_url: String, to_url: String) -> PackedStringArray:
	if extract_host_port(from_url) == extract_host_port(to_url):
		return headers
	var safe := PackedStringArray()
	for h in headers:
		var low := h.to_lower()
		if low.begins_with("authorization:") or low.begins_with("cookie:"):
			continue
		safe.append(h)
	return safe
