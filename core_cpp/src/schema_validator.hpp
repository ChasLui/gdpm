#pragma once
#include "agent_support.hpp"
#include "json_util.hpp"
#include "semver.hpp"
#include "zip_guard.hpp"
#include <cctype>
#include <set>
#include <string>
#include <vector>

namespace gdpm {

struct SchemaViolation {
    std::string pointer;
    std::string keyword;
    std::string message;
};

inline std::string json_pointer_escape(const std::string& segment) {
    std::string out;
    out.reserve(segment.size());
    for (char ch : segment) {
        if (ch == '~') out += "~0";
        else if (ch == '/') out += "~1";
        else out.push_back(ch);
    }
    return out;
}

inline bool is_safe_http_or_file_url(const std::string& url, bool allow_file = true) {
    if (url.empty() || url.find('\0') != std::string::npos || url.find('@') != std::string::npos) return false;
    bool ok_scheme = url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0 ||
                     (allow_file && url.rfind("file://", 0) == 0);
    if (!ok_scheme) return false;
    auto sep = url.find("://");
    if (sep == std::string::npos || sep + 3 >= url.size()) return false;
    for (unsigned char ch : url) {
        if (ch <= 0x20 || ch == 0x7F) return false;
    }
    return true;
}

inline bool is_safe_https_url(const std::string& url) {
    if (url.rfind("https://", 0) != 0 || url.size() <= 8) return false;
    if (url.find('\0') != std::string::npos) return false;
    for (unsigned char ch : url) {
        if (ch <= 0x20 || ch == 0x7F) return false;
    }
    return true;
}

inline bool is_valid_iso8601_datetime(const std::string& text) {
    if (text.size() < 20) return false;
    auto is_dig = [](char c) { return c >= '0' && c <= '9'; };
    for (size_t idx : {0u, 1u, 2u, 3u, 5u, 6u, 8u, 9u, 11u, 12u, 14u, 15u, 17u, 18u}) {
        if (!is_dig(text[idx])) return false;
    }
    if (text[4] != '-' || text[7] != '-' || (text[10] != 'T' && text[10] != 't') ||
        text[13] != ':' || text[16] != ':') return false;
    return true;
}

inline bool is_valid_registry_or_download_url(const std::string& url) {
    if (url.empty() || url.find('\0') != std::string::npos) return false;
    for (unsigned char ch : url) {
        if (ch <= 0x1F || ch == 0x7F) return false;
    }
    return true;
}

inline bool is_safe_res_install_root(const std::string& install_root) {
    if (install_root.rfind("res://", 0) != 0) return false;
    std::string rest = install_root.substr(6);
    if (rest.empty()) return false;
    if (rest[0] == '/' || rest[0] == '\\') return false;
    std::string err;
    return validate_safe_rel_path(rest, err);
}

inline bool is_valid_pkg_id(const std::string& text) {
    if (text.empty() || text.size() > 64) return false;
    if (!((text[0] >= 'a' && text[0] <= 'z') || (text[0] >= '0' && text[0] <= '9'))) return false;
    for (char ch : text) {
        if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-')) return false;
    }
    return true;
}

inline bool is_hex64(const std::string& text) {
    if (text.size() != 64) return false;
    for (char ch : text) {
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) return false;
    }
    return true;
}

inline bool is_prefixed_sha256(const std::string& text) {
    return text.rfind("sha256:", 0) == 0 && is_hex64(text.substr(7));
}

inline bool is_valid_github_repo(const std::string& repo) {
    auto slash = repo.find('/');
    if (slash == std::string::npos || slash == 0 || slash + 1 >= repo.size()) return false;
    if (repo.find('/', slash + 1) != std::string::npos) return false;
    if (repo.find("..") != std::string::npos) return false;
    for (char ch : repo) {
        if (ch == '/') continue;
        unsigned char uch = static_cast<unsigned char>(ch);
        if (!std::isalnum(uch) && ch != '_' && ch != '.' && ch != '-') return false;
    }
    return true;
}

inline bool is_digits_only_string(const std::string& text) {
    if (text.empty()) return false;
    for (unsigned char ch : text) {
        if (!std::isdigit(ch)) return false;
    }
    return true;
}

inline bool is_safe_exclude_pattern(const std::string& pattern) {
    if (pattern.empty()) return false;
    if (pattern[0] == '/' || pattern[0] == '\\') return false;
    if (pattern.find('\\') != std::string::npos) return false;
    if (pattern.find('\0') != std::string::npos) return false;
    size_t pos = 0;
    while (pos <= pattern.size()) {
        auto slash = pattern.find('/', pos);
        std::string segment = (slash == std::string::npos) ? pattern.substr(pos) : pattern.substr(pos, slash - pos);
        if (segment == "..") return false;
        if (slash == std::string::npos) break;
        pos = slash + 1;
    }
    return true;
}

