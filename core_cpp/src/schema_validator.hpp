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
            spec.get_string("store_url").rfind("https://", 0) != 0) {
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
                std::string ptr = "/bin/" + bin_name;
                if (bin_name.empty()) {
                    violations.push_back({ptr, "propertyNames", "bin entry name must not be empty"});
                }
                if (!bin_path.is_string()) {
                    violations.push_back({ptr, "type", "bin path must be a string"});
                } else {
                    std::string path_err;
                    if (!validate_safe_rel_path(bin_path.as_string(), path_err)) {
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
                    if (!validate_safe_rel_path(item.as_string(), path_err)) {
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
            if (!pack_path.empty() && !validate_safe_rel_path(pack_path, path_err)) {
                violations.push_back({"/resource_pack", "pattern", path_err});
            }
        }
    }
    if (doc.contains("registries")) {
        if (!doc.at_or_null("registries").is_object()) {
            violations.push_back({"/registries", "type", "registries must be an object"});
        } else {
            for (const auto& [alias, url_val] : doc.at_or_null("registries").as_object()) {
                if (!url_val.is_string()) {
                    violations.push_back({"/registries/" + alias, "type", "Registry URL must be string"});
                } else {
                    const auto& url = url_val.as_string();
                    if ((url.rfind("https://", 0) != 0 && url.rfind("http://", 0) != 0 && url.rfind("file://", 0) != 0) ||
                        url.find('@') != std::string::npos) {
                        violations.push_back({"/registries/" + alias, "pattern", "Registry URL must be http(s):// or file:// without embedded credentials"});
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
            std::string ptr = "/" + field + "/" + pkg_id;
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
                std::string ptr = "/overrides/" + pkg_id;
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
            violations.push_back({"/" + key, "additionalProperties", "Unknown lockfile property '" + key + "'"});
        }
    }
    if (!doc.contains("lockfile_version") || !doc.at_or_null("lockfile_version").is_int() || doc.get_int("lockfile_version") != 1) {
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
                violations.push_back({"/root_dependencies/" + key, "type", "root_dependencies value must be string"});
            }
        }
    }
    if (!doc.contains("packages") || !doc.at_or_null("packages").is_object()) {
        violations.push_back({"/packages", "required", "Missing packages object"});
    } else {
        for (const auto& [pkg_id, entry] : doc.at_or_null("packages").as_object()) {
            std::string ptr = "/packages/" + pkg_id;
            if (!is_valid_pkg_id(pkg_id)) {
                violations.push_back({ptr, "propertyNames", "Invalid package ID '" + pkg_id + "'"});
            }
            if (!entry.is_object()) {
                violations.push_back({ptr, "type", "Locked package entry must be an object"});
                continue;
            }
            std::string source = entry.get_string("source");
            if (source != "registry" && source != "github" && source != "local" && source != "assetlib" && source != "asset_store") {
                violations.push_back({ptr + "/source", "enum", "Invalid locked package source '" + source + "'"});
            }
            if (!entry.contains("version") || !entry.at_or_null("version").is_string() || entry.get_string("version").empty()) {
                violations.push_back({ptr + "/version", "required", "Missing required string property 'version'"});
            }
            if (source == "local") {
                if (!entry.contains("local_path") || !entry.at_or_null("local_path").is_string()) {
                    violations.push_back({ptr + "/local_path", "required", "Local package requires 'local_path'"});
                }
                if (!entry.contains("link") || !entry.at_or_null("link").is_bool()) {
                    violations.push_back({ptr + "/link", "required", "Local package requires boolean 'link'"});
                }
            } else {
                if (entry.contains("download")) {
                    const auto& dl = entry.at_or_null("download");
                    if (!dl.is_object()) {
                        violations.push_back({ptr + "/download", "type", "download must be an object"});
                    } else {
                        if (!dl.contains("url") || !dl.at_or_null("url").is_string()) {
                            violations.push_back({ptr + "/download/url", "required", "download.url must be a string"});
                        }
                        if (dl.contains("archive_sha256") && dl.at_or_null("archive_sha256").is_string()) {
                            std::string sha = dl.get_string("archive_sha256");
                            if (!sha.empty() && !is_hex64(sha)) {
                                violations.push_back({ptr + "/download/archive_sha256", "pattern", "archive_sha256 must be 64 lowercase hex chars"});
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
                            if (!validate_safe_rel_path(rel_path, path_err)) {
                                violations.push_back({fptr, "pattern", path_err});
                            }
                            if (!meta.is_object()) {
                                violations.push_back({fptr, "type", "File metadata must be an object"});
                                continue;
                            }
                            if (!is_hex64(meta.get_string("sha256"))) {
                                violations.push_back({fptr + "/sha256", "pattern", "File sha256 must be 64 lowercase hex chars"});
                            }
                            if (!meta.contains("size") || !meta.at_or_null("size").is_int() || meta.get_int("size") < 0) {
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
    }
    return violations;
}

inline std::vector<SchemaViolation> validate_registry_package(const JsonValue& doc, const std::string& pointer_prefix = "") {
    std::vector<SchemaViolation> violations;
    if (!doc.is_object()) {
        violations.push_back({pointer_prefix, "type", "Registry package must be an object"});
        return violations;
    }
    if (!doc.contains("schema_version") || !doc.at_or_null("schema_version").is_int() || doc.get_int("schema_version") != 1) {
        violations.push_back({pointer_prefix + "/schema_version", "const", "schema_version must be integer 1"});
    }
    if (!doc.contains("name") || !doc.at_or_null("name").is_string() || !is_valid_pkg_id(doc.get_string("name"))) {
        violations.push_back({pointer_prefix + "/name", "pattern", "Invalid registry package name"});
    }
    if (!doc.contains("versions") || !doc.at_or_null("versions").is_object()) {
        violations.push_back({pointer_prefix + "/versions", "required", "Missing required object property 'versions'"});
        return violations;
    }
    for (const auto& [ver_str, ver_meta] : doc.at_or_null("versions").as_object()) {
        std::string vptr = pointer_prefix + "/versions/" + ver_str;
        if (!SemVer::parse(ver_str)) {
            violations.push_back({vptr, "pattern", "Invalid SemVer version key '" + ver_str + "'"});
        }
        if (!ver_meta.is_object()) {
            violations.push_back({vptr, "type", "Version metadata must be an object"});
            continue;
        }
        if (!ver_meta.contains("download_url") || !ver_meta.at_or_null("download_url").is_string() ||
            ver_meta.get_string("download_url").empty()) {
            violations.push_back({vptr + "/download_url", "required", "Missing required string property 'download_url'"});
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
    }
    return violations;
}

inline std::vector<SchemaViolation> validate_registry_index(const JsonValue& doc) {
    std::vector<SchemaViolation> violations;
    if (!doc.is_object()) {
        violations.push_back({"", "type", "Registry index must be an object"});
        return violations;
    }
    if (!doc.contains("index_version") || !doc.at_or_null("index_version").is_int() || doc.get_int("index_version") != 1) {
        violations.push_back({"/index_version", "const", "index_version must be integer 1"});
    }
    if (!doc.contains("name") || !doc.at_or_null("name").is_string() || doc.get_string("name").empty()) {
        violations.push_back({"/name", "required", "Missing required non-empty string property 'name'"});
    }
    std::string layout = doc.get_string("layout");
    if (!doc.contains("layout") || !doc.at_or_null("layout").is_string() || (layout != "inline" && layout != "sharded")) {
        violations.push_back({"/layout", "enum", "layout must be one of: inline, sharded"});
    }
    if (!doc.contains("packages") || !doc.at_or_null("packages").is_object()) {
        violations.push_back({"/packages", "required", "Missing required object property 'packages'"});
    }
    if (doc.contains("package_details")) {
        if (!doc.at_or_null("package_details").is_object()) {
            violations.push_back({"/package_details", "type", "package_details must be an object"});
        } else {
            for (const auto& [pkg_id, details] : doc.at_or_null("package_details").as_object()) {
                auto nested = validate_registry_package(details, "/package_details/" + pkg_id);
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
            violations.push_back({"/" + key, "additionalProperties", "Unknown envelope property '" + key + "'"});
        }
    }
    for (const char* req : {"schema_version", "command", "gdpm_version", "ok", "exit_code", "duration_ms", "data", "warnings", "error"}) {
        if (!doc.contains(req)) {
            violations.push_back({std::string("/") + req, "required", std::string("Missing required property '") + req + "'"});
        }
    }
    if (!doc.at_or_null("schema_version").is_int() || doc.get_int("schema_version") != 1) {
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
    if (!doc.at_or_null("exit_code").is_int() || !kValidExitCodes.count(doc.get_int("exit_code"))) {
        violations.push_back({"/exit_code", "enum", "Invalid exit_code"});
    }
    if (!doc.at_or_null("duration_ms").is_int() || doc.get_int("duration_ms") < 0) {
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
                const auto& err_obj = doc.at_or_null("error");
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
    for (const auto& [key, _] : doc.as_object()) {
        if (!kAllowedKeys.count(key)) {
            violations.push_back({"/" + key, "additionalProperties", "Unknown plan property '" + key + "'"});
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
            if (!doc.at_or_null("operations").as_array()[idx].is_object()) {
                violations.push_back({"/operations/" + std::to_string(idx), "type", "operation item must be an object"});
            }
        }
    }
    if (!doc.contains("risk_summary") || !doc.at_or_null("risk_summary").is_object()) {
        violations.push_back({"/risk_summary", "required", "risk_summary must be an object"});
    } else {
        const auto& rs = doc.at_or_null("risk_summary");
        for (const char* arr_key : {"tool_scripts", "editor_plugins", "gdextensions", "executable_paths"}) {
            if (!rs.contains(arr_key) || !rs.at_or_null(arr_key).is_array()) {
                violations.push_back({std::string("/risk_summary/") + arr_key, "required", std::string(arr_key) + " must be an array"});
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
            violations.push_back({"/" + key, "additionalProperties", "Unknown property '" + key + "'"});
        }
    }
    if (!doc.contains("schema_version") || !doc.at_or_null("schema_version").is_int() || doc.get_int("schema_version") != 1) {
        violations.push_back({"/schema_version", "const", "schema_version must be integer 1"});
    }
    for (const char* str_key : {"project_root", "lockfile", "last_seen_at"}) {
        if (!doc.contains(str_key) || !doc.at_or_null(str_key).is_string() || doc.get_string(str_key).empty()) {
            violations.push_back({std::string("/") + str_key, "required", std::string("Missing non-empty string property '") + str_key + "'"});
        }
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
