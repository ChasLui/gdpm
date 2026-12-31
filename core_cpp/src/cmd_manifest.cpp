#include "engine_internal.hpp"
#include "gdpmrc.hpp"
#include "resolver.hpp"
#include "schema_validator.hpp"
#include "semver.hpp"
#include "zip_guard.hpp"
#include "libgodot_host.hpp"
#include <algorithm>
#include <cctype>
#include <set>
#include <sstream>

namespace gdpm {

CommandResult cmd_init(const RequestContext& ctx) {
    std::error_code iec;
    if (!ctx.force && fs::exists(ctx.project_root / "godot.json", iec)) {
        return CommandResult::fail(ctx.cmd, 5, "ERR_USER_REJECTED", "godot.json already exists; pass --force to overwrite");
    }
    std::string template_kind = ctx.req.get_string("template", "game");
    if (template_kind != "game" && template_kind != "tool" && template_kind != "addon") {
        return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS", "Unknown --template value: " + template_kind);
    }
    std::string explicit_name = ctx.req.get_string("name", "");
    std::string name;
    if (!explicit_name.empty()) {
        if (!is_valid_pkg_id(explicit_name)) {
            return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS", "Invalid --name value: " + explicit_name);
        }
        name = explicit_name;
    } else {
        auto make_project_slug = [](const std::string& raw_n) {
            std::string slug;
            for (unsigned char c : raw_n) {
                if (std::isalnum(c)) slug.push_back(static_cast<char>(std::tolower(c)));
                else if ((c == ' ' || c == '-' || c == '_') && !slug.empty() && slug.back() != '-') slug.push_back('-');
            }
            while (!slug.empty() && (slug.back() == '-' || slug.back() == '_')) slug.pop_back();
            if (slug.size() > 64) slug.resize(64);
            while (!slug.empty() && (slug.back() == '-' || slug.back() == '_')) slug.pop_back();
            return slug;
        };
        std::string pg_raw;
        if (read_file_text(ctx.project_root / "project.godot", pg_raw)) {
            std::stringstream pgss(pg_raw);
            std::string pl;
            while (std::getline(pgss, pl)) {
                std::string t = GdpmRcConfig::trim(pl);
                if (t.rfind("config/name=", 0) == 0) {
                    std::string raw_n = GdpmRcConfig::unquote(t.substr(12));
                    std::string slug = make_project_slug(raw_n);
                    if (is_valid_pkg_id(slug)) name = slug;
                    break;
                }
            }
        }
        if (name.empty()) {
            std::string dir_slug = make_project_slug(ctx.project_root.filename().string());
            if (is_valid_pkg_id(dir_slug)) name = dir_slug;
        }
        if (name.empty()) name = "my-godot-game";
    }
    bool write_git_config = ctx.req.get_bool("write_git_config", false);
    bool no_default_registry = ctx.req.get_bool("no_default_registry", false);
    GdpmRcConfig rc = GdpmRcConfig::load(ctx.project_root);
    std::string default_reg = no_default_registry ? "" : resolve_default_registry_url(rc);
    if (ctx.dry_run) {
        JsonValue d = JsonValue::object();
        d.as_object_mut()["dry_run"] = true;
        d.as_object_mut()["name"] = name;
        d.as_object_mut()["template"] = template_kind;
        d.as_object_mut()["manifest"] = (ctx.project_root / "godot.json").string();
        d.as_object_mut()["write_git_config"] = write_git_config;
        d.as_object_mut()["default_registry"] = default_reg;
        return CommandResult::success(ctx.cmd, std::move(d));
    }
    ScopedFileLock lock;
    std::string lerr;
    ensure_gdignore(ctx.project_root / ".godot_pm");
    if (!ctx.already_locked && !lock.lock(ctx.project_root / ".godot_pm" / "project.lock", lerr)) {
        return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", lerr);
    }
    JsonValue m = JsonValue::object();
    auto& mo = m.as_object_mut();
    mo["$schema"] = std::string("./.godot_pm/schemas/godot.schema.json");
    mo["name"] = name;
    mo["version"] = std::string("0.1.0");
    mo["godot_version"] = std::string(">=4.7.0 <5.0.0");
    mo["engine_flavor"] = std::string("any");
    mo["runtime"] = std::string("gdscript");
    mo["install_root"] = std::string("res://addons");
    mo["cache_dir"] = std::string(".godot_pm/cache");
    mo["store_dir"] = std::string("");
    mo["import_method"] = std::string("auto");
    JsonValue regs = JsonValue::object();
    if (!default_reg.empty()) {
        regs.as_object_mut()["default"] = default_reg;
    }
    mo["registries"] = std::move(regs);
    mo["dependencies"] = JsonValue::object();
    mo["dev_dependencies"] = JsonValue::object();
    mo["overrides"] = JsonValue::object();
    if (template_kind == "tool") {
        JsonValue bin_obj = JsonValue::object();
        bin_obj.as_object_mut()[name] = std::string("bin/cli.gd");
        mo["bin"] = std::move(bin_obj);
        mo["requires_editor"] = false;
    } else if (template_kind == "addon") {
        mo["executable_paths"] = JsonValue::array();
    }

    std::string err;
    if (!write_file_atomic(ctx.project_root / "godot.json", dump_json(m), err)) {
        return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", err);
    }
    JsonValue d = JsonValue::object();
    d.as_object_mut()["manifest"] = (ctx.project_root / "godot.json").string();
    d.as_object_mut()["gdignore"] = (ctx.project_root / ".godot_pm" / ".gdignore").string();
    d.as_object_mut()["template"] = template_kind;
    if (write_git_config) {
        std::string existing_ignore;
        read_file_text(ctx.project_root / ".gitignore", existing_ignore);
        if (existing_ignore.find(".godot_pm/") == std::string::npos) {
            if (!existing_ignore.empty() && existing_ignore.back() != '\n') existing_ignore.push_back('\n');
            existing_ignore += ".godot_pm/\n.gdpmrc\naddons/*\n!addons/gdpm/\n";
            if (!write_file_atomic(ctx.project_root / ".gitignore", existing_ignore, err)) {
                return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", err);
            }
        }
        std::string existing_attrs;
        read_file_text(ctx.project_root / ".gitattributes", existing_attrs);
        if (existing_attrs.find("godot-lock.json") == std::string::npos) {
            if (!existing_attrs.empty() && existing_attrs.back() != '\n') existing_attrs.push_back('\n');
            existing_attrs += "godot-lock.json text eol=lf linguist-generated=true\n";
            if (!write_file_atomic(ctx.project_root / ".gitattributes", existing_attrs, err)) {
                return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", err);
            }
        }
        d.as_object_mut()["git_config_written"] = true;
    }
    return CommandResult::success(ctx.cmd, std::move(d));
}

CommandResult cmd_validate(const RequestContext& ctx) {
    std::vector<std::string> targets;
    if (ctx.req.contains("files") && ctx.req.at_or_null("files").is_array() && !ctx.req.at_or_null("files").as_array().empty()) {
        for (const auto& item : ctx.req.at_or_null("files").as_array()) {
            if (item.is_string() && !item.as_string().empty()) targets.push_back(item.as_string());
        }
    }
    if (targets.empty()) {
        targets.push_back(ctx.req.get_string("file", (ctx.project_root / "godot.json").string()));
    }
    bool has_explicit_schema = ctx.req.contains("schema") && !ctx.req.get_string("schema").empty();
    std::string explicit_schema = has_explicit_schema ? ctx.req.get_string("schema") : "";

    JsonValue all_violations = JsonValue::array();
    JsonValue validated_files = JsonValue::array();
    std::string first_schema_kind;
    for (const auto& target_file : targets) {
        std::string schema_kind = has_explicit_schema
            ? explicit_schema
            : detect_schema_kind_for_path(fs::path(target_file).filename().string());
        if (first_schema_kind.empty()) first_schema_kind = schema_kind;
        JsonValue doc;
        std::string load_err;
        if (!load_and_parse_json_file(target_file, doc, load_err)) {
            if (targets.size() == 1) {
                return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", load_err);
            }
            JsonValue vo = JsonValue::object();
            vo.as_object_mut()["file"] = target_file;
            vo.as_object_mut()["pointer"] = std::string("");
            vo.as_object_mut()["keyword"] = load_err.rfind("JSON parse", 0) == 0 ? std::string("parse") : std::string("io");
            vo.as_object_mut()["message"] = load_err;
            all_violations.as_array_mut().push_back(std::move(vo));
            continue;
        }
        bool known_kind = false;
        auto violations = validate_by_schema_kind(schema_kind, doc, known_kind);
        if (!known_kind) {
            return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS", "Unknown schema kind: " + schema_kind);
        }
        for (const auto& vi : violations) {
            JsonValue vo = JsonValue::object();
            if (targets.size() > 1) vo.as_object_mut()["file"] = target_file;
            vo.as_object_mut()["pointer"] = vi.pointer;
            vo.as_object_mut()["keyword"] = vi.keyword;
            vo.as_object_mut()["message"] = vi.message;
            all_violations.as_array_mut().push_back(std::move(vo));
        }
        JsonValue entry = JsonValue::object();
        entry.as_object_mut()["file"] = target_file;
        entry.as_object_mut()["schema"] = schema_kind;
        entry.as_object_mut()["valid"] = violations.empty();
        validated_files.as_array_mut().push_back(std::move(entry));
    }

    if (!all_violations.as_array().empty()) {
        size_t count = all_violations.as_array().size();
        JsonValue vctx = JsonValue::object();
        if (targets.size() == 1) {
            vctx.as_object_mut()["file"] = targets[0];
            vctx.as_object_mut()["schema"] = first_schema_kind;
            vctx.as_object_mut()["violations"] = std::move(all_violations);
            JsonValue rem = JsonValue::array();
            rem.as_array_mut().push_back(make_remediation("fix_manifest_field", "Fix the reported JSON Pointer violations in " + targets[0], "", false));
            return CommandResult::fail(
                ctx.cmd, 2, "ERR_MANIFEST_INVALID",
                "Schema validation failed for " + targets[0] + " (" + std::to_string(count) + " violations)",
                std::move(vctx), std::move(rem)
            );
        }
        vctx.as_object_mut()["files"] = std::move(validated_files);
        vctx.as_object_mut()["violations"] = std::move(all_violations);
        return CommandResult::fail(
            ctx.cmd, 2, "ERR_MANIFEST_INVALID",
            "Multi-file schema validation failed (" + std::to_string(count) + " violations)",
            std::move(vctx)
        );
    }

    JsonValue d = JsonValue::object();
    d.as_object_mut()["valid"] = true;
    if (targets.size() == 1) {
        d.as_object_mut()["file"] = targets[0];
        d.as_object_mut()["schema"] = first_schema_kind;
    } else {
        d.as_object_mut()["files"] = std::move(validated_files);
    }
    return CommandResult::success(ctx.cmd, std::move(d));
}

CommandResult cmd_override(const RequestContext& ctx) {
    std::string pkg = ctx.req.get_string("pkg", "");
    std::string ver = ctx.req.get_string("version", "");
    bool remove_flag = ctx.req.get_bool("remove", false);
    if (!is_valid_pkg_id(pkg) || (!remove_flag && ver.empty())) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS", "Usage: override <pkg> <version> [--remove]");
    }
    if (!remove_flag && !SemVerRange::parse(ver)) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS", "Invalid SemVer range for override: " + ver);
    }
    JsonValue m;
    std::string err;
    if (!load_and_parse_json_file(ctx.project_root / "godot.json", m, err)) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", err);
    }
    if (!m.is_object()) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", "godot.json root must be an object");
    }
    if (ctx.dry_run) {
        JsonValue d = JsonValue::object();
        d.as_object_mut()["dry_run"] = true;
        d.as_object_mut()["package"] = pkg;
        d.as_object_mut()["removed"] = remove_flag;
        if (!remove_flag) d.as_object_mut()["version"] = ver;
        return CommandResult::success(ctx.cmd, std::move(d));
    }
    ScopedFileLock lock;
    std::string lerr;
    ensure_gdignore(ctx.project_root / ".godot_pm");
    if (!ctx.already_locked && !lock.lock(ctx.project_root / ".godot_pm" / "project.lock", lerr)) {
        return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", lerr);
    }
    if (!load_and_parse_json_file(ctx.project_root / "godot.json", m, err)) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", err);
    }
    if (!m.is_object()) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", "godot.json root must be an object");
    }
    if (!m.contains("overrides") || !m.at_or_null("overrides").is_object()) {
        m.as_object_mut()["overrides"] = JsonValue::object();
    }
    if (remove_flag) m.as_object_mut()["overrides"].as_object_mut().erase(pkg);
    else m.as_object_mut()["overrides"].as_object_mut()[pkg] = ver;
    if (!write_file_atomic(ctx.project_root / "godot.json", dump_json(m), err)) {
        return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", err);
    }
    JsonValue d = JsonValue::object();
    d.as_object_mut()["package"] = pkg;
    d.as_object_mut()["removed"] = remove_flag;
    if (!remove_flag) d.as_object_mut()["version"] = ver;
    return CommandResult::success(ctx.cmd, std::move(d));
}