inline void validate_dep_spec(
    const JsonValue& spec,
    const std::string& pointer,
    std::vector<SchemaViolation>& violations
) {
    if (!spec.is_object()) {
        violations.push_back({pointer, "type", "Dependency spec must be an object"});
        return;
    }
    static const std::set<std::string> kAllowedDepKeys = {
        "source", "repo", "registry", "version", "asset_id", "store_url",
        "subfolder", "exclude", "auto_enable", "path", "link"
    };
    for (const auto& [dep_key, _] : spec.as_object()) {
        if (!kAllowedDepKeys.count(dep_key)) {
            violations.push_back({pointer + "/" + dep_key, "additionalProperties", "Unknown property '" + dep_key + "'"});
        }
    }
    if (spec.contains("auto_enable") && !spec.at_or_null("auto_enable").is_bool()) {
        violations.push_back({pointer + "/auto_enable", "type", "auto_enable must be a boolean"});
    }
    if (spec.contains("link") && !spec.at_or_null("link").is_bool()) {
        violations.push_back({pointer + "/link", "type", "link must be a boolean"});
    }
    if (spec.contains("exclude")) {
        const auto& exclude_val = spec.at_or_null("exclude");
        if (!exclude_val.is_array()) {
            violations.push_back({pointer + "/exclude", "type", "exclude must be an array of strings"});
        } else {
            for (size_t idx = 0; idx < exclude_val.as_array().size(); ++idx) {
                const auto& item = exclude_val.as_array()[idx];
                if (!item.is_string() || !is_safe_exclude_pattern(item.as_string())) {
                    violations.push_back({pointer + "/exclude/" + std::to_string(idx), "pattern", "exclude pattern must be a safe non-empty relative pattern"});
                }
            }
        }
    }
    if (spec.contains("subfolder")) {
        if (!spec.at_or_null("subfolder").is_string()) {
            violations.push_back({pointer + "/subfolder", "type", "subfolder must be a string"});
        } else {
            std::string subfolder = spec.get_string("subfolder");
            std::string path_err;
            if (!subfolder.empty() && !validate_safe_rel_path(subfolder, path_err)) {
                violations.push_back({pointer + "/subfolder", "pattern", path_err});
            }
        }
    }
    if (spec.contains("source") && !spec.at_or_null("source").is_string()) {
        violations.push_back({pointer + "/source", "type", "source must be a string"});
        return;
    }
    std::string source = spec.get_string("source", "registry");
    auto forbid = [&](const std::vector<const char*>& forbidden_keys) {
        for (const char* key : forbidden_keys) {
            if (spec.contains(key)) {
                violations.push_back({pointer + "/" + key, "not", std::string(key) + " is forbidden for source '" + source + "'"});
            }
        }
    };
    if (source == "github") {
        forbid({"path", "registry", "asset_id", "store_url"});
        if (!spec.contains("repo") || !spec.at_or_null("repo").is_string()) {
            violations.push_back({pointer, "required", "Missing required property 'repo' for source 'github'"});
        } else if (!is_valid_github_repo(spec.get_string("repo"))) {
            violations.push_back({pointer + "/repo", "pattern", "repo must match owner/repo"});
        }
        if (!spec.contains("version") || !spec.at_or_null("version").is_string()) {
            violations.push_back({pointer, "required", "Missing required property 'version' for source 'github'"});
        } else if (!SemVerRange::parse(spec.get_string("version"))) {
            violations.push_back({pointer + "/version", "pattern", "Invalid SemVer range"});
        }
    } else if (source == "local") {
        forbid({"repo", "registry", "version", "asset_id", "store_url", "subfolder", "exclude"});
        if (!spec.contains("path") || !spec.at_or_null("path").is_string() || spec.get_string("path").empty()) {
            violations.push_back({pointer, "required", "Missing required property 'path' for source 'local'"});
        }
    } else if (source == "registry") {
        forbid({"repo", "path", "asset_id", "store_url"});
        if (!spec.contains("version") || !spec.at_or_null("version").is_string()) {
            violations.push_back({pointer, "required", "Missing required property 'version' for source 'registry'"});
        } else if (!SemVerRange::parse(spec.get_string("version"))) {
            violations.push_back({pointer + "/version", "pattern", "Invalid SemVer range"});
        }
        if (spec.contains("registry") && (!spec.at_or_null("registry").is_string() || spec.get_string("registry").empty())) {
            violations.push_back({pointer + "/registry", "type", "registry must be a non-empty string"});
        }
    } else if (source == "assetlib") {
        forbid({"repo", "registry", "path", "store_url"});
        if (!spec.contains("asset_id") || !spec.at_or_null("asset_id").is_string() || !is_digits_only_string(spec.get_string("asset_id"))) {
            violations.push_back({pointer, "required", "assetlib requires numeric string 'asset_id'"});
        }
        if (!spec.contains("version") || !spec.at_or_null("version").is_string() || spec.get_string("version").empty()) {
            violations.push_back({pointer, "required", "assetlib requires non-empty string 'version'"});
        }
    } else if (source == "asset_store") {
        forbid({"repo", "path", "asset_id"});
        if (!spec.contains("store_url") || !spec.at_or_null("store_url").is_string() ||
            !is_safe_https_url(spec.get_string("store_url"))) {
            violations.push_back({pointer, "required", "asset_store requires https:// 'store_url'"});
        }
        if (!spec.contains("version") || !spec.at_or_null("version").is_string()) {
            violations.push_back({pointer, "required", "asset_store requires 'version'"});
        } else if (!SemVerRange::parse(spec.get_string("version"))) {
            violations.push_back({pointer + "/version", "pattern", "Invalid SemVer range"});
        }
        if (spec.contains("registry") && (!spec.at_or_null("registry").is_string() || spec.get_string("registry").empty())) {
            violations.push_back({pointer + "/registry", "type", "registry must be a non-empty string"});
        }
    } else {
        violations.push_back({pointer + "/source", "enum", "Unknown dependency source '" + source + "'"});
    }
}

