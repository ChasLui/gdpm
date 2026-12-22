#pragma once
#include "json_util.hpp"
#include "semver.hpp"
#include "zip_guard.hpp"
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace gdpm {

struct SchemaViolation {
    std::string pointer;
    std::string keyword;
    std::string message;
};

inline bool is_valid_pkg_id(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    if (!((s[0] >= 'a' && s[0] <= 'z') || (s[0] >= '0' && s[0] <= '9'))) return false;
    for (char c : s) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return true;
}

inline bool is_hex64(const std::string& s) {
    if (s.size() != 64) return false;
    for (char c : s) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

inline std::vector<SchemaViolation> validate_godot_manifest(const JsonValue& doc) {
    std::vector<SchemaViolation> v;
    if (!doc.is_object()) {
        v.push_back({"", "type", "Root must be a JSON object"});
        return v;
    }
    static const std::set<std::string> allowed_top = {
        "$schema", "name", "version", "godot_version", "engine_flavor", "runtime",
        "install_root", "cache_dir", "store_dir", "import_method", "registries",
        "dependencies", "dev_dependencies", "overrides", "bin", "requires_editor",
        "executable_paths", "resource_pack", "x_metadata"
    };
    for (const auto& [k, _] : doc.as_object()) {
        if (!allowed_top.count(k)) {
            v.push_back({"/" + k, "additionalProperties", "Unknown property '" + k + "'"});
        }
    }
    if (!doc.contains("name") || !doc.at_or_null("name").is_string()) {
        v.push_back({"/name", "required", "Missing required string property 'name'"});
    } else if (!is_valid_pkg_id(doc.get_string("name"))) {
        v.push_back({"/name", "pattern", "Invalid package name (must match ^[a-z0-9][a-z0-9_-]{0,63}$)"});
    }
    if (!doc.contains("version") || !doc.at_or_null("version").is_string()) {
        v.push_back({"/version", "required", "Missing required string property 'version'"});
    } else if (!SemVer::parse(doc.get_string("version"))) {
        v.push_back({"/version", "pattern", "Invalid SemVer 2.0.0 version string"});
    }
    if (doc.contains("engine_flavor")) {
        auto ef = doc.get_string("engine_flavor");
        if (ef != "any" && ef != "standard" && ef != "mono") {
            v.push_back({"/engine_flavor", "enum", "engine_flavor must be one of: any, standard, mono"});
        }
    }
    if (doc.contains("runtime")) {
        auto rt = doc.get_string("runtime");
        if (rt != "gdscript" && rt != "csharp" && rt != "cpp" && rt != "wasm" && rt != "hybrid") {
            v.push_back({"/runtime", "enum", "runtime must be one of: gdscript, csharp, cpp, wasm, hybrid"});
        }
    }
    if (doc.contains("import_method")) {
        auto im = doc.get_string("import_method");
        if (im != "auto" && im != "clone" && im != "hardlink" && im != "copy" && im != "virtual_link") {
            v.push_back({"/import_method", "enum", "Invalid import_method"});
        }
    }
    if (doc.contains("install_root")) {
        auto ir = doc.get_string("install_root");
        if (ir.rfind("res://", 0) != 0 || ir.find("..") != std::string::npos || ir.find('\\') != std::string::npos) {
            v.push_back({"/install_root", "pattern", "install_root must be a safe res:// path"});
        }
    }
    if (doc.contains("registries") && doc.at_or_null("registries").is_object()) {
        for (const auto& [alias, url_val] : doc.at_or_null("registries").as_object()) {
            if (!url_val.is_string()) {
                v.push_back({"/registries/" + alias, "type", "Registry URL must be string"});
            } else {
                const auto& u = url_val.as_string();
                if ((u.rfind("https://", 0) != 0 && u.rfind("http://", 0) != 0 && u.rfind("file://", 0) != 0) || u.find('@') != std::string::npos) {
                    v.push_back({"/registries/" + alias, "pattern", "Registry URL must be http(s):// or file:// without embedded credentials"});
                }
            }
        }
    }

    auto check_dep_map = [&](const std::string& field) {
        if (!doc.contains(field)) return;
        const auto& dm = doc.at_or_null(field);
        if (!dm.is_object()) {
            v.push_back({"/" + field, "type", field + " must be an object"});
            return;
        }
        static const std::set<std::string> allowed_dep = {
            "source", "repo", "registry", "version", "asset_id", "store_url",
            "subfolder", "exclude", "auto_enable", "path", "link"
        };
        std::set<std::string> lower_names;
        for (const auto& [pkg, spec] : dm.as_object()) {
            std::string ptr = "/" + field + "/" + pkg;
            if (!is_valid_pkg_id(pkg)) {
                v.push_back({ptr, "propertyNames", "Invalid dependency package ID '" + pkg + "'"});
            }
            if (!lower_names.insert(to_lower_ascii(pkg)).second) {
                v.push_back({ptr, "caseCollision", "Case-insensitive duplicate package ID '" + pkg + "'"});
            }
            if (!spec.is_object()) {
                v.push_back({ptr, "type", "Dependency spec must be an object"});
                continue;
            }
            for (const auto& [dk, _] : spec.as_object()) {
                if (!allowed_dep.count(dk)) {
                    v.push_back({ptr + "/" + dk, "additionalProperties", "Unknown property '" + dk + "'"});
                }
            }
            std::string src = spec.get_string("source", "registry");
            if (src == "github") {
                if (!spec.contains("repo")) v.push_back({ptr, "required", "Missing required property 'repo' for source 'github'"});
                if (!spec.contains("version")) v.push_back({ptr, "required", "Missing required property 'version' for source 'github'"});
            } else if (src == "local") {
                if (!spec.contains("path")) v.push_back({ptr, "required", "Missing required property 'path' for source 'local'"});
                if (spec.contains("subfolder")) v.push_back({ptr + "/subfolder", "not", "subfolder is forbidden for source 'local'"});
            } else if (src == "registry") {
                if (!spec.contains("version")) v.push_back({ptr, "required", "Missing required property 'version' for source 'registry'"});
            } else if (src == "assetlib") {
                if (!spec.contains("asset_id") || !spec.contains("version")) {
                    v.push_back({ptr, "required", "assetlib requires 'asset_id' and 'version'"});
                }
            } else if (src == "asset_store") {
                if (!spec.contains("store_url") || !spec.contains("version")) {
                    v.push_back({ptr, "required", "asset_store requires 'store_url' and 'version'"});
                }
            } else {
                v.push_back({ptr + "/source", "enum", "Unknown dependency source '" + src + "'"});
            }
            if (spec.contains("subfolder")) {
                std::string sf = spec.get_string("subfolder");
                std::string perr;
                if (!sf.empty() && !validate_safe_rel_path(sf, perr)) {
                    v.push_back({ptr + "/subfolder", "pattern", perr});
                }
            }
        }
    };
    check_dep_map("dependencies");
    check_dep_map("dev_dependencies");

    // Check overlap between dependencies and dev_dependencies
    if (doc.contains("dependencies") && doc.contains("dev_dependencies") &&
        doc.at_or_null("dependencies").is_object() && doc.at_or_null("dev_dependencies").is_object()) {
        for (const auto& [pkg, _] : doc.at_or_null("dependencies").as_object()) {
            if (doc.at_or_null("dev_dependencies").contains(pkg)) {
                v.push_back({"/dev_dependencies/" + pkg, "duplicateDependency",
                             "Package '" + pkg + "' cannot appear in both dependencies and dev_dependencies"});
            }
        }
    }
    return v;
}

inline std::vector<SchemaViolation> validate_godot_lockfile(const JsonValue& doc) {
    std::vector<SchemaViolation> v;
    if (!doc.is_object()) {
        v.push_back({"", "type", "Lockfile root must be an object"});
        return v;
    }
    if (!doc.contains("lockfile_version") || !doc.at_or_null("lockfile_version").is_int() || doc.get_int("lockfile_version") != 1) {
        v.push_back({"/lockfile_version", "const", "lockfile_version must be integer 1"});
    }
    if (!doc.contains("gdpm_version") || !doc.at_or_null("gdpm_version").is_string() || doc.get_string("gdpm_version").empty()) {
        v.push_back({"/gdpm_version", "required", "Missing required string property 'gdpm_version'"});
    }
    if (!doc.contains("godot_version_constraint") || !doc.at_or_null("godot_version_constraint").is_string() || doc.get_string("godot_version_constraint").empty()) {
        v.push_back({"/godot_version_constraint", "required", "Missing required string property 'godot_version_constraint'"});
    }
    auto mh = doc.get_string("manifest_hash");
    if (mh.rfind("sha256:", 0) != 0 || !is_hex64(mh.substr(7))) {
        v.push_back({"/manifest_hash", "pattern", "manifest_hash must match ^sha256:[0-9a-f]{64}$"});
    }
    if (!doc.contains("root_dependencies") || !doc.at_or_null("root_dependencies").is_object()) {
        v.push_back({"/root_dependencies", "required", "Missing root_dependencies object"});
    }
    if (!doc.contains("packages") || !doc.at_or_null("packages").is_object()) {
        v.push_back({"/packages", "required", "Missing packages object"});
    }
    return v;
}

} // namespace gdpm