CommandResult cmd_search(const RequestContext& ctx) {
    std::string query = to_lower_ascii(ctx.req.get_string("query", ""));
    std::string tag_filter = to_lower_ascii(ctx.req.get_string("tag", ""));
    std::string source_filter = to_lower_ascii(ctx.req.get_string("source", ctx.req.get_string("bridge_source", "")));
    bool compatible_only = ctx.req.get_bool("compatible", ctx.req.get_bool("compatible_only", false));
    int64_t limit = std::max<int64_t>(0, ctx.req.get_int("limit", 50));
    int64_t cursor = std::max<int64_t>(0, ctx.req.get_int("cursor", 0));
    bool explicit_registry = ctx.req.contains("registry") && !ctx.req.get_string("registry").empty();
    std::string alias = explicit_registry ? ctx.req.get_string("registry") : "default";
    GdpmRcConfig rc = GdpmRcConfig::load(ctx.project_root);
    fs::path manifest_path = ctx.project_root / "godot.json";
    std::error_code mec;
    bool has_manifest = fs::exists(manifest_path, mec);
    std::string reg_url;
    if (has_manifest) {
        JsonValue manifest;
        std::string err;
        if (!load_and_parse_json_file(manifest_path, manifest, err)) {
            return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", err);
        }
        if (!manifest.is_object()) {
            return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", "godot.json root must be an object");
        }
        if (manifest.contains("registries") && manifest.at_or_null("registries").is_object() &&
            manifest.at_or_null("registries").contains(alias)) {
            reg_url = manifest.at_or_null("registries").get_string(alias);
        }
    }
    if (reg_url.empty()) {
        if (!explicit_registry) {
            reg_url = resolve_default_registry_url(rc);
        } else if (auto rit = rc.registry_urls.find(alias); rit != rc.registry_urls.end()) {
            reg_url = rit->second;
        } else {
            return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", "Unknown registry alias: " + alias);
        }
    }
    if (ctx.offline && extract_scheme_lower(reg_url) != "file") {
        return CommandResult::fail(ctx.cmd, 4, "ERR_NETWORK_TIMEOUT",
            "Offline mode enabled; cannot query remote registry: " + reg_url);
    }
    std::map<std::string, std::string> shdrs = {{"Accept", "application/json"}};
    if (auto it = rc.registry_tokens.find(alias); it != rc.registry_tokens.end() && !it->second.empty()) {
        shdrs["Authorization"] = "Bearer " + it->second;
    }
    std::string ca_b = rc.registry_ca_bundles.count(alias) ? rc.registry_ca_bundles[alias] : "";
    std::string http_cache = (!ctx.offline && has_manifest) ? (ctx.project_root / ".godot_pm" / "http_cache").string() : "";
    auto resp = http_get(
        reg_url, shdrs, "", rc.mirrors, rc.request_timeout_sec, ca_b, rc.max_retries, http_cache
    );
    std::string ec_str, emsg;
    if (map_http_response_error(resp, "registry " + reg_url, ec_str, emsg)) {
        return CommandResult::fail(ctx.cmd, 4, ec_str, emsg);
    }
    JsonValue idx;
    try { idx = parse_json(resp.body); }
    catch (...) {
        return CommandResult::fail(ctx.cmd, 4, "ERR_SCHEMA_INVALID", "Invalid JSON from registry: " + reg_url);
    }
    if (!idx.is_object() || !idx.contains("packages") || !idx.at_or_null("packages").is_object()) {
        return CommandResult::fail(ctx.cmd, 4, "ERR_SCHEMA_INVALID", "Invalid registry index schema: " + reg_url);
    }
    auto host_sv = SemVer::parse_godot_version(ctx.host_godot_version).value_or(SemVer{4, 7, 2, ""});
    struct ScoredResult {
        int rank = 0;
        std::string name;
        JsonValue item;
    };
    std::vector<ScoredResult> scored;
    for (const auto& [pname, pinfo] : idx.at_or_null("packages").as_object()) {
        if (!pinfo.is_object()) continue;
        std::string desc = pinfo.get_string("description");
        std::string godot_versions = pinfo.get_string("godot_versions");
        std::string bridge_source = pinfo.get_string("bridge_source");
        std::vector<std::string> tags_low;
        bool has_tags_array = pinfo.contains("tags") && pinfo.at_or_null("tags").is_array();
        if (has_tags_array) {
            for (const auto& tv : pinfo.at_or_null("tags").as_array()) {
                if (tv.is_string()) tags_low.push_back(to_lower_ascii(tv.as_string()));
            }
        }
        if (!tag_filter.empty()) {
            bool tag_matched = false;
            for (const auto& tl : tags_low) {
                if (tl == tag_filter) { tag_matched = true; break; }
            }
            if (!tag_matched) continue;
        }
        if (!source_filter.empty()) {
            if (source_filter == "native") {
                if (!bridge_source.empty()) continue;
            } else if (to_lower_ascii(bridge_source) != source_filter) {
                continue;
            }
        }
        if (compatible_only && !godot_versions.empty()) {
            auto rng = SemVerRange::parse(godot_versions);
            if (rng && !rng->matches(host_sv)) continue;
        }
        int rank = -1;
        if (query.empty()) {
            rank = 0;
        } else {
            std::string pname_low = to_lower_ascii(pname);
            std::string desc_low = to_lower_ascii(desc);
            if (pname_low == query) rank = 0;
            else if (pname_low.rfind(query, 0) == 0) rank = 1;
            else if (pname_low.find(query) != std::string::npos) rank = 2;
            else {
                for (const auto& tl : tags_low) {
                    if (tl == query) { rank = 3; break; }
                    if (tl.find(query) != std::string::npos && rank < 0) rank = 4;
                }
                if (rank < 0 && desc_low.find(query) != std::string::npos) rank = 5;
            }
        }
        if (rank < 0) continue;
        JsonValue item = JsonValue::object();
        item.as_object_mut()["name"] = pname;
        item.as_object_mut()["latest"] = pinfo.get_string("latest");
        item.as_object_mut()["description"] = desc;
        if (has_tags_array) item.as_object_mut()["tags"] = pinfo.at_or_null("tags");
        if (!godot_versions.empty()) item.as_object_mut()["godot_versions"] = godot_versions;
        if (!bridge_source.empty()) item.as_object_mut()["bridge_source"] = bridge_source;
        scored.push_back(ScoredResult{rank, pname, std::move(item)});
    }
    std::stable_sort(scored.begin(), scored.end(), [](const ScoredResult& a, const ScoredResult& b) {
        if (a.rank != b.rank) return a.rank < b.rank;
        return a.name < b.name;
    });
    std::vector<JsonValue> matched;
    matched.reserve(scored.size());
    for (auto& sr : scored) matched.push_back(std::move(sr.item));
    JsonValue d = JsonValue::object();
    d.as_object_mut()["query"] = query;
    apply_pagination_array(d, "results", std::move(matched), limit, cursor);
    return CommandResult::success(ctx.cmd, std::move(d));
}