inline std::vector<SchemaViolation> validate_godot_manifest(const JsonValue& doc) {
    std::vector<SchemaViolation> violations;
    if (!doc.is_object()) {
        violations.push_back({"", "type", "Root must be a JSON object"});
        return violations;
    }
    static const std::set<std::string> kAllowedTop = {
        "$schema", "name", "version", "godot_version", "engine_flavor", "runtime",
        "install_root", "cache_dir", "store_dir", "import_method", "registries",
        "dependencies", "dev_dependencies", "overrides", "bin", "requires_editor",
        "executable_paths", "resource_pack", "x_metadata"
    };
    for (const auto& [key, _] : doc.as_object()) {
        if (!kAllowedTop.count(key)) {
            violations.push_back({"/" + key, "additionalProperties", "Unknown property '" + key + "'"});
        }
    }
    if (doc.contains("$schema") && (!doc.at_or_null("$schema").is_string() || doc.get_string("$schema").empty())) {
        violations.push_back({"/$schema", "type", "$schema must be a non-empty string"});
    }
    if (!doc.contains("name") || !doc.at_or_null("name").is_string()) {
        violations.push_back({"/name", "required", "Missing required string property 'name'"});
    } else if (!is_valid_pkg_id(doc.get_string("name"))) {
        violations.push_back({"/name", "pattern", "Invalid package name (must match ^[a-z0-9][a-z0-9_-]{0,63}$)"});
    }
    if (!doc.contains("version") || !doc.at_or_null("version").is_string()) {
        violations.push_back({"/version", "required", "Missing required string property 'version'"});
    } else if (!SemVer::parse(doc.get_string("version"))) {
        violations.push_back({"/version", "pattern", "Invalid SemVer 2.0.0 version string"});
    }
    if (doc.contains("godot_version")) {
        if (!doc.at_or_null("godot_version").is_string() || !SemVerRange::parse(doc.get_string("godot_version"))) {
            violations.push_back({"/godot_version", "pattern", "godot_version must be a valid SemVer range string"});
        }
    }
    if (doc.contains("engine_flavor")) {
        auto flavor = doc.get_string("engine_flavor");
        if (!doc.at_or_null("engine_flavor").is_string() ||
            (flavor != "any" && flavor != "standard" && flavor != "mono")) {
            violations.push_back({"/engine_flavor", "enum", "engine_flavor must be one of: any, standard, mono"});
        }
    }
    if (doc.contains("runtime")) {
        auto runtime = doc.get_string("runtime");
        if (!doc.at_or_null("runtime").is_string() ||
            (runtime != "gdscript" && runtime != "csharp" && runtime != "cpp" && runtime != "wasm" && runtime != "hybrid")) {
            violations.push_back({"/runtime", "enum", "runtime must be one of: gdscript, csharp, cpp, wasm, hybrid"});
        }
    }
    if (doc.contains("import_method")) {
        auto method = doc.get_string("import_method");
        if (!doc.at_or_null("import_method").is_string() ||
            (method != "auto" && method != "clone" && method != "hardlink" && method != "copy" && method != "virtual_link")) {
            violations.push_back({"/import_method", "enum", "Invalid import_method"});
        }
    }
    if (doc.contains("install_root")) {
        if (!doc.at_or_null("install_root").is_string()) {
            violations.push_back({"/install_root", "type", "install_root must be a string"});
        } else {
            auto install_root = doc.get_string("install_root");
            if (!is_safe_res_install_root(install_root)) {
                violations.push_back({"/install_root", "pattern", "install_root must be a safe relative res:// path"});
            }
        }
    }
    if (doc.contains("cache_dir") && !doc.at_or_null("cache_dir").is_string()) {
        violations.push_back({"/cache_dir", "type", "cache_dir must be a string"});
    }
    if (doc.contains("store_dir") && !doc.at_or_null("store_dir").is_string()) {
        violations.push_back({"/store_dir", "type", "store_dir must be a string"});
    }
    if (doc.contains("requires_editor") && !doc.at_or_null("requires_editor").is_bool()) {
        violations.push_back({"/requires_editor", "type", "requires_editor must be a boolean"});
    }
    if (doc.contains("x_metadata") && !doc.at_or_null("x_metadata").is_object()) {
        violations.push_back({"/x_metadata", "type", "x_metadata must be an object"});
    }
    if (doc.contains("bin")) {
        const auto& bin_val = doc.at_or_null("bin");
        if (!bin_val.is_object()) {
            violations.push_back({"/bin", "type", "bin must be an object"});
        } else {
            for (const auto& [bin_name, bin_path] : bin_val.as_object()) {
                std::string ptr = "/bin/" + json_pointer_escape(bin_name);
                if (bin_name.empty()) {
                    violations.push_back({ptr, "propertyNames", "bin entry name must not be empty"});
                }
                if (!bin_path.is_string()) {
                    violations.push_back({ptr, "type", "bin path must be a string"});
                } else {
                    std::string path_err;
                    if (!validate_safe_rel_path(bin_path.as_string(), path_err, false)) {
                        violations.push_back({ptr, "pattern", path_err});
                    }
                }
            }
        }
    }
    if (doc.contains("executable_paths")) {
        const auto& exec_val = doc.at_or_null("executable_paths");
        if (!exec_val.is_array()) {
            violations.push_back({"/executable_paths", "type", "executable_paths must be an array"});
        } else {
            for (size_t idx = 0; idx < exec_val.as_array().size(); ++idx) {
                const auto& item = exec_val.as_array()[idx];
                std::string ptr = "/executable_paths/" + std::to_string(idx);
                if (!item.is_string()) {
                    violations.push_back({ptr, "type", "executable_paths item must be a string"});
                } else {
                    std::string path_err;
                    if (!validate_safe_rel_path(item.as_string(), path_err, false)) {
                        violations.push_back({ptr, "pattern", path_err});
                    }
                }
            }
        }
    }
    if (doc.contains("resource_pack")) {
        if (!doc.at_or_null("resource_pack").is_string()) {
            violations.push_back({"/resource_pack", "type", "resource_pack must be a string"});
        } else {
            std::string pack_path = doc.get_string("resource_pack");
            std::string path_err;
            if (!pack_path.empty() && !validate_safe_rel_path(pack_path, path_err, false)) {
                violations.push_back({"/resource_pack", "pattern", path_err});
            }
        }
    }
    if (doc.contains("registries")) {
        if (!doc.at_or_null("registries").is_object()) {
            violations.push_back({"/registries", "type", "registries must be an object"});
        } else {
            for (const auto& [alias, url_val] : doc.at_or_null("registries").as_object()) {
                std::string ptr = "/registries/" + json_pointer_escape(alias);
                if (!url_val.is_string()) {
                    violations.push_back({ptr, "type", "Registry URL must be string"});
                } else {
                    const auto& url = url_val.as_string();
                    if (!is_safe_http_or_file_url(url, true)) {
                        violations.push_back({ptr, "pattern", "Registry URL must be http(s):// or file:// without embedded credentials or whitespace"});
                    }
                }
            }
        }
    }

    auto check_dep_map = [&](const std::string& field) {
        if (!doc.contains(field)) return;
        const auto& dep_map = doc.at_or_null(field);
        if (!dep_map.is_object()) {
            violations.push_back({"/" + field, "type", field + " must be an object"});
            return;
        }
        std::set<std::string> lower_names;
        for (const auto& [pkg_id, spec] : dep_map.as_object()) {
            std::string ptr = "/" + field + "/" + json_pointer_escape(pkg_id);
            if (!is_valid_pkg_id(pkg_id)) {
                violations.push_back({ptr, "propertyNames", "Invalid dependency package ID '" + pkg_id + "'"});
            }
            if (!lower_names.insert(to_lower_ascii(pkg_id)).second) {
                violations.push_back({ptr, "caseCollision", "Case-insensitive duplicate package ID '" + pkg_id + "'"});
            }
            validate_dep_spec(spec, ptr, violations);
        }
    };
    check_dep_map("dependencies");
    check_dep_map("dev_dependencies");

    if (doc.contains("overrides")) {
        const auto& overrides = doc.at_or_null("overrides");
        if (!overrides.is_object()) {
            violations.push_back({"/overrides", "type", "overrides must be an object"});
        } else {
            for (const auto& [pkg_id, override_val] : overrides.as_object()) {
                std::string ptr = "/overrides/" + json_pointer_escape(pkg_id);
                if (!is_valid_pkg_id(pkg_id)) {
                    violations.push_back({ptr, "propertyNames", "Invalid override package ID '" + pkg_id + "'"});
                }
                if (override_val.is_string()) {
                    if (!SemVerRange::parse(override_val.as_string())) {
                        violations.push_back({ptr, "pattern", "Override version range is invalid"});
                    }
                } else if (override_val.is_object()) {
                    validate_dep_spec(override_val, ptr, violations);
                } else {
                    violations.push_back({ptr, "oneOf", "Override must be a SemVer range string or DepSpec object"});
                }
            }
        }
    }

    if (doc.contains("dependencies") && doc.contains("dev_dependencies") &&
        doc.at_or_null("dependencies").is_object() && doc.at_or_null("dev_dependencies").is_object()) {
        for (const auto& [pkg_id, _] : doc.at_or_null("dependencies").as_object()) {
            if (doc.at_or_null("dev_dependencies").contains(pkg_id)) {
                violations.push_back({"/dev_dependencies/" + pkg_id, "duplicateDependency",
                                      "Package '" + pkg_id + "' cannot appear in both dependencies and dev_dependencies"});
            }
        }
    }
    return violations;
}

inline std::vector<SchemaViolation> validate_godot_lockfile(const JsonValue& doc) {
    std::vector<SchemaViolation> violations;
    if (!doc.is_object()) {
        violations.push_back({"", "type", "Lockfile root must be an object"});
        return violations;
    }
    static const std::set<std::string> kAllowedRoot = {
        "lockfile_version", "gdpm_version", "godot_version_constraint",
        "manifest_hash", "root_dependencies", "packages"
    };
    for (const auto& [key, _] : doc.as_object()) {
        if (!kAllowedRoot.count(key)) {
            violations.push_back({"/" + json_pointer_escape(key), "additionalProperties", "Unknown lockfile property '" + key + "'"});
        }
    }
    if (!doc.contains("lockfile_version") || !doc.at_or_null("lockfile_version").is_exact_integer() || doc.get_int("lockfile_version") != 1) {
        violations.push_back({"/lockfile_version", "const", "lockfile_version must be integer 1"});
    }
    if (!doc.contains("gdpm_version") || !doc.at_or_null("gdpm_version").is_string() || doc.get_string("gdpm_version").empty()) {
        violations.push_back({"/gdpm_version", "required", "Missing required string property 'gdpm_version'"});
    }
    if (!doc.contains("godot_version_constraint") || !doc.at_or_null("godot_version_constraint").is_string() ||
        doc.get_string("godot_version_constraint").empty()) {
        violations.push_back({"/godot_version_constraint", "required", "Missing required string property 'godot_version_constraint'"});
    }
    if (!is_prefixed_sha256(doc.get_string("manifest_hash"))) {
        violations.push_back({"/manifest_hash", "pattern", "manifest_hash must match ^sha256:[0-9a-f]{64}$"});
    }
    if (!doc.contains("root_dependencies") || !doc.at_or_null("root_dependencies").is_object()) {
        violations.push_back({"/root_dependencies", "required", "Missing root_dependencies object"});
    } else {
        for (const auto& [key, val] : doc.at_or_null("root_dependencies").as_object()) {
            if (!val.is_string()) {
                violations.push_back({"/root_dependencies/" + json_pointer_escape(key), "type", "root_dependencies value must be string"});
            }
        }
    }
    if (!doc.contains("packages") || !doc.at_or_null("packages").is_object()) {
        violations.push_back({"/packages", "required", "Missing packages object"});
    } else {
        static const std::set<std::string> kAllowedPkgKeys = {
            "source", "version", "local_path", "link", "auto_enable", "dev", "overridden",
            "requires_editor", "godot_version", "bin", "dependencies", "resolved_from",
            "download", "extraction", "files"
        };
        static const std::set<std::string> kAllowedDlKeys = {"url", "archive_sha256"};
        static const std::set<std::string> kAllowedExtKeys = {"strip_single_root", "subfolder", "exclude", "executable_paths"};
        static const std::set<std::string> kAllowedFileKeys = {"sha256", "size", "executable"};
        for (const auto& [pkg_id, entry] : doc.at_or_null("packages").as_object()) {
            std::string ptr = "/packages/" + json_pointer_escape(pkg_id);
            if (!is_valid_pkg_id(pkg_id)) {
                violations.push_back({ptr, "propertyNames", "Invalid package ID '" + pkg_id + "'"});
            }
            if (!entry.is_object()) {
                violations.push_back({ptr, "type", "Locked package entry must be an object"});
                continue;
            }
            for (const auto& [pk, _] : entry.as_object()) {
                if (!kAllowedPkgKeys.count(pk)) {
                    violations.push_back({ptr + "/" + json_pointer_escape(pk), "additionalProperties", "Unknown locked package property '" + pk + "'"});
                }
            }
            std::string source = entry.get_string("source");
            if (source != "registry" && source != "github" && source != "local" && source != "assetlib" && source != "asset_store") {
                violations.push_back({ptr + "/source", "enum", "Invalid locked package source '" + source + "'"});
            }
            if (!entry.contains("version") || !entry.at_or_null("version").is_string() || entry.get_string("version").empty()) {
                violations.push_back({ptr + "/version", "required", "Missing required string property 'version'"});
            }
            for (const char* bkey : {"link", "auto_enable", "dev", "overridden", "requires_editor"}) {
                if (entry.contains(bkey) && !entry.at_or_null(bkey).is_bool()) {
                    violations.push_back({ptr + "/" + bkey, "type", std::string(bkey) + " must be a boolean"});
                }
            }
            if (entry.contains("local_path") && (!entry.at_or_null("local_path").is_string() ||
                entry.get_string("local_path").find('\0') != std::string::npos)) {
                violations.push_back({ptr + "/local_path", "type", "local_path must be a valid string"});
            }
            if (entry.contains("godot_version") && !entry.at_or_null("godot_version").is_string()) {
                violations.push_back({ptr + "/godot_version", "type", "godot_version must be a string"});
            }
            if (entry.contains("resolved_from") && !entry.at_or_null("resolved_from").is_object()) {
                violations.push_back({ptr + "/resolved_from", "type", "resolved_from must be an object"});
            }
            for (const char* mkey : {"bin", "dependencies"}) {
                if (entry.contains(mkey)) {
                    const auto& mv = entry.at_or_null(mkey);
                    if (!mv.is_object()) {
                        violations.push_back({ptr + "/" + mkey, "type", std::string(mkey) + " must be an object"});
                    } else {
                        for (const auto& [mk, mval] : mv.as_object()) {
                            if (!mval.is_string()) {
                                violations.push_back({ptr + "/" + mkey + "/" + json_pointer_escape(mk), "type", std::string(mkey) + " value must be a string"});
                            }
                        }
                    }
                }
            }
            if (source == "local") {
                if (!entry.contains("local_path") || !entry.at_or_null("local_path").is_string()) {
                    violations.push_back({ptr + "/local_path", "required", "Local package requires 'local_path'"});
                }
                if (!entry.contains("link") || !entry.at_or_null("link").is_bool()) {
                    violations.push_back({ptr + "/link", "required", "Local package requires boolean 'link'"});
                }
            }
            if (entry.contains("extraction")) {
                const auto& ext = entry.at_or_null("extraction");
                if (!ext.is_object()) {
                    violations.push_back({ptr + "/extraction", "type", "extraction must be an object"});
                } else {
                    for (const auto& [ek, _] : ext.as_object()) {
                        if (!kAllowedExtKeys.count(ek)) {
                            violations.push_back({ptr + "/extraction/" + json_pointer_escape(ek), "additionalProperties", "Unknown extraction property '" + ek + "'"});
                        }
                    }
                    if (ext.contains("strip_single_root") && !ext.at_or_null("strip_single_root").is_bool()) {
                        violations.push_back({ptr + "/extraction/strip_single_root", "type", "strip_single_root must be a boolean"});
                    }
                    if (ext.contains("subfolder") && !ext.at_or_null("subfolder").is_string()) {
                        violations.push_back({ptr + "/extraction/subfolder", "type", "subfolder must be a string"});
                    }
                    for (const char* akey : {"exclude", "executable_paths"}) {
                        if (ext.contains(akey)) {
                            const auto& av = ext.at_or_null(akey);
                            if (!av.is_array()) {
                                violations.push_back({ptr + "/extraction/" + akey, "type", std::string(akey) + " must be an array"});
                            } else {
                                for (size_t idx = 0; idx < av.as_array().size(); ++idx) {
                                    if (!av.as_array()[idx].is_string()) {
                                        violations.push_back({ptr + "/extraction/" + akey + "/" + std::to_string(idx), "type", std::string(akey) + " item must be a string"});
                                    }
                                }
                            }
                        }
                    }
                }
            }
            if (entry.contains("download")) {
                const auto& dl = entry.at_or_null("download");
                if (!dl.is_object()) {
                    violations.push_back({ptr + "/download", "type", "download must be an object"});
                } else {
                    for (const auto& [dk, _] : dl.as_object()) {
                        if (!kAllowedDlKeys.count(dk)) {
                            violations.push_back({ptr + "/download/" + json_pointer_escape(dk), "additionalProperties", "Unknown download property '" + dk + "'"});
                        }
                    }
                    if (!dl.contains("url") || !dl.at_or_null("url").is_string() ||
                        !is_valid_registry_or_download_url(dl.get_string("url"))) {
                        violations.push_back({ptr + "/download/url", "required", "download.url must be a valid string"});
                    }
                    if (dl.contains("archive_sha256")) {
                        if (!dl.at_or_null("archive_sha256").is_string()) {
                            violations.push_back({ptr + "/download/archive_sha256", "type", "archive_sha256 must be a string"});
                        } else {
                            std::string sha = dl.get_string("archive_sha256");
                            if (!sha.empty() && !is_hex64(sha)) {
                                violations.push_back({ptr + "/download/archive_sha256", "pattern", "archive_sha256 must be 64 lowercase hex chars"});
                            }
                        }
                    }
                }
            }
            if (entry.contains("files")) {
                const auto& files = entry.at_or_null("files");
                if (!files.is_object()) {
                    violations.push_back({ptr + "/files", "type", "files must be an object"});
                } else {
                    for (const auto& [rel_path, meta] : files.as_object()) {
                        std::string fptr = ptr + "/files/" + json_pointer_escape(rel_path);
                        std::string path_err;
                        if (!validate_safe_rel_path(rel_path, path_err, false)) {
                            violations.push_back({fptr, "pattern", path_err});
                        }
                        if (!meta.is_object()) {
                            violations.push_back({fptr, "type", "File metadata must be an object"});
                            continue;
                        }
                        for (const auto& [fk, _] : meta.as_object()) {
                            if (!kAllowedFileKeys.count(fk)) {
                                violations.push_back({fptr + "/" + json_pointer_escape(fk), "additionalProperties", "Unknown file metadata property '" + fk + "'"});
                            }
                        }
                        if (!is_hex64(meta.get_string("sha256"))) {
                            violations.push_back({fptr + "/sha256", "pattern", "File sha256 must be 64 lowercase hex chars"});
                        }
                        if (!meta.contains("size") || !meta.at_or_null("size").is_exact_integer() || meta.get_int("size") < 0) {
                            violations.push_back({fptr + "/size", "minimum", "File size must be a non-negative integer"});
                        }
                        if (meta.contains("executable") && !meta.at_or_null("executable").is_bool()) {
                            violations.push_back({fptr + "/executable", "type", "File executable must be a boolean"});
                        }
                    }
                }
            }
        }
    }
    return violations;
}