CommandResult cmd_list_or_inspect(const RequestContext& ctx) {
    JsonValue manifest;
    std::string err;
    if (!load_and_parse_json_file(ctx.project_root / "godot.json", manifest, err)) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", err);
    }
    std::string mhash = compute_manifest_hash(manifest);
    bool lock_synced = false;
    JsonValue lock_pkgs = JsonValue::object();
    std::string lraw;
    if (read_file_text(ctx.project_root / "godot-lock.json", lraw)) {
        try {
            JsonValue lock = parse_json(lraw);
            lock_synced = (lock.get_string("manifest_hash") == mhash);
            if (lock.contains("packages") && lock.at_or_null("packages").is_object()) {
                lock_pkgs = lock.at_or_null("packages");
            }
        } catch (...) {}
    }
    JsonValue ejected_packages = JsonValue::array();
    std::string eraw;
    if (read_file_text(ctx.project_root / ".godot_pm" / "ejected.json", eraw)) {
        try {
            JsonValue ej = parse_json(eraw);
            if (ej.is_object()) {
                for (const auto& [pkg_name, _] : ej.as_object()) {
                    ejected_packages.as_array_mut().push_back(pkg_name);
                }
            }
        } catch (...) {}
    }
    bool has_pagination = ctx.req.contains("limit") || ctx.req.contains("cursor");
    std::string libgodot_path;
    JsonValue d = JsonValue::object();
    d.as_object_mut()["name"] = manifest.get_string("name");
    d.as_object_mut()["version"] = manifest.get_string("version");
    d.as_object_mut()["manifest_hash"] = mhash;
    d.as_object_mut()["lockfile_synced"] = lock_synced;
    d.as_object_mut()["host_godot_version"] = ctx.host_godot_version;
    d.as_object_mut()["host_engine_flavor"] = ctx.host_engine_flavor;
    d.as_object_mut()["ejected_packages"] = std::move(ejected_packages);
    d.as_object_mut()["editor_running"] = (read_live_editor_pid(ctx.project_root) > 0);
    d.as_object_mut()["libgodot_available"] = LibGodotHost::is_available(libgodot_path);
    if (has_pagination) {
        int64_t limit = std::max<int64_t>(0, ctx.req.get_int("limit", 50));
        int64_t cursor = std::max<int64_t>(0, ctx.req.get_int("cursor", 0));
        const auto& pkg_map = lock_pkgs.as_object();
        std::vector<std::string> pkg_keys;
        pkg_keys.reserve(pkg_map.size());
        for (const auto& [k, _] : pkg_map) pkg_keys.push_back(k);
        int64_t total_count = static_cast<int64_t>(pkg_keys.size());
        int64_t start_index = std::min<int64_t>(cursor, total_count);
        int64_t remaining = total_count - start_index;
        int64_t end_index = start_index + std::min<int64_t>(limit, remaining);
        JsonValue paged_pkgs = JsonValue::object();
        for (int64_t idx_item = start_index; idx_item < end_index; ++idx_item) {
            const std::string& key = pkg_keys[static_cast<size_t>(idx_item)];
            paged_pkgs.as_object_mut()[key] = pkg_map.at(key);
        }
        bool truncated = end_index < total_count;
        d.as_object_mut()["packages"] = std::move(paged_pkgs);
        d.as_object_mut()["total_count"] = total_count;
        d.as_object_mut()["truncated"] = truncated;
        d.as_object_mut()["next_cursor"] = truncated ? JsonValue(end_index) : JsonValue(nullptr);
    } else {
        d.as_object_mut()["packages"] = std::move(lock_pkgs);
    }
    return CommandResult::success(ctx.cmd, std::move(d));
}