inline std::vector<SchemaViolation> validate_registry_package(const JsonValue& doc, const std::string& pointer_prefix = "") {
    std::vector<SchemaViolation> violations;
    if (!doc.is_object()) {
        violations.push_back({pointer_prefix, "type", "Registry package must be an object"});
        return violations;
    }
    static const std::set<std::string> kAllowedRoot = {
        "schema_version", "name", "description", "latest", "homepage",
        "license", "store_url", "bridge", "versions"
    };
    static const std::set<std::string> kAllowedVer = {
        "download_url", "archive_sha256", "godot_version", "engine_flavor",
        "dependencies", "bin", "executable_paths", "requires_editor",
        "resource_pack", "strip_single_root", "subfolder", "yanked"
    };
    for (const auto& [k, _] : doc.as_object()) {
        if (!kAllowedRoot.count(k)) {
            violations.push_back({pointer_prefix + "/" + json_pointer_escape(k), "additionalProperties", "Unknown registry package property '" + k + "'"});
        }
    }
    if (!doc.contains("schema_version") || !doc.at_or_null("schema_version").is_exact_integer() || doc.get_int("schema_version") != 1) {
        violations.push_back({pointer_prefix + "/schema_version", "const", "schema_version must be integer 1"});
    }
    if (!doc.contains("name") || !doc.at_or_null("name").is_string() || !is_valid_pkg_id(doc.get_string("name"))) {
        violations.push_back({pointer_prefix + "/name", "pattern", "Invalid registry package name"});
    }
    for (const char* skey : {"description", "latest", "homepage", "license"}) {
        if (doc.contains(skey) && !doc.at_or_null(skey).is_string()) {
            violations.push_back({pointer_prefix + "/" + skey, "type", std::string(skey) + " must be a string"});
        }
    }
    if (doc.contains("store_url") && (!doc.at_or_null("store_url").is_string() || !is_safe_https_url(doc.get_string("store_url")))) {
        violations.push_back({pointer_prefix + "/store_url", "pattern", "store_url must match ^https://\\S+$"});
    }
    if (doc.contains("bridge") && !doc.at_or_null("bridge").is_object()) {
        violations.push_back({pointer_prefix + "/bridge", "type", "bridge must be an object"});
    }
    if (!doc.contains("versions") || !doc.at_or_null("versions").is_object()) {
        violations.push_back({pointer_prefix + "/versions", "required", "Missing required object property 'versions'"});
        return violations;
    }
    for (const auto& [ver_str, ver_meta] : doc.at_or_null("versions").as_object()) {
        std::string vptr = pointer_prefix + "/versions/" + json_pointer_escape(ver_str);
        if (!SemVer::parse(ver_str)) {
            violations.push_back({vptr, "pattern", "Invalid SemVer version key '" + ver_str + "'"});
        }
        if (!ver_meta.is_object()) {
            violations.push_back({vptr, "type", "Version metadata must be an object"});
            continue;
        }
        for (const auto& [vk, _] : ver_meta.as_object()) {
            if (!kAllowedVer.count(vk)) {
                violations.push_back({vptr + "/" + json_pointer_escape(vk), "additionalProperties", "Unknown version property '" + vk + "'"});
            }
        }
        if (!ver_meta.contains("download_url") || !ver_meta.at_or_null("download_url").is_string() ||
            !is_valid_registry_or_download_url(ver_meta.get_string("download_url"))) {
            violations.push_back({vptr + "/download_url", "required", "Missing required valid string property 'download_url'"});
        }
        if (ver_meta.contains("archive_sha256")) {
            if (!ver_meta.at_or_null("archive_sha256").is_string()) {
                violations.push_back({vptr + "/archive_sha256", "type", "archive_sha256 must be a string"});
            } else {
                std::string sha = ver_meta.get_string("archive_sha256");
                if (!sha.empty() && !is_hex64(sha)) {
                    violations.push_back({vptr + "/archive_sha256", "pattern", "archive_sha256 must be 64 lowercase hex chars"});
                }
            }
        }
        for (const char* skey : {"godot_version", "resource_pack", "subfolder"}) {
            if (ver_meta.contains(skey) && !ver_meta.at_or_null(skey).is_string()) {
                violations.push_back({vptr + "/" + skey, "type", std::string(skey) + " must be a string"});
            }
        }
        if (ver_meta.contains("engine_flavor")) {
            auto fl = ver_meta.get_string("engine_flavor");
            if (!ver_meta.at_or_null("engine_flavor").is_string() || (fl != "any" && fl != "standard" && fl != "mono")) {
                violations.push_back({vptr + "/engine_flavor", "enum", "engine_flavor must be any, standard, or mono"});
            }
        }
        for (const char* bkey : {"requires_editor", "strip_single_root", "yanked"}) {
            if (ver_meta.contains(bkey) && !ver_meta.at_or_null(bkey).is_bool()) {
                violations.push_back({vptr + "/" + bkey, "type", std::string(bkey) + " must be a boolean"});
            }
        }
        for (const char* mkey : {"dependencies", "bin"}) {
            if (ver_meta.contains(mkey)) {
                const auto& mv = ver_meta.at_or_null(mkey);
                if (!mv.is_object()) {
                    violations.push_back({vptr + "/" + mkey, "type", std::string(mkey) + " must be an object"});
                } else {
                    for (const auto& [mk, mval] : mv.as_object()) {
                        if (!mval.is_string()) {
                            violations.push_back({vptr + "/" + mkey + "/" + json_pointer_escape(mk), "type", std::string(mkey) + " value must be a string"});
                        }
                    }
                }
            }
        }
        if (ver_meta.contains("executable_paths")) {
            const auto& ev = ver_meta.at_or_null("executable_paths");
            if (!ev.is_array()) {
                violations.push_back({vptr + "/executable_paths", "type", "executable_paths must be an array"});
            } else {
                for (size_t idx = 0; idx < ev.as_array().size(); ++idx) {
                    if (!ev.as_array()[idx].is_string()) {
                        violations.push_back({vptr + "/executable_paths/" + std::to_string(idx), "type", "executable_paths item must be a string"});
                    }
                }
            }
        }
    }
    return violations;
}

inline std::vector<SchemaViolation> validate_registry_index(const JsonValue& doc) {
    std::vector<SchemaViolation> violations;
    if (!doc.is_object()) {
        violations.push_back({"", "type", "Registry index must be an object"});
        return violations;
    }
    static const std::set<std::string> kAllowedRoot = {
        "index_version", "name", "generated_at", "layout", "packages_path_template", "packages", "package_details"
    };
    for (const auto& [k, _] : doc.as_object()) {
        if (!kAllowedRoot.count(k)) {
            violations.push_back({"/" + json_pointer_escape(k), "additionalProperties", "Unknown registry index property '" + k + "'"});
        }
    }
    if (!doc.contains("index_version") || !doc.at_or_null("index_version").is_exact_integer() || doc.get_int("index_version") != 1) {
        violations.push_back({"/index_version", "const", "index_version must be integer 1"});
    }
    if (!doc.contains("name") || !doc.at_or_null("name").is_string() || doc.get_string("name").empty()) {
        violations.push_back({"/name", "required", "Missing required non-empty string property 'name'"});
    }
    if (doc.contains("generated_at")) {
        if (!doc.at_or_null("generated_at").is_string() || !is_valid_iso8601_datetime(doc.get_string("generated_at"))) {
            violations.push_back({"/generated_at", "format", "generated_at must be an ISO-8601 date-time string"});
        }
    }
    std::string layout = doc.get_string("layout");
    if (!doc.contains("layout") || !doc.at_or_null("layout").is_string() || (layout != "inline" && layout != "sharded")) {
        violations.push_back({"/layout", "enum", "layout must be one of: inline, sharded"});
    }
    if (doc.contains("packages_path_template")) {
        if (!doc.at_or_null("packages_path_template").is_string() || doc.get_string("packages_path_template").empty()) {
            violations.push_back({"/packages_path_template", "minLength", "packages_path_template must be a non-empty string"});
        }
    }
    if (layout == "sharded" && (!doc.contains("packages_path_template") ||
        !doc.at_or_null("packages_path_template").is_string() ||
        doc.get_string("packages_path_template").empty())) {
        violations.push_back({"/packages_path_template", "required", "sharded layout requires non-empty 'packages_path_template'"});
    }
    if (!doc.contains("packages") || !doc.at_or_null("packages").is_object()) {
        violations.push_back({"/packages", "required", "Missing required object property 'packages'"});
    } else {
        for (const auto& [pkg_id, pentry] : doc.at_or_null("packages").as_object()) {
            std::string pptr = "/packages/" + json_pointer_escape(pkg_id);
            if (!is_valid_pkg_id(pkg_id)) {
                violations.push_back({pptr, "propertyNames", "Invalid package ID '" + pkg_id + "'"});
            }
            if (!pentry.is_object()) {
                violations.push_back({pptr, "type", "Package index entry must be an object"});
                continue;
            }
            for (const char* skey : {"latest", "description", "godot_versions", "bridge_source"}) {
                if (pentry.contains(skey) && !pentry.at_or_null(skey).is_string()) {
                    violations.push_back({pptr + "/" + skey, "type", std::string(skey) + " must be a string"});
                }
            }
            if (pentry.contains("tags")) {
                const auto& tv = pentry.at_or_null("tags");
                if (!tv.is_array()) {
                    violations.push_back({pptr + "/tags", "type", "tags must be an array of strings"});
                } else {
                    for (size_t idx = 0; idx < tv.as_array().size(); ++idx) {
                        if (!tv.as_array()[idx].is_string()) {
                            violations.push_back({pptr + "/tags/" + std::to_string(idx), "type", "tag must be a string"});
                        }
                    }
                }
            }
        }
    }
    if (doc.contains("package_details")) {
        if (!doc.at_or_null("package_details").is_object()) {
            violations.push_back({"/package_details", "type", "package_details must be an object"});
        } else {
            for (const auto& [pkg_id, details] : doc.at_or_null("package_details").as_object()) {
                std::string dptr = "/package_details/" + json_pointer_escape(pkg_id);
                if (!is_valid_pkg_id(pkg_id)) {
                    violations.push_back({dptr, "propertyNames", "Invalid package ID '" + pkg_id + "'"});
                }
                auto nested = validate_registry_package(details, dptr);
                violations.insert(violations.end(), nested.begin(), nested.end());
            }
        }
    }
    return violations;
}