CommandResult cmd_remove(const RequestContext& ctx) {
    std::string pkg = ctx.req.get_string("pkg", "");
    if (!is_valid_pkg_id(pkg)) return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS", "Invalid package id");
    if (pkg == "gdpm" && (ctx.req.get_bool("is_editor", false) || read_live_editor_pid(ctx.project_root) > 0)) {
        return CommandResult::fail(ctx.cmd, 6, "ERR_SELF_UPDATE_IN_EDITOR", "Cannot remove gdpm while running inside Godot Editor");
    }
    ScopedFileLock lock;
    std::string lerr;
    if (!ctx.dry_run && !ctx.already_locked) {
        ensure_gdignore(ctx.project_root / ".godot_pm");
        if (!lock.lock(ctx.project_root / ".godot_pm" / "project.lock", lerr)) {
            return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", lerr);
        }
    }
    JsonValue manifest;
    std::string merr;
    if (!load_validated_manifest(ctx.project_root, manifest, merr)) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", merr);
    }
    fs::path install_root;
    std::string ir_err;
    if (!resolve_install_root_safe(ctx.project_root, manifest, install_root, ir_err)) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", ir_err);
    }
    bool in_deps = manifest.contains("dependencies") && manifest.at_or_null("dependencies").is_object() &&
                   manifest.at_or_null("dependencies").contains(pkg);
    bool in_dev_deps = manifest.contains("dev_dependencies") && manifest.at_or_null("dev_dependencies").is_object() &&
                       manifest.at_or_null("dev_dependencies").contains(pkg);
    fs::path pkg_dir = install_root / pkg;
    if (ctx.dry_run) {
        std::error_code ec;
        JsonValue d = JsonValue::object();
        d.as_object_mut()["dry_run"] = true;
        d.as_object_mut()["action"] = std::string("remove");
        d.as_object_mut()["package"] = pkg;
        d.as_object_mut()["installed"] = fs::exists(fs::symlink_status(pkg_dir, ec));
        d.as_object_mut()["in_dependencies"] = in_deps;
        d.as_object_mut()["in_dev_dependencies"] = in_dev_deps;
        return CommandResult::success(ctx.cmd, std::move(d));
    }
    if (in_deps) manifest.as_object_mut()["dependencies"].as_object_mut().erase(pkg);
    if (in_dev_deps) manifest.as_object_mut()["dev_dependencies"].as_object_mut().erase(pkg);
    std::string updated_manifest_hash = compute_manifest_hash(manifest);
    std::string ir_rel = manifest.get_string("install_root", "res://addons");
    if (!ir_rel.empty() && ir_rel.back() == '/') ir_rel.pop_back();
    std::string rerr;
    if (!write_file_atomic(ctx.project_root / "godot.json", dump_json(manifest), rerr)) {
        return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", rerr);
    }
    JsonValue ejected_doc = JsonValue::object();
    std::string eject_raw;
    if (read_file_text(ctx.project_root / ".godot_pm" / "ejected.json", eject_raw)) {
        try {
            JsonValue parsed_ej = parse_json(eject_raw);
            if (parsed_ej.is_object()) ejected_doc = std::move(parsed_ej);
        } catch (...) {}
    }
    std::set<std::string> keep_pkgs;
    std::string lock_raw;
    if (read_file_text(ctx.project_root / "godot-lock.json", lock_raw)) {
        try {
            JsonValue lock_doc = parse_json(lock_raw);
            if (lock_doc.is_object()) {
                lock_doc.as_object_mut()["manifest_hash"] = updated_manifest_hash;
                if (lock_doc.contains("root_dependencies") && lock_doc.at_or_null("root_dependencies").is_object()) {
                    lock_doc.as_object_mut()["root_dependencies"].as_object_mut().erase(pkg);
                }
                if (lock_doc.contains("packages") && lock_doc.at_or_null("packages").is_object()) {
                    const auto& lpkgs = lock_doc.at_or_null("packages").as_object();
                    std::vector<std::string> queue;
                    for (const char* field : {"dependencies", "dev_dependencies"}) {
                        if (manifest.contains(field) && manifest.at_or_null(field).is_object()) {
                            for (const auto& [dk, _] : manifest.at_or_null(field).as_object()) {
                                if (keep_pkgs.insert(dk).second) queue.push_back(dk);
                            }
                        }
                    }
                    for (size_t qi = 0; qi < queue.size(); ++qi) {
                        auto it = lpkgs.find(queue[qi]);
                        if (it == lpkgs.end() || !it->second.is_object()) continue;
                        if (it->second.contains("dependencies") && it->second.at_or_null("dependencies").is_object()) {
                            for (const auto& [ck, _] : it->second.at_or_null("dependencies").as_object()) {
                                if (keep_pkgs.insert(ck).second) queue.push_back(ck);
                            }
                        }
                    }
                    std::vector<std::string> to_prune;
                    for (const auto& [lk, _] : lpkgs) {
                        if (!keep_pkgs.count(lk)) to_prune.push_back(lk);
                    }
                    for (const auto& old_pkg : to_prune) {
                        lock_doc.as_object_mut()["packages"].as_object_mut().erase(old_pkg);
                        if (is_valid_pkg_id(old_pkg) && old_pkg != "gdpm" && !ejected_doc.contains(old_pkg)) {
                            safe_remove_path(install_root / old_pkg, rerr);
                            sync_project_godot_plugin(ctx.project_root, ir_rel + "/" + old_pkg + "/plugin.cfg", false);
                        }
                    }
                }
                write_file_atomic(ctx.project_root / "godot-lock.json", dump_json(lock_doc, 2, true), rerr);
            }
        } catch (...) {}
    }
    if (!keep_pkgs.count(pkg)) {
        if (!safe_remove_path(pkg_dir, rerr)) {
            return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", rerr);
        }
        sync_project_godot_plugin(ctx.project_root, ir_rel + "/" + pkg + "/plugin.cfg", false);
    }
    std::string state_raw;
    if (read_file_text(ctx.project_root / ".godot_pm" / "install-state.json", state_raw)) {
        std::string rm_err;
        safe_remove_path(ctx.project_root / ".godot_pm" / "install-state.json", rm_err);
    }
    if (ejected_doc.contains(pkg) && !keep_pkgs.count(pkg)) {
        ejected_doc.as_object_mut().erase(pkg);
        write_file_atomic(ctx.project_root / ".godot_pm" / "ejected.json", dump_json(ejected_doc), rerr);
    }
    emit_editor_reload_signal(ctx.project_root, ctx.cmd, updated_manifest_hash);
    JsonValue d = JsonValue::object();
    d.as_object_mut()["removed"] = pkg;
    d.as_object_mut()["kept_shared"] = (keep_pkgs.count(pkg) > 0);
    return CommandResult::success(ctx.cmd, std::move(d));
}