inline std::vector<SchemaViolation> validate_cli_envelope(const JsonValue& doc) {
    std::vector<SchemaViolation> violations;
    if (!doc.is_object()) {
        violations.push_back({"", "type", "CLI envelope must be an object"});
        return violations;
    }
    static const std::set<std::string> kAllowedKeys = {
        "schema_version", "command", "gdpm_version", "ok", "exit_code",
        "duration_ms", "data", "warnings", "error"
    };
    for (const auto& [key, _] : doc.as_object()) {
        if (!kAllowedKeys.count(key)) {
            violations.push_back({"/" + json_pointer_escape(key), "additionalProperties", "Unknown envelope property '" + key + "'"});
        }
    }
    for (const char* req : {"schema_version", "command", "gdpm_version", "ok", "exit_code", "duration_ms", "data", "warnings", "error"}) {
        if (!doc.contains(req)) {
            violations.push_back({std::string("/") + req, "required", std::string("Missing required property '") + req + "'"});
        }
    }
    if (!doc.at_or_null("schema_version").is_exact_integer() || doc.get_int("schema_version") != 1) {
        violations.push_back({"/schema_version", "const", "schema_version must be integer 1"});
    }
    if (!doc.at_or_null("command").is_string() || doc.get_string("command").empty()) {
        violations.push_back({"/command", "minLength", "command must be a non-empty string"});
    }
    if (!doc.at_or_null("gdpm_version").is_string() || doc.get_string("gdpm_version").empty()) {
        violations.push_back({"/gdpm_version", "minLength", "gdpm_version must be a non-empty string"});
    }
    if (!doc.at_or_null("ok").is_bool()) {
        violations.push_back({"/ok", "type", "ok must be a boolean"});
    }
    static const std::set<int64_t> kValidExitCodes = {0, 1, 2, 3, 4, 5, 6, 7, 130};
    if (!doc.at_or_null("exit_code").is_exact_integer() || !kValidExitCodes.count(doc.get_int("exit_code"))) {
        violations.push_back({"/exit_code", "enum", "Invalid exit_code"});
    }
    if (!doc.at_or_null("duration_ms").is_exact_integer() || doc.get_int("duration_ms") < 0) {
        violations.push_back({"/duration_ms", "minimum", "duration_ms must be a non-negative integer"});
    }
    if (!doc.at_or_null("warnings").is_array()) {
        violations.push_back({"/warnings", "type", "warnings must be an array of strings"});
    } else {
        for (size_t idx = 0; idx < doc.at_or_null("warnings").as_array().size(); ++idx) {
            if (!doc.at_or_null("warnings").as_array()[idx].is_string()) {
                violations.push_back({"/warnings/" + std::to_string(idx), "type", "warning entry must be a string"});
            }
        }
    }
    if (doc.at_or_null("ok").is_bool()) {
        if (doc.get_bool("ok")) {
            if (doc.get_int("exit_code", -1) != 0) {
                violations.push_back({"/exit_code", "const", "exit_code must be 0 when ok is true"});
            }
            if (!doc.at_or_null("error").is_null()) {
                violations.push_back({"/error", "type", "error must be null when ok is true"});
            }
        } else {
            if (doc.get_int("exit_code", 0) == 0) {
                violations.push_back({"/exit_code", "not", "exit_code must be non-zero when ok is false"});
            }
            if (!doc.at_or_null("data").is_null()) {
                violations.push_back({"/data", "type", "data must be null when ok is false"});
            }
            if (!doc.at_or_null("error").is_object()) {
                violations.push_back({"/error", "type", "error must be an object when ok is false"});
            } else {
                static const std::set<std::string> kAllowedErrKeys = {"code", "message", "context", "remediation"};
                static const std::set<std::string> kAllowedRemKeys = {"action", "description", "command", "safe_auto"};
                const auto& err_obj = doc.at_or_null("error");
                for (const auto& [ek, _] : err_obj.as_object()) {
                    if (!kAllowedErrKeys.count(ek)) {
                        violations.push_back({"/error/" + json_pointer_escape(ek), "additionalProperties", "Unknown error property '" + ek + "'"});
                    }
                }
                std::string code = err_obj.get_string("code");
                bool known_code = false;
                for (const auto& entry : canonical_error_catalog()) {
                    if (code == entry.code) {
                        known_code = true;
                        break;
                    }
                }
                if (!known_code) {
                    violations.push_back({"/error/code", "enum", "Unknown canonical error code '" + code + "'"});
                }
                if (!err_obj.contains("message") || !err_obj.at_or_null("message").is_string()) {
                    violations.push_back({"/error/message", "required", "error.message must be a string"});
                }
                if (!err_obj.contains("context") || !err_obj.at_or_null("context").is_object()) {
                    violations.push_back({"/error/context", "required", "error.context must be an object"});
                }
                if (!err_obj.contains("remediation") || !err_obj.at_or_null("remediation").is_array()) {
                    violations.push_back({"/error/remediation", "required", "error.remediation must be an array"});
                } else {
                    const auto& rem_arr = err_obj.at_or_null("remediation").as_array();
                    for (size_t idx = 0; idx < rem_arr.size(); ++idx) {
                        std::string rptr = "/error/remediation/" + std::to_string(idx);
                        if (!rem_arr[idx].is_object()) {
                            violations.push_back({rptr, "type", "remediation item must be an object"});
                            continue;
                        }
                        const auto& ri = rem_arr[idx];
                        for (const auto& [rk, _] : ri.as_object()) {
                            if (!kAllowedRemKeys.count(rk)) {
                                violations.push_back({rptr + "/" + json_pointer_escape(rk), "additionalProperties", "Unknown remediation property '" + rk + "'"});
                            }
                        }
                        if (!ri.contains("action") || !ri.at_or_null("action").is_string() || ri.get_string("action").empty()) {
                            violations.push_back({rptr + "/action", "required", "remediation action must be a non-empty string"});
                        }
                        if (!ri.contains("description") || !ri.at_or_null("description").is_string() || ri.get_string("description").empty()) {
                            violations.push_back({rptr + "/description", "required", "remediation description must be a non-empty string"});
                        }
                        if (ri.contains("command") && !ri.at_or_null("command").is_string()) {
                            violations.push_back({rptr + "/command", "type", "remediation command must be a string"});
                        }
                        if (!ri.contains("safe_auto") || !ri.at_or_null("safe_auto").is_bool()) {
                            violations.push_back({rptr + "/safe_auto", "required", "remediation safe_auto must be a boolean"});
                        }
                    }
                }
            }
        }
    }
    return violations;
}