namespace {

bool resolve_latest_from_registry(
    const RequestContext& ctx,
    const std::string& lookup_pkg,
    const std::string& dep_source,
    bool need_version,
    std::string& out_ver,
    std::string& out_store_url,
    int32_t& out_exit,
    std::string& out_code,
    std::string& out_msg
) {
    if (!is_valid_pkg_id(lookup_pkg)) {
        out_exit = 2; out_code = "ERR_INVALID_ARGS"; out_msg = "Invalid package id: " + lookup_pkg;
        return false;
    }
    JsonValue manifest;
    std::string merr;
    if (!load_and_parse_json_file(ctx.project_root / "godot.json", manifest, merr)) {
        out_exit = 2; out_code = "ERR_MANIFEST_INVALID"; out_msg = merr;
        return false;
    }
    std::string alias = ctx.req.get_string("registry", "default");
    if (!manifest.is_object() || !manifest.contains("registries") || !manifest.at_or_null("registries").is_object() ||
        !manifest.at_or_null("registries").contains(alias)) {
        out_exit = 2; out_code = "ERR_MANIFEST_INVALID"; out_msg = "Unknown registry alias: " + alias;
        return false;
    }
    std::string reg_url = manifest.at_or_null("registries").get_string(alias);
    if (ctx.offline && extract_scheme_lower(reg_url) != "file") {
        out_exit = 4; out_code = "ERR_NETWORK_TIMEOUT";
        out_msg = "Offline mode enabled; cannot resolve latest version from remote registry: " + reg_url;
        return false;
    }
    GdpmRcConfig rc = GdpmRcConfig::load(ctx.project_root);
    std::map<std::string, std::string> hdrs = {{"Accept", "application/json"}};
    if (auto it = rc.registry_tokens.find(alias); it != rc.registry_tokens.end() && !it->second.empty()) {
        hdrs["Authorization"] = "Bearer " + it->second;
    }
    std::string ca_b = rc.registry_ca_bundles.count(alias) ? rc.registry_ca_bundles[alias] : "";
    std::string http_cache = ctx.offline ? "" : (ctx.project_root / ".godot_pm" / "http_cache").string();
    auto resp = http_get(reg_url, hdrs, "", rc.mirrors, rc.request_timeout_sec, ca_b, rc.max_retries, http_cache);
    if (map_http_response_error(resp, "registry " + reg_url, out_code, out_msg)) {
        out_exit = 4;
        return false;
    }
    JsonValue idx;
    try { idx = parse_json(resp.body); }
    catch (...) {
        out_exit = 4; out_code = "ERR_SCHEMA_INVALID"; out_msg = "Invalid JSON from registry: " + reg_url;
        return false;
    }
    if (!idx.is_object()) {
        out_exit = 4; out_code = "ERR_SCHEMA_INVALID"; out_msg = "Invalid registry index schema: " + reg_url;
        return false;
    }
    JsonValue pkg_meta = JsonValue::object();
    bool have_meta = false;
    if (idx.get_string("layout") == "inline" &&
        idx.contains("package_details") && idx.at_or_null("package_details").is_object() &&
        idx.at_or_null("package_details").contains(lookup_pkg)) {
        pkg_meta = idx.at_or_null("package_details").at_or_null(lookup_pkg);
        have_meta = pkg_meta.is_object();
    } else if (idx.get_string("layout") == "sharded") {
        std::string tmpl = idx.get_string("packages_path_template", "packages/{name}.json");
        std::string shard_url, shard_err;
        if (!resolve_registry_shard_url(reg_url, tmpl, lookup_pkg, shard_url, shard_err)) {
            out_exit = 4; out_code = "ERR_SCHEMA_INVALID"; out_msg = shard_err;
            return false;
        }
        auto presp = http_get(shard_url, hdrs, "", rc.mirrors, rc.request_timeout_sec, ca_b, rc.max_retries, http_cache);
        if (presp.error.empty() && presp.status_code >= 200 && presp.status_code < 300) {
            try {
                JsonValue parsed_shard = parse_json(presp.body);
                if (parsed_shard.is_object()) {
                    pkg_meta = std::move(parsed_shard);
                    have_meta = true;
                }
            } catch (...) {
                out_exit = 4; out_code = "ERR_SCHEMA_INVALID"; out_msg = "Invalid package JSON for " + lookup_pkg;
                return false;
            }
        } else if (presp.status_code != 404) {
            map_http_response_error(presp, "package " + lookup_pkg, out_code, out_msg);
            out_exit = 4;
            return false;
        }
    }
    if (dep_source == "asset_store") {
        if (!have_meta) {
            out_exit = 4; out_code = "ERR_REGISTRY_NOT_FOUND";
            out_msg = "Asset Store package '" + lookup_pkg + "' not found in registry '" + alias + "'";
            return false;
        }
        out_store_url = pkg_meta.get_string("store_url");
        if (out_store_url.empty() && pkg_meta.contains("bridge") && pkg_meta.at_or_null("bridge").is_object()) {
            out_store_url = pkg_meta.at_or_null("bridge").get_string("store_url");
        }
        if (out_store_url.empty()) {
            out_exit = 4; out_code = "ERR_SCHEMA_INVALID";
            out_msg = "Asset Store package '" + lookup_pkg + "' is missing store_url in registry '" + alias + "'";
            return false;
        }
    }
    if (!need_version) return true;
    auto host_sv = SemVer::parse_godot_version(ctx.host_godot_version).value_or(SemVer{4, 7, 2, ""});
    if (have_meta && pkg_meta.contains("versions") && pkg_meta.at_or_null("versions").is_object()) {
        std::string best_ver;
        SemVer best_sv;
        bool found = false;
        bool godot_rejected = false;
        bool flavor_rejected = false;
        for (const auto& [vstr, vmeta] : pkg_meta.at_or_null("versions").as_object()) {
            if (!vmeta.is_object() || vmeta.get_bool("yanked", false)) continue;
            auto sv = SemVer::parse(vstr);
            if (!sv) continue;
            std::string gv_str = vmeta.get_string("godot_version", ">=4.7.0 <5.0.0");
            auto gvr = SemVerRange::parse(gv_str);
            if (!gvr || !gvr->matches(host_sv)) { godot_rejected = true; continue; }
            std::string vf = vmeta.get_string("engine_flavor", "any");
            if (vf != "any" && vf != ctx.host_engine_flavor) { flavor_rejected = true; continue; }
            if (!found || *sv > best_sv) {
                found = true;
                best_sv = *sv;
                best_ver = vstr;
            }
        }
        if (found) {
            out_ver = best_ver;
            return true;
        }
        if (flavor_rejected) {
            out_exit = 3; out_code = "ERR_ENGINE_FLAVOR_MISMATCH";
            out_msg = "No version of '" + lookup_pkg + "' matches host engine_flavor='" + ctx.host_engine_flavor + "'";
            return false;
        }
        if (godot_rejected) {
            out_exit = 3; out_code = "ERR_GODOT_VERSION_INCOMPATIBLE";
            out_msg = "No version of '" + lookup_pkg + "' is compatible with Godot " + ctx.host_godot_version;
            return false;
        }
        out_exit = 3; out_code = "ERR_SEMVER_CONFLICT";
        out_msg = "No installable version found for '" + lookup_pkg + "'";
        return false;
    }
    if (dep_source == "registry" && idx.contains("packages") && idx.at_or_null("packages").is_object() &&
        idx.at_or_null("packages").contains(lookup_pkg)) {
        std::string lat = idx.at_or_null("packages").at_or_null(lookup_pkg).get_string("latest");
        if (SemVer::parse(lat)) {
            out_ver = lat;
            return true;
        }
    }
    out_exit = 4; out_code = "ERR_REGISTRY_NOT_FOUND";
    out_msg = "Package '" + lookup_pkg + "' not found in registry '" + alias + "'";
    return false;
}

}

CommandResult cmd_add(const RequestContext& ctx) {
    std::string spec_str = ctx.req.get_string("spec", "");
    std::string local_p = ctx.req.get_string("local", "");
    std::string explicit_name = ctx.req.get_string("name", "");
    bool is_dev = ctx.req.get_bool("dev", false);
    bool exact = ctx.req.get_bool("exact", false);
    if (spec_str.empty()) return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS", "Usage: add <pkg>[@range] [--dev] [--local <path>]");

    std::string dep_source = "registry";
    std::string pkg_id;
    std::string lookup_pkg;
    std::string ver_range = "^1.0.0";
    bool version_omitted = false;
    std::string github_repo;
    std::string asset_id;
    std::string resolved_store_url;
    std::string resolved_local_path = local_p;

    if (!local_p.empty()) {
        dep_source = "local";
        auto at_pos = spec_str.find('@');
        std::string head = (at_pos != std::string::npos) ? spec_str.substr(0, at_pos) : spec_str;
        pkg_id = !explicit_name.empty() ? explicit_name : head;
        while (!resolved_local_path.empty() && (resolved_local_path.back() == '/' || resolved_local_path.back() == '\\')) {
            resolved_local_path.pop_back();
        }
    } else if (spec_str.rfind("local:", 0) == 0) {
        dep_source = "local";
        resolved_local_path = spec_str.substr(6);
        while (!resolved_local_path.empty() && (resolved_local_path.back() == '/' || resolved_local_path.back() == '\\')) {
            resolved_local_path.pop_back();
        }
        pkg_id = !explicit_name.empty() ? explicit_name : sanitize_pkg_slug(fs::path(resolved_local_path).filename().string());
    } else if (spec_str.rfind("assetlib:", 0) == 0) {
        dep_source = "assetlib";
        std::string body = spec_str.substr(9);
        auto at_pos = body.find('@');
        if (at_pos != std::string::npos) {
            asset_id = body.substr(0, at_pos);
            ver_range = body.substr(at_pos + 1);
        } else {
            asset_id = body;
            ver_range = "1.0.0";
        }
        pkg_id = !explicit_name.empty() ? explicit_name : ("asset_" + asset_id);
    } else if (spec_str.rfind("asset_store:", 0) == 0) {
        dep_source = "asset_store";
        std::string body = spec_str.substr(12);
        auto at_pos = body.find('@');
        if (at_pos != std::string::npos) {
            lookup_pkg = body.substr(0, at_pos);
            ver_range = body.substr(at_pos + 1);
        } else {
            lookup_pkg = body;
            version_omitted = true;
        }
        pkg_id = !explicit_name.empty() ? explicit_name : lookup_pkg;
    } else if (spec_str.rfind("registry:", 0) == 0) {
        dep_source = "registry";
        std::string body = spec_str.substr(9);
        auto at_pos = body.find('@');
        if (at_pos != std::string::npos) {
            lookup_pkg = body.substr(0, at_pos);
            ver_range = body.substr(at_pos + 1);
        } else {
            lookup_pkg = body;
            version_omitted = true;
        }
        pkg_id = !explicit_name.empty() ? explicit_name : lookup_pkg;
    } else {
        auto at_pos = spec_str.find('@');
        std::string head = (at_pos != std::string::npos) ? spec_str.substr(0, at_pos) : spec_str;
        if (at_pos != std::string::npos) ver_range = spec_str.substr(at_pos + 1);
        if (head.find('/') != std::string::npos) {
            dep_source = "github";
            github_repo = head;
            std::string repo_leaf = head.substr(head.rfind('/') + 1);
            pkg_id = !explicit_name.empty() ? explicit_name : sanitize_pkg_slug(repo_leaf);
        } else {
            dep_source = "registry";
            lookup_pkg = head;
            if (at_pos == std::string::npos) version_omitted = true;
            pkg_id = !explicit_name.empty() ? explicit_name : head;
        }
    }
    if (!is_valid_pkg_id(pkg_id)) return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS", "Invalid package id: " + pkg_id);
    if ((dep_source == "registry" && version_omitted) || dep_source == "asset_store") {
        std::string best_ver;
        int32_t r_exit = 4;
        std::string r_code;
        std::string r_msg;
        if (!resolve_latest_from_registry(
                ctx, lookup_pkg, dep_source, version_omitted,
                best_ver, resolved_store_url, r_exit, r_code, r_msg)) {
            return CommandResult::fail(ctx.cmd, r_exit, r_code, r_msg);
        }
        if (version_omitted) {
            ver_range = exact ? best_ver : ("^" + best_ver);
        }
    }
    if (exact && !ver_range.empty() && (ver_range[0] == '^' || ver_range[0] == '~')) {
        ver_range = ver_range.substr(1);
    }
    if (dep_source != "local" && !SemVerRange::parse(ver_range)) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_INVALID_ARGS", "Invalid SemVer range: " + ver_range);
    }
    std::string target_field = is_dev ? "dev_dependencies" : "dependencies";
    std::string opposite_field = is_dev ? "dependencies" : "dev_dependencies";
    if (ctx.dry_run) {
        std::string mraw;
        if (!read_file_text(ctx.project_root / "godot.json", mraw)) {
            return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", "godot.json not found");
        }
        try {
            JsonValue parsed = parse_json(mraw);
            if (!parsed.is_object()) {
                return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", "godot.json root must be an object");
            }
        } catch (const std::exception& e) {
            return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", std::string("Invalid godot.json: ") + e.what());
        }
        JsonValue d = JsonValue::object();
        d.as_object_mut()["dry_run"] = true;
        d.as_object_mut()["action"] = std::string("add");
        d.as_object_mut()["package"] = pkg_id;
        d.as_object_mut()["version_range"] = ver_range;
        d.as_object_mut()["target_field"] = target_field;
        d.as_object_mut()["source"] = dep_source;
        if (!github_repo.empty()) d.as_object_mut()["repo"] = github_repo;
        if (!asset_id.empty()) d.as_object_mut()["asset_id"] = asset_id;
        if (!resolved_store_url.empty()) d.as_object_mut()["store_url"] = resolved_store_url;
        if (!resolved_local_path.empty()) d.as_object_mut()["path"] = resolved_local_path;
        return CommandResult::success(ctx.cmd, std::move(d));
    }
    ScopedFileLock lock;
    std::string lerr;
    if (!ctx.already_locked) {
        ensure_gdignore(ctx.project_root / ".godot_pm");
        if (!lock.lock(ctx.project_root / ".godot_pm" / "project.lock", lerr)) {
            return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", lerr);
        }
    }
    std::string mraw;
    if (!read_file_text(ctx.project_root / "godot.json", mraw)) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", "godot.json not found");
    }
    JsonValue manifest;
    try { manifest = parse_json(mraw); }
    catch (const std::exception& e) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", std::string("Invalid godot.json: ") + e.what());
    }
    if (!manifest.is_object()) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", "godot.json root must be an object");
    }
    if (!manifest.contains(target_field) || !manifest.at_or_null(target_field).is_object()) {
        manifest.as_object_mut()[target_field] = JsonValue::object();
    }
    if (manifest.contains(opposite_field) && manifest.at_or_null(opposite_field).is_object()) {
        manifest.as_object_mut()[opposite_field].as_object_mut().erase(pkg_id);
    }
    JsonValue dep = JsonValue::object();
    if (dep_source == "local") {
        dep.as_object_mut()["source"] = std::string("local");
        dep.as_object_mut()["path"] = resolved_local_path;
        dep.as_object_mut()["link"] = ctx.req.get_bool("link", false);
    } else if (dep_source == "github") {
        dep.as_object_mut()["source"] = std::string("github");
        dep.as_object_mut()["repo"] = github_repo;
        dep.as_object_mut()["version"] = ver_range;
        if (ctx.req.contains("subfolder")) dep.as_object_mut()["subfolder"] = ctx.req.get_string("subfolder");
    } else if (dep_source == "assetlib") {
        dep.as_object_mut()["source"] = std::string("assetlib");
        dep.as_object_mut()["asset_id"] = asset_id;
        dep.as_object_mut()["version"] = ver_range;
        if (ctx.req.contains("subfolder")) dep.as_object_mut()["subfolder"] = ctx.req.get_string("subfolder");
    } else if (dep_source == "asset_store") {
        dep.as_object_mut()["source"] = std::string("asset_store");
        dep.as_object_mut()["store_url"] = resolved_store_url;
        dep.as_object_mut()["version"] = ver_range;
        if (ctx.req.contains("registry")) dep.as_object_mut()["registry"] = ctx.req.get_string("registry");
        if (ctx.req.contains("subfolder")) dep.as_object_mut()["subfolder"] = ctx.req.get_string("subfolder");
    } else {
        dep.as_object_mut()["source"] = std::string("registry");
        dep.as_object_mut()["version"] = ver_range;
        if (ctx.req.contains("registry")) dep.as_object_mut()["registry"] = ctx.req.get_string("registry");
        if (ctx.req.contains("subfolder")) dep.as_object_mut()["subfolder"] = ctx.req.get_string("subfolder");
    }
    dep.as_object_mut()["auto_enable"] = false;
    manifest.as_object_mut()[target_field].as_object_mut()[pkg_id] = std::move(dep);
    std::string werr;
    if (!write_file_atomic(ctx.project_root / "godot.json", dump_json(manifest), werr)) {
        return CommandResult::fail(ctx.cmd, 6, "ERR_FS_IO_FAILED", werr);
    }
    JsonValue inst_req = ctx.req;
    inst_req.as_object_mut()["command"] = std::string("install");
    auto res = cmd_install_or_plan(RequestContext{
        inst_req, "install", ctx.project_root, ctx.store_override,
        ctx.host_godot_version, ctx.host_engine_flavor,
        ctx.offline, false, ctx.production, ctx.force, true,
        ctx.progress_cb, ctx.progress_ud, ctx.engine
    });
    res.command = ctx.cmd;
    if (!res.ok) {
        std::string rb_err;
        write_file_atomic(ctx.project_root / "godot.json", mraw, rb_err);
    }
    return res;
}