inline std::vector<SchemaViolation> validate_mcp_plan(const JsonValue& doc) {
    std::vector<SchemaViolation> violations;
    if (!doc.is_object()) {
        violations.push_back({"", "type", "MCP plan must be an object"});
        return violations;
    }
    static const std::set<std::string> kAllowedKeys = {
        "plan_hash", "manifest_hash", "operations", "risk_summary"
    };
    static const std::set<std::string> kAllowedOpKeys = {
        "action", "pkg_id", "version", "source", "installed"
    };
    static const std::set<std::string> kAllowedRiskKeys = {
        "tool_scripts", "editor_plugins", "gdextensions", "executable_paths", "requires_editor"
    };
    for (const auto& [key, _] : doc.as_object()) {
        if (!kAllowedKeys.count(key)) {
            violations.push_back({"/" + json_pointer_escape(key), "additionalProperties", "Unknown plan property '" + key + "'"});
        }
    }
    if (!is_prefixed_sha256(doc.get_string("plan_hash"))) {
        violations.push_back({"/plan_hash", "pattern", "plan_hash must match ^sha256:[0-9a-f]{64}$"});
    }
    if (!is_prefixed_sha256(doc.get_string("manifest_hash"))) {
        violations.push_back({"/manifest_hash", "pattern", "manifest_hash must match ^sha256:[0-9a-f]{64}$"});
    }
    if (!doc.contains("operations") || !doc.at_or_null("operations").is_array()) {
        violations.push_back({"/operations", "required", "operations must be an array"});
    } else {
        for (size_t idx = 0; idx < doc.at_or_null("operations").as_array().size(); ++idx) {
            std::string optr = "/operations/" + std::to_string(idx);
            const auto& op = doc.at_or_null("operations").as_array()[idx];
            if (!op.is_object()) {
                violations.push_back({optr, "type", "operation item must be an object"});
                continue;
            }
            for (const auto& [ok, _] : op.as_object()) {
                if (!kAllowedOpKeys.count(ok)) {
                    violations.push_back({optr + "/" + json_pointer_escape(ok), "additionalProperties", "Unknown operation property '" + ok + "'"});
                }
            }
            std::string act = op.get_string("action");
            if (!op.contains("action") || !op.at_or_null("action").is_string() ||
                (act != "add" && act != "keep" && act != "remove" && act != "update")) {
                violations.push_back({optr + "/action", "enum", "operation action must be add, keep, remove, or update"});
            }
            if (!op.contains("pkg_id") || !op.at_or_null("pkg_id").is_string() || op.get_string("pkg_id").empty()) {
                violations.push_back({optr + "/pkg_id", "minLength", "operation pkg_id must be a non-empty string"});
            }
            if (op.contains("version") && !op.at_or_null("version").is_string()) {
                violations.push_back({optr + "/version", "type", "operation version must be a string"});
            }
            if (op.contains("source") && !op.at_or_null("source").is_string()) {
                violations.push_back({optr + "/source", "type", "operation source must be a string"});
            }
            if (op.contains("installed") && !op.at_or_null("installed").is_bool()) {
                violations.push_back({optr + "/installed", "type", "operation installed must be a boolean"});
            }
        }
    }
    if (!doc.contains("risk_summary") || !doc.at_or_null("risk_summary").is_object()) {
        violations.push_back({"/risk_summary", "required", "risk_summary must be an object"});
    } else {
        const auto& rs = doc.at_or_null("risk_summary");
        for (const auto& [rk, _] : rs.as_object()) {
            if (!kAllowedRiskKeys.count(rk)) {
                violations.push_back({"/risk_summary/" + json_pointer_escape(rk), "additionalProperties", "Unknown risk_summary property '" + rk + "'"});
            }
        }
        for (const char* arr_key : {"tool_scripts", "editor_plugins", "gdextensions", "executable_paths"}) {
            if (!rs.contains(arr_key) || !rs.at_or_null(arr_key).is_array()) {
                violations.push_back({std::string("/risk_summary/") + arr_key, "required", std::string(arr_key) + " must be an array"});
            } else {
                const auto& av = rs.at_or_null(arr_key).as_array();
                for (size_t idx = 0; idx < av.size(); ++idx) {
                    if (!av[idx].is_string()) {
                        violations.push_back({std::string("/risk_summary/") + arr_key + "/" + std::to_string(idx), "type", "risk_summary item must be a string"});
                    }
                }
            }
        }
        if (!rs.contains("requires_editor") || !rs.at_or_null("requires_editor").is_bool()) {
            violations.push_back({"/risk_summary/requires_editor", "required", "requires_editor must be a boolean"});
        }
    }
    return violations;
}

inline std::vector<SchemaViolation> validate_cas_project_refs(const JsonValue& doc) {
    std::vector<SchemaViolation> violations;
    if (!doc.is_object()) {
        violations.push_back({"", "type", "CAS project refs must be an object"});
        return violations;
    }
    static const std::set<std::string> kAllowedKeys = {
        "schema_version", "project_root", "lockfile", "lockfile_sha256",
        "last_seen_at", "referenced_hashes", "referenced_trees"
    };
    for (const auto& [key, _] : doc.as_object()) {
        if (!kAllowedKeys.count(key)) {
            violations.push_back({"/" + json_pointer_escape(key), "additionalProperties", "Unknown property '" + key + "'"});
        }
    }
    if (!doc.contains("schema_version") || !doc.at_or_null("schema_version").is_exact_integer() || doc.get_int("schema_version") != 1) {
        violations.push_back({"/schema_version", "const", "schema_version must be integer 1"});
    }
    for (const char* str_key : {"project_root", "lockfile", "last_seen_at"}) {
        if (!doc.contains(str_key) || !doc.at_or_null(str_key).is_string() || doc.get_string(str_key).empty()) {
            violations.push_back({std::string("/") + str_key, "required", std::string("Missing non-empty string property '") + str_key + "'"});
        }
    }
    if (doc.contains("last_seen_at") && doc.at_or_null("last_seen_at").is_string() &&
        !is_valid_iso8601_datetime(doc.get_string("last_seen_at"))) {
        violations.push_back({"/last_seen_at", "format", "last_seen_at must be an ISO-8601 date-time string"});
    }
    if (!is_hex64(doc.get_string("lockfile_sha256"))) {
        violations.push_back({"/lockfile_sha256", "pattern", "lockfile_sha256 must be 64 lowercase hex chars"});
    }
    for (const char* arr_key : {"referenced_hashes", "referenced_trees"}) {
        if (!doc.contains(arr_key) || !doc.at_or_null(arr_key).is_array()) {
            violations.push_back({std::string("/") + arr_key, "required", std::string(arr_key) + " must be an array"});
        } else {
            const auto& arr = doc.at_or_null(arr_key).as_array();
            for (size_t idx = 0; idx < arr.size(); ++idx) {
                if (!arr[idx].is_string() || !is_hex64(arr[idx].as_string())) {
                    violations.push_back({std::string("/") + arr_key + "/" + std::to_string(idx), "pattern", "hash entry must be 64 lowercase hex chars"});
                }
            }
        }
    }
    return violations;
}

inline std::string detect_schema_kind_for_path(const std::string& filename) {
    if (filename == "godot-lock.json") return "lock";
    if (filename == "index.json") return "registry-index";
    return "godot";
}

inline std::vector<SchemaViolation> validate_by_schema_kind(
    const std::string& kind,
    const JsonValue& doc,
    bool& known_kind
) {
    known_kind = true;
    if (kind == "godot") return validate_godot_manifest(doc);
    if (kind == "lock" || kind == "godot-lock") return validate_godot_lockfile(doc);
    if (kind == "registry-index") return validate_registry_index(doc);
    if (kind == "registry-package") return validate_registry_package(doc);
    if (kind == "cli-envelope") return validate_cli_envelope(doc);
    if (kind == "mcp-plan") return validate_mcp_plan(doc);
    if (kind == "cas-project-refs") return validate_cas_project_refs(doc);
    known_kind = false;
    return {};
}

}