CommandResult cmd_outdated(const RequestContext& ctx) {
    int64_t limit = std::max<int64_t>(0, ctx.req.get_int("limit", 50));
    int64_t cursor = std::max<int64_t>(0, ctx.req.get_int("cursor", 0));
    JsonValue manifest;
    std::string err;
    if (!load_and_parse_json_file(ctx.project_root / "godot.json", manifest, err)) {
        return CommandResult::fail(ctx.cmd, 2, "ERR_MANIFEST_INVALID", err);
    }
    JsonValue lock = JsonValue::object();
    std::string lraw;
    if (read_file_text(ctx.project_root / "godot-lock.json", lraw)) {
        try {
            JsonValue parsed_lock = parse_json(lraw);
            if (parsed_lock.is_object()) lock = std::move(parsed_lock);
        } catch (...) {}
    }
    GdpmRcConfig rc = GdpmRcConfig::load(ctx.project_root);
    std::string http_cache = ctx.offline ? "" : (ctx.project_root / ".godot_pm" / "http_cache").string();
    FlatResolver resolver(
        ctx.host_godot_version, ctx.host_engine_flavor,
        rc.mirrors, rc.github_token, rc.registry_tokens,
        rc.request_timeout_sec, rc.registry_ca_bundles, rc.max_retries,
        http_cache
    );
    auto latest_res = resolver.resolve(ctx.project_root, manifest, lock, false, ctx.offline);
    if (!latest_res.ok) {
        return CommandResult::fail(ctx.cmd, latest_res.exit_code, latest_res.error_code, latest_res.error_message);
    }
    std::vector<JsonValue> all_items;
    for (const auto& [pid, rp] : latest_res.packages) {
        if (rp.source != "registry" && rp.source != "asset_store") continue;
        std::string current = lock.at_or_null("packages").at_or_null(pid).get_string("version", "none");
        if (current != rp.version) {
            JsonValue it = JsonValue::object();
            it.as_object_mut()["package"] = pid;
            it.as_object_mut()["current"] = current;
            it.as_object_mut()["wanted"] = rp.version;
            all_items.push_back(std::move(it));
        }
    }
    JsonValue d = JsonValue::object();
    apply_pagination_array(d, "outdated", std::move(all_items), limit, cursor);
    return CommandResult::success(ctx.cmd, std::move(d));
}

}
