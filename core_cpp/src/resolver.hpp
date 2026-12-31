#pragma once
#include "cas_linker.hpp"
#include "http_client.hpp"
#include "json_util.hpp"
#include "schema_validator.hpp"
#include "semver.hpp"
#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace gdpm {

struct ResolvedPackage {
    std::string pkg_id;
    std::string source;
    std::string version;
    bool is_dev = false;
    bool overridden = false;
    bool auto_enable = false;
    std::string local_path;
    fs::path abs_local_path;
    bool link = false;
    std::string registry_alias;
    std::string registry_url;
    std::string store_url;
    std::string github_repo;
    std::string github_tag;
    std::string asset_id;
    std::string download_url;
    std::string archive_sha256;
    bool strip_single_root = true;
    std::string subfolder;
    std::vector<std::string> exclude;
    std::vector<std::string> executable_paths;
    std::string godot_version = ">=4.7.0 <5.0.0";
    bool requires_editor = false;
    JsonValue bin = JsonValue::object();
    JsonValue dependencies = JsonValue::object();
};

struct ResolveOutput {
    bool ok = true;
    int32_t exit_code = 0;
    std::string error_code;
    std::string error_message;
    JsonValue error_context = JsonValue::object();
    JsonValue remediation = JsonValue::array();
    std::vector<std::string> warnings;
    std::map<std::string, ResolvedPackage> packages;
};

inline bool resolve_registry_shard_url(
    const std::string& reg_url,
    const std::string& tmpl_raw,
    const std::string& pkg_id,
    std::string& out_url,
    std::string& err_out
) {
    if (!is_valid_pkg_id(pkg_id)) {
        err_out = "Invalid dependency package ID '" + pkg_id + "'";
        return false;
    }
    if (tmpl_raw.empty() || tmpl_raw.find('\0') != std::string::npos) {
        err_out = "Invalid empty or NUL packages_path_template";
        return false;
    }
    if (tmpl_raw.find("://") != std::string::npos || tmpl_raw.front() == '/' || tmpl_raw.front() == '\\' ||
        tmpl_raw.find('\\') != std::string::npos) {
        err_out = "Unsafe packages_path_template: must be a relative path";
        return false;
    }
    for (unsigned char ch : tmpl_raw) {
        if (ch <= 0x20 || ch == 0x7F) {
            err_out = "Unsafe control or whitespace character in packages_path_template";
            return false;
        }
    }
    std::string tmpl = tmpl_raw;
    size_t ph = 0;
    while ((ph = tmpl.find("{name}", ph)) != std::string::npos) {
        tmpl.replace(ph, 6, pkg_id);
        ph += pkg_id.size();
    }
    size_t tq = tmpl.find_first_of("?#");
    std::string tmpl_path = (tq == std::string::npos) ? tmpl : tmpl.substr(0, tq);
    size_t seg_pos = 0;
    while (seg_pos <= tmpl_path.size()) {
        size_t sl = tmpl_path.find('/', seg_pos);
        std::string seg = (sl == std::string::npos) ? tmpl_path.substr(seg_pos) : tmpl_path.substr(seg_pos, sl - seg_pos);
        if (seg == ".." || seg == "." || (seg.empty() && sl != std::string::npos)) {
            err_out = "Unsafe path segment in packages_path_template: " + tmpl_raw;
            return false;
        }
        if (sl == std::string::npos) break;
        seg_pos = sl + 1;
    }
    auto sc = reg_url.find("://");
    if (sc == std::string::npos) {
        err_out = "Invalid registry URL: " + reg_url;
        return false;
    }
    size_t qpos = reg_url.find_first_of("?#", sc + 3);
    std::string clean_reg = (qpos == std::string::npos) ? reg_url : reg_url.substr(0, qpos);
    size_t first_path_slash = clean_reg.find('/', sc + 3);
    std::string base;
    if (first_path_slash == std::string::npos) {
        base = clean_reg + "/";
    } else {
        size_t last_slash = clean_reg.rfind('/');
        base = clean_reg.substr(0, last_slash + 1);
    }
    std::string candidate = base + tmpl;
    if (extract_scheme_lower(reg_url) == "file") {
        if (candidate.find("..") != std::string::npos && tmpl_path.find("..") != std::string::npos) {
            err_out = "Unsafe file:// shard template traversal";
            return false;
        }
    } else {
        if (extract_scheme_lower(candidate) != extract_scheme_lower(reg_url) ||
            extract_host_port(candidate) != extract_host_port(reg_url)) {
            err_out = "packages_path_template must remain on the registry origin";
            return false;
        }
    }
    out_url = std::move(candidate);
    return true;
}

inline bool map_http_response_error(
    const HttpResponse& resp,
    const std::string& label,
    std::string& err_code,
    std::string& err_msg
) {
    if (resp.status_code == 401 || resp.status_code == 403) {
        err_code = "ERR_AUTH_REQUIRED";
        err_msg = "Authentication required for " + label;
        return true;
    }
    if (resp.status_code == 429) {
        err_code = "ERR_RATE_LIMITED";
        err_msg = "Rate limited by " + label;
        return true;
    }
    if (resp.status_code == 404) {
        err_code = "ERR_REGISTRY_NOT_FOUND";
        err_msg = "Not found at " + label;
        return true;
    }
    if (resp.status_code >= 500) {
        err_code = "ERR_UPSTREAM_5XX";
        err_msg = "Upstream 5xx from " + label;
        return true;
    }
    if (!resp.error.empty() || resp.status_code < 200 || resp.status_code >= 300) {
        err_code = "ERR_NETWORK_TIMEOUT";
        err_msg = "Fetch failed for " + label + (resp.error.empty() ? "" : ": " + resp.error);
        return true;
    }
    return false;
}

class FlatResolver {
    std::string host_godot_version_;
    std::string host_engine_flavor_;
    std::map<std::string, std::string> mirrors_;
    std::string github_token_;
    std::map<std::string, std::string> registry_tokens_;
    std::map<std::string, std::string> registry_ca_bundles_;
    long timeout_sec_ = 30;
    int max_retries_ = 3;
    std::string http_cache_dir_;
    std::map<std::string, JsonValue> index_cache_;
    std::map<std::string, JsonValue> pkg_meta_cache_;

    std::map<std::string, std::string> registry_headers(const std::string& alias) const {
        std::map<std::string, std::string> h = {{"Accept", "application/json"}};
        if (auto it = registry_tokens_.find(alias); it != registry_tokens_.end() && !it->second.empty()) {
            h["Authorization"] = "Bearer " + it->second;
        }
        return h;
    }
    std::string registry_ca(const std::string& alias) const {
        if (auto it = registry_ca_bundles_.find(alias); it != registry_ca_bundles_.end()) return it->second;
        return "";
    }

    bool fetch_pkg_meta(
        const std::string& alias,
        const std::string& reg_url,
        const std::string& pkg_id,
        JsonValue& out_meta,
        std::string& err_code,
        std::string& err_msg
    ) {
        if (!is_valid_pkg_id(pkg_id)) {
            err_code = "ERR_SCHEMA_INVALID";
            err_msg = "Invalid dependency package ID '" + pkg_id + "'";
            return false;
        }
        std::string cache_key = reg_url + "::" + pkg_id;
        if (auto it = pkg_meta_cache_.find(cache_key); it != pkg_meta_cache_.end()) {
            out_meta = it->second;
            return true;
        }
        auto hdrs = registry_headers(alias);
        std::string ca = registry_ca(alias);
        JsonValue idx_json;
        if (auto it = index_cache_.find(reg_url); it != index_cache_.end()) {
            idx_json = it->second;
        } else {
            auto resp = http_get(reg_url, hdrs, "", mirrors_, timeout_sec_, ca, max_retries_, http_cache_dir_);
            if (map_http_response_error(resp, "registry " + reg_url, err_code, err_msg)) {
                return false;
            }
            try { idx_json = parse_json(resp.body); }
            catch (...) {
                err_code = "ERR_SCHEMA_INVALID";
                err_msg = "Invalid JSON from registry: " + reg_url;
                return false;
            }
            index_cache_[reg_url] = idx_json;
        }

        if (idx_json.get_string("layout") == "inline" &&
            idx_json.at_or_null("package_details").contains(pkg_id)) {
            out_meta = idx_json.at_or_null("package_details").at_or_null(pkg_id);
            pkg_meta_cache_[cache_key] = out_meta;
            return true;
        }

        std::string tmpl = idx_json.get_string("packages_path_template", "packages/{name}.json");
        std::string shard_url;
        std::string shard_err;
        if (!resolve_registry_shard_url(reg_url, tmpl, pkg_id, shard_url, shard_err)) {
            err_code = "ERR_SCHEMA_INVALID";
            err_msg = shard_err;
            return false;
        }
        auto presp = http_get(shard_url, hdrs, "", mirrors_, timeout_sec_, ca, max_retries_, http_cache_dir_);
        if (map_http_response_error(presp, "package " + pkg_id, err_code, err_msg)) {
            return false;
        }
        try { out_meta = parse_json(presp.body); }
        catch (...) {
            err_code = "ERR_SCHEMA_INVALID";
            err_msg = "Invalid package JSON for " + pkg_id;
            return false;
        }
        pkg_meta_cache_[cache_key] = out_meta;
        return true;
    }

    bool resolve_github_release(
        const std::string& repo,
        const SemVerRange& rng,
        const std::string& pkg_id,
        std::string& best_ver,
        std::string& best_tag,
        std::string& best_dl,
        int32_t& exit_code,
        std::string& err_code,
        std::string& err_msg
    ) {
        std::string api_url = "https://api.github.com/repos/" + repo + "/releases?per_page=100";
        std::map<std::string, std::string> gh_hdrs = {{"Accept", "application/vnd.github+json"}};
        if (!github_token_.empty()) gh_hdrs["Authorization"] = "Bearer " + github_token_;
        auto resp = http_get(api_url, gh_hdrs, "", mirrors_, timeout_sec_, "", max_retries_, http_cache_dir_);
        if (map_http_response_error(resp, "GitHub Releases API for " + repo, err_code, err_msg)) {
            exit_code = 4;
            return false;
        }
        JsonValue rels;
        try {
            rels = parse_json(resp.body);
        } catch (...) {
            exit_code = 4;
            err_code = "ERR_SCHEMA_INVALID";
            err_msg = "Invalid JSON from GitHub Releases API for " + repo;
            return false;
        }
        if (!rels.is_array()) {
            exit_code = 4;
            err_code = "ERR_SCHEMA_INVALID";
            err_msg = "Expected JSON array from GitHub Releases API";
            return false;
        }
        SemVer best_sv;
        bool found = false;
        bool range_opts_prerelease = false;
        for (const auto& cl : rng.clauses) {
            for (const auto& c : cl) {
                if (!c.synthetic_upper && !c.ver.prerelease.empty()) range_opts_prerelease = true;
            }
        }
        for (const auto& rel : rels.as_array()) {
            if (rel.get_bool("draft", false)) continue;
            if (rel.get_bool("prerelease", false) && !range_opts_prerelease) continue;
            std::string tag = rel.get_string("tag_name");
            auto sv = SemVer::parse(tag);
            if (!sv || !rng.matches(*sv)) continue;
            if (!found || *sv > best_sv) {
                found = true;
                best_sv = *sv;
                best_tag = tag;
                best_ver = (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) ? tag.substr(1) : tag;
                best_dl = "https://github.com/" + repo + "/archive/refs/tags/" + tag + ".zip";
                if (rel.contains("assets") && rel.at_or_null("assets").is_array()) {
                    for (const auto& a : rel.at_or_null("assets").as_array()) {
                        std::string aname = a.get_string("name");
                        std::string asset_url = a.get_string("browser_download_url");
                        if (aname.size() > 4 && aname.substr(aname.size() - 4) == ".zip" && !asset_url.empty()) {
                            best_dl = asset_url;
                            break;
                        }
                    }
                }
            }
        }
        if (!found) {
            exit_code = 3;
            err_code = "ERR_SEMVER_CONFLICT";
            err_msg = "No matching GitHub release for '" + pkg_id + "' in " + repo;
            return false;
        }
        return true;
    }

    static fs::path safe_weakly_canonical(const fs::path& p) {
        std::error_code ec;
        auto canon = fs::weakly_canonical(p, ec);
        return ec ? p.lexically_normal() : canon;
    }

    static std::string safe_relative_generic(const fs::path& target, const fs::path& base) {
        std::error_code ec;
        auto rel = fs::relative(target, base, ec);
        return ec ? target.generic_string() : rel.generic_string();
    }

public:
    FlatResolver(std::string host_ver, std::string host_flavor,
                 std::map<std::string, std::string> mirrors = {},
                 std::string github_token = "",
                 std::map<std::string, std::string> registry_tokens = {},
                 long timeout_sec = 30,
                 std::map<std::string, std::string> registry_ca_bundles = {},
                 int max_retries = 3,
                 std::string http_cache_dir = "")
        : host_godot_version_(std::move(host_ver)),
          host_engine_flavor_(std::move(host_flavor)),
          mirrors_(std::move(mirrors)),
          github_token_(std::move(github_token)),
          registry_tokens_(std::move(registry_tokens)),
          registry_ca_bundles_(std::move(registry_ca_bundles)),
          timeout_sec_(timeout_sec),
          max_retries_(max_retries),
          http_cache_dir_(std::move(http_cache_dir)) {}

    ResolveOutput resolve(
        const fs::path& project_root,
        const JsonValue& manifest,
        const JsonValue& existing_lock,
        bool prefer_lock,
        bool offline,
        const std::set<std::string>& update_targets = {}
    ) {
        ResolveOutput out;
        auto host_sv = SemVer::parse_godot_version(host_godot_version_).value_or(SemVer{4, 7, 2, ""});
        const auto& registries = manifest.at_or_null("registries");
        const auto& overrides = manifest.at_or_null("overrides");

        struct Constraint {
            std::string requester;
            std::string range_str;
            SemVerRange range;
        };
        std::map<std::string, std::vector<Constraint>> constraints;
        std::map<std::string, std::string> source_origin;
        std::map<std::string, std::string> preferred_alias;
        std::map<std::string, JsonValue> root_specs;
        std::set<std::string> expanded_local_paths;
        std::set<std::string> resolved_non_reg_overrides;
        std::map<std::string, std::set<std::string>> excluded_versions;
        std::deque<std::string> queue;

        auto load_extraction_from_lock = [&](ResolvedPackage& rp, const JsonValue& lp, const std::string& pkg_id) {
            if (lp.contains("extraction") && lp.at_or_null("extraction").is_object()) {
                const auto& ext = lp.at_or_null("extraction");
                rp.strip_single_root = ext.get_bool("strip_single_root", rp.strip_single_root);
                if (ext.contains("subfolder") && ext.at_or_null("subfolder").is_string()) {
                    rp.subfolder = ext.get_string("subfolder");
                }
                if (ext.contains("exclude") && ext.at_or_null("exclude").is_array()) {
                    rp.exclude.clear();
                    for (const auto& ex : ext.at_or_null("exclude").as_array()) {
                        if (ex.is_string()) rp.exclude.push_back(ex.as_string());
                    }
                }
                if (ext.contains("executable_paths") && ext.at_or_null("executable_paths").is_array()) {
                    rp.executable_paths.clear();
                    for (const auto& ep : ext.at_or_null("executable_paths").as_array()) {
                        if (ep.is_string()) rp.executable_paths.push_back(ep.as_string());
                    }
                }
            }
            if (root_specs.count(pkg_id)) {
                const auto& rs = root_specs[pkg_id];
                if (rs.contains("subfolder") && rs.at_or_null("subfolder").is_string()) {
                    rp.subfolder = rs.get_string("subfolder");
                }
                if (rs.contains("exclude") && rs.at_or_null("exclude").is_array() && rp.exclude.empty()) {
                    for (const auto& ex : rs.at_or_null("exclude").as_array()) {
                        if (ex.is_string()) rp.exclude.push_back(ex.as_string());
                    }
                }
            }
            if (lp.contains("requires_editor")) rp.requires_editor = lp.get_bool("requires_editor", false);
            if (lp.contains("bin") && lp.at_or_null("bin").is_object()) rp.bin = lp.at_or_null("bin");
            if (lp.contains("godot_version") && lp.at_or_null("godot_version").is_string()) {
                rp.godot_version = lp.get_string("godot_version");
            }
        };

        auto enqueue_override_if_object = [&](const std::string& pkg_id) -> bool {
            if (!overrides.is_object() || !overrides.contains(pkg_id)) return false;
            const auto& ov = overrides.at_or_null(pkg_id);
            if (!ov.is_object()) return false;
            std::string ov_src = ov.get_string("source", "registry");
            if (ov_src == "local" || ov_src == "github" || ov_src == "assetlib" || ov_src == "asset_store") {
                queue.push_back(pkg_id);
                return true;
            }
            return false;
        };

        auto validate_transitive_id = [&](const std::string& dep_id, const std::string& requester) -> bool {
            if (is_valid_pkg_id(dep_id)) return true;
            out.ok = false;
            out.exit_code = 4;
            out.error_code = "ERR_SCHEMA_INVALID";
            out.error_message = "Invalid dependency package ID '" + dep_id + "' declared by '" + requester + "'";
            return false;
        };

        auto check_or_record_origin = [&](const std::string& pkg_id, const std::string& orig_key) -> bool {
            if (overrides.is_object() && overrides.contains(pkg_id)) return true;
            if (source_origin.count(pkg_id) && source_origin[pkg_id] != orig_key) {
                out.ok = false;
                out.exit_code = 3;
                out.error_code = "ERR_SOURCE_CONFLICT";
                out.error_message = "Conflicting sources for '" + pkg_id + "': " + source_origin[pkg_id] + " vs " + orig_key;
                return false;
            }
            source_origin[pkg_id] = orig_key;
            return true;
        };

        auto seed_local_tree = [&](const std::string& root_id, const fs::path& root_abs, const JsonValue& root_spec, bool is_override) {
            std::vector<std::string> active_stack;
            auto dfs = [&](auto&& self, const std::string& cur_pkg, const fs::path& cur_dir, const std::string& cur_rel, const JsonValue& cur_spec, bool cur_ov) -> bool {
                std::string canon_str = cur_dir.string();
                if (std::find(active_stack.begin(), active_stack.end(), canon_str) != active_stack.end()) {
                    out.warnings.push_back("Circular local dependency detected: " + cur_pkg);
                    return true;
                }
                if (!out.packages.count(cur_pkg)) {
                    ResolvedPackage rp;
                    rp.pkg_id = cur_pkg;
                    rp.source = "local";
                    rp.version = "0.0.0-local";
                    rp.local_path = cur_rel;
                    rp.abs_local_path = cur_dir;
                    rp.link = cur_spec.get_bool("link", false);
                    rp.auto_enable = cur_spec.get_bool("auto_enable", false);
                    rp.overridden = cur_ov;
                    out.packages[cur_pkg] = rp;
                }
                if (!expanded_local_paths.insert(canon_str).second) {
                    return true;
                }
                active_stack.push_back(canon_str);
                std::string lmraw;
                if (read_file_text(cur_dir / "godot.json", lmraw)) {
                    JsonValue lm;
                    bool parsed = false;
                    try { lm = parse_json(lmraw); parsed = true; } catch (...) {}
                    if (parsed && lm.contains("dependencies") && lm.at_or_null("dependencies").is_object()) {
                        for (const auto& [sub_id, sub_spec] : lm.at_or_null("dependencies").as_object()) {
                            if (!validate_transitive_id(sub_id, cur_pkg)) {
                                active_stack.pop_back();
                                return false;
                            }
                            if (overrides.is_object() && overrides.contains(sub_id) && overrides.at_or_null(sub_id).is_object()) {
                                std::string ov_src = overrides.at_or_null(sub_id).get_string("source", "registry");
                                if (ov_src != "registry") {
                                    out.packages[cur_pkg].dependencies.as_object_mut()[sub_id] = ov_src;
                                    queue.push_back(sub_id);
                                    continue;
                                }
                            }
                            std::string sub_src = sub_spec.get_string("source", "registry");
                            if (sub_src == "local") {
                                std::string sub_rel = sub_spec.get_string("path");
                                fs::path sub_abs = safe_weakly_canonical(cur_dir / sub_rel);
                                std::error_code sub_ec;
                                if (!fs::exists(sub_abs, sub_ec)) {
                                    out.ok = false; out.exit_code = 6;
                                    out.error_code = "ERR_LOCAL_DEP_MISSING";
                                    out.error_message = "Nested local dependency not found: " + sub_abs.string();
                                    active_stack.pop_back();
                                    return false;
                                }
                                if (!check_or_record_origin(sub_id, "local:" + sub_abs.string())) {
                                    active_stack.pop_back();
                                    return false;
                                }
                                out.packages[cur_pkg].dependencies.as_object_mut()[sub_id] = "local:" + sub_rel;
                                if (!self(self, sub_id, sub_abs, safe_relative_generic(sub_abs, project_root), sub_spec, false)) {
                                    active_stack.pop_back();
                                    return false;
                                }
                            } else if (sub_src == "registry") {
                                std::string rstr = sub_spec.get_string("version");
                                auto rng = SemVerRange::parse(rstr);
                                if (!rng) {
                                    out.ok = false; out.exit_code = 2; out.error_code = "ERR_MANIFEST_INVALID";
                                    out.error_message = "Invalid SemVer range: " + rstr;
                                    active_stack.pop_back();
                                    return false;
                                }
                                std::string sub_alias = sub_spec.get_string("registry", "default");
                                if (registries.contains(sub_alias)) {
                                    if (!check_or_record_origin(sub_id, "registry:" + registries.get_string(sub_alias))) {
                                        active_stack.pop_back();
                                        return false;
                                    }
                                    if (!preferred_alias.count(sub_id)) preferred_alias[sub_id] = sub_alias;
                                }
                                constraints[sub_id].push_back({cur_pkg, rstr, *rng});
                                out.packages[cur_pkg].dependencies.as_object_mut()[sub_id] = rstr;
                                queue.push_back(sub_id);
                            }
                        }
                    }
                }
                active_stack.pop_back();
                return true;
            };
            return dfs(dfs, root_id, root_abs, root_spec.get_string("path"), root_spec, is_override);
        };

        auto seed_map = [&](const std::string& field) {
            if (!manifest.contains(field) || !manifest.at_or_null(field).is_object()) return;
            for (const auto& [pkg_id, spec] : manifest.at_or_null(field).as_object()) {
                if (!validate_transitive_id(pkg_id, "root")) return;
                root_specs[pkg_id] = spec;

                if (enqueue_override_if_object(pkg_id)) {
                    continue;
                }

                std::string src = spec.get_string("source", "registry");
                if (src == "local") {
                    std::string rel = spec.get_string("path");
                    fs::path abs_p = safe_weakly_canonical(project_root / rel);
                    std::error_code ec;
                    if (!fs::exists(abs_p, ec)) {
                        out.ok = false; out.exit_code = 6;
                        out.error_code = "ERR_LOCAL_DEP_MISSING";
                        out.error_message = "Local dependency path not found: " + abs_p.string();
                        return;
                    }
                    if (!check_or_record_origin(pkg_id, "local:" + abs_p.string())) return;
                    if (!seed_local_tree(pkg_id, abs_p, spec, false)) return;
                    continue;
                }

                if (src == "asset_store") {
                    std::string store_url = spec.get_string("store_url");
                    std::string bridge_alias = spec.get_string("registry", "default");
                    if (!check_or_record_origin(pkg_id, "asset_store:" + store_url)) return;
                    if (offline) {
                        if (!existing_lock.is_object() || !existing_lock.at_or_null("packages").contains(pkg_id)) {
                            out.ok = false; out.exit_code = 4; out.error_code = "ERR_NETWORK_TIMEOUT";
                            out.error_message = "Offline mode: asset_store package '" + pkg_id + "' not in godot-lock.json";
                            return;
                        }
                        const auto& lp = existing_lock.at_or_null("packages").at_or_null(pkg_id);
                        ResolvedPackage rp;
                        rp.pkg_id = pkg_id;
                        rp.source = "asset_store";
                        rp.store_url = store_url;
                        rp.version = lp.get_string("version");
                        rp.registry_alias = lp.at_or_null("resolved_from").get_string("bridge_registry", bridge_alias);
                        rp.registry_url = lp.at_or_null("resolved_from").get_string("bridge_registry_url");
                        rp.download_url = lp.at_or_null("download").get_string("url");
                        rp.archive_sha256 = lp.at_or_null("download").get_string("archive_sha256");
                        rp.strip_single_root = true;
                        rp.auto_enable = spec.get_bool("auto_enable", lp.get_bool("auto_enable", false));
                        rp.dependencies = lp.at_or_null("dependencies");
                        load_extraction_from_lock(rp, lp, pkg_id);
                        out.packages[pkg_id] = rp;
                        if (rp.dependencies.is_object()) {
                            for (const auto& [tdep, _] : rp.dependencies.as_object()) {
                                if (!validate_transitive_id(tdep, pkg_id)) return;
                                if (!preferred_alias.count(tdep)) preferred_alias[tdep] = rp.registry_alias;
                                queue.push_back(tdep);
                            }
                        }
                        continue;
                    }
                    std::string rstr = spec.get_string("version");
                    auto rng = SemVerRange::parse(rstr);
                    if (!rng) {
                        out.ok = false; out.exit_code = 2;
                        out.error_code = "ERR_MANIFEST_INVALID";
                        out.error_message = "Invalid SemVer range for '" + pkg_id + "': " + rstr;
                        return;
                    }
                    bool keep_lock = (prefer_lock || (!update_targets.empty() && !update_targets.count(pkg_id))) &&
                                     existing_lock.is_object() && existing_lock.at_or_null("packages").contains(pkg_id);
                    if (keep_lock) {
                        const auto& lp = existing_lock.at_or_null("packages").at_or_null(pkg_id);
                        auto lsv = SemVer::parse(lp.get_string("version"));
                        if (lp.get_string("source") == "asset_store" && lsv && rng->matches(*lsv) &&
                            lp.at_or_null("resolved_from").get_string("store_url", store_url) == store_url) {
                            ResolvedPackage rp;
                            rp.pkg_id = pkg_id; rp.source = "asset_store"; rp.store_url = store_url;
                            rp.version = lp.get_string("version");
                            rp.registry_alias = lp.at_or_null("resolved_from").get_string("bridge_registry", bridge_alias);
                            rp.registry_url = lp.at_or_null("resolved_from").get_string("bridge_registry_url");
                            rp.download_url = lp.at_or_null("download").get_string("url");
                            rp.archive_sha256 = lp.at_or_null("download").get_string("archive_sha256");
                            rp.strip_single_root = true;
                            rp.auto_enable = spec.get_bool("auto_enable", lp.get_bool("auto_enable", false));
                            rp.dependencies = lp.at_or_null("dependencies");
                            load_extraction_from_lock(rp, lp, pkg_id);
                            out.packages[pkg_id] = rp;
                            if (rp.dependencies.is_object()) {
                                for (const auto& [tdep, trv] : rp.dependencies.as_object()) {
                                    if (!validate_transitive_id(tdep, pkg_id)) return;
                                    auto trng = SemVerRange::parse(trv.as_string());
                                    if (!trng) continue;
                                    if (!preferred_alias.count(tdep)) preferred_alias[tdep] = rp.registry_alias;
                                    constraints[tdep].push_back({pkg_id + "@" + rp.version, trv.as_string(), *trng});
                                    queue.push_back(tdep);
                                }
                            }
                            continue;
                        }
                    }
                    if (!registries.contains(bridge_alias)) {
                        out.ok = false; out.exit_code = 4;
                        out.error_code = "ERR_UNSUPPORTED_OPERATION";
                        out.error_message = "New Godot Asset Store Beta API is experimental; configure a static bridge registry or use source='github'";
                        return;
                    }
                    std::string bridge_url = registries.get_string(bridge_alias);
                    JsonValue pkg_meta;
                    std::string ecode;
                    std::string emsg;
                    if (!fetch_pkg_meta(bridge_alias, bridge_url, pkg_id, pkg_meta, ecode, emsg)) {
                        out.ok = false; out.exit_code = 4;
                        out.error_code = (ecode == "ERR_REGISTRY_NOT_FOUND") ? "ERR_UNSUPPORTED_OPERATION" : ecode;
                        out.error_message = (ecode == "ERR_REGISTRY_NOT_FOUND")
                            ? ("Asset Store package '" + pkg_id + "' has no static bridge entry in registry '" + bridge_alias + "'")
                            : emsg;
                        return;
                    }
                    std::string meta_store_url = pkg_meta.get_string("store_url");
                    if (!meta_store_url.empty() && !store_url.empty() && meta_store_url != store_url) {
                        out.ok = false; out.exit_code = 3;
                        out.error_code = "ERR_SOURCE_CONFLICT";
                        out.error_message = "Asset Store bridge store_url mismatch for '" + pkg_id + "'";
                        return;
                    }
                    std::string best_ver;
                    SemVer best_sv;
                    JsonValue best_vmeta;
                    bool found = false;
                    for (const auto& [vstr, vmeta] : pkg_meta.at_or_null("versions").as_object()) {
                        if (vmeta.get_bool("yanked", false)) continue;
                        auto sv = SemVer::parse(vstr);
                        if (!sv || !rng->matches(*sv)) continue;
                        std::string gv_str = vmeta.get_string("godot_version", ">=4.7.0 <5.0.0");
                        auto gvr = SemVerRange::parse(gv_str);
                        if (!gvr) {
                            out.ok = false; out.exit_code = 4; out.error_code = "ERR_SCHEMA_INVALID";
                            out.error_message = "Invalid godot_version constraint '" + gv_str + "' for '" + pkg_id + "@" + vstr + "'";
                            return;
                        }
                        if (!gvr->matches(host_sv)) continue;
                        std::string vf = vmeta.get_string("engine_flavor", "any");
                        if (vf != "any" && vf != host_engine_flavor_) continue;
                        if (!found || *sv > best_sv) {
                            found = true; best_sv = *sv; best_ver = vstr; best_vmeta = vmeta;
                        }
                    }
                    if (!found) {
                        out.ok = false; out.exit_code = 3;
                        out.error_code = "ERR_SEMVER_CONFLICT";
                        out.error_message = "No compatible bridged Asset Store version for '" + pkg_id + "' matching '" + rstr + "'";
                        return;
                    }
                    ResolvedPackage rp;
                    rp.pkg_id = pkg_id;
                    rp.source = "asset_store";
                    rp.store_url = store_url;
                    rp.version = best_ver;
                    rp.registry_alias = bridge_alias;
                    rp.registry_url = bridge_url;
                    rp.download_url = best_vmeta.get_string("download_url");
                    rp.archive_sha256 = best_vmeta.get_string("archive_sha256");
                    rp.strip_single_root = best_vmeta.get_bool("strip_single_root", true);
                    rp.subfolder = spec.get_string("subfolder", best_vmeta.get_string("subfolder", ""));
                    rp.auto_enable = spec.get_bool("auto_enable", false);
                    rp.godot_version = best_vmeta.get_string("godot_version", ">=4.7.0 <5.0.0");
                    rp.dependencies = best_vmeta.contains("dependencies") ? best_vmeta.at_or_null("dependencies") : JsonValue::object();
                    out.packages[pkg_id] = rp;
                    if (rp.dependencies.is_object()) {
                        for (const auto& [tdep, trange_val] : rp.dependencies.as_object()) {
                            if (!validate_transitive_id(tdep, pkg_id + "@" + best_ver)) return;
                            auto trng = SemVerRange::parse(trange_val.as_string());
                            if (!trng) {
                                out.ok = false; out.exit_code = 4; out.error_code = "ERR_SCHEMA_INVALID";
                                out.error_message = "Invalid transitive SemVer range '" + trange_val.as_string() + "' for '" + tdep + "'";
                                return;
                            }
                            if (!check_or_record_origin(tdep, "registry:" + bridge_url)) return;
                            if (!preferred_alias.count(tdep)) preferred_alias[tdep] = bridge_alias;
                            constraints[tdep].push_back({pkg_id + "@" + best_ver, trange_val.as_string(), *trng});
                            queue.push_back(tdep);
                        }
                    }
                    continue;
                }

                if (src == "assetlib") {
                    std::string aid = spec.get_string("asset_id");
                    if (aid.empty()) {
                        out.ok = false; out.exit_code = 2; out.error_code = "ERR_MANIFEST_INVALID";
                        out.error_message = "Missing asset_id for assetlib package '" + pkg_id + "'"; return;
                    }
                    if (!check_or_record_origin(pkg_id, "assetlib:" + aid)) return;
                    if (offline) {
                        if (!existing_lock.is_object() || !existing_lock.at_or_null("packages").contains(pkg_id)) {
                            out.ok = false; out.exit_code = 4; out.error_code = "ERR_NETWORK_TIMEOUT";
                            out.error_message = "Offline mode: assetlib package '" + pkg_id + "' not in godot-lock.json"; return;
                        }
                        const auto& lp = existing_lock.at_or_null("packages").at_or_null(pkg_id);
                        ResolvedPackage rp;
                        rp.pkg_id = pkg_id; rp.source = "assetlib"; rp.asset_id = aid;
                        rp.version = lp.get_string("version", spec.get_string("version", "1.0.0"));
                        rp.download_url = lp.at_or_null("download").get_string("url");
                        rp.archive_sha256 = lp.at_or_null("download").get_string("archive_sha256");
                        rp.strip_single_root = true;
                        rp.auto_enable = spec.get_bool("auto_enable", lp.get_bool("auto_enable", false));
                        load_extraction_from_lock(rp, lp, pkg_id);
                        out.packages[pkg_id] = std::move(rp);
                        continue;
                    }
                    bool keep_lock = (prefer_lock || (!update_targets.empty() && !update_targets.count(pkg_id))) &&
                                     existing_lock.is_object() && existing_lock.at_or_null("packages").contains(pkg_id);
                    if (keep_lock) {
                        const auto& lp = existing_lock.at_or_null("packages").at_or_null(pkg_id);
                        if (lp.get_string("source") == "assetlib" &&
                            lp.at_or_null("resolved_from").get_string("asset_id") == aid) {
                            ResolvedPackage rp;
                            rp.pkg_id = pkg_id; rp.source = "assetlib"; rp.asset_id = aid;
                            rp.version = lp.get_string("version");
                            rp.download_url = lp.at_or_null("download").get_string("url");
                            rp.archive_sha256 = lp.at_or_null("download").get_string("archive_sha256");
                            rp.strip_single_root = true;
                            rp.auto_enable = spec.get_bool("auto_enable", lp.get_bool("auto_enable", false));
                            load_extraction_from_lock(rp, lp, pkg_id);
                            out.packages[pkg_id] = std::move(rp);
                            continue;
                        }
                    }
                    std::string api_base = registries.contains("assetlib") ? registries.get_string("assetlib") : "https://godotengine.org/asset-library/api";
                    if (!api_base.empty() && api_base.back() == '/') api_base.pop_back();
                    auto resp = http_get(api_base + "/asset/" + aid, {{"Accept", "application/json"}}, "", mirrors_, timeout_sec_, "", max_retries_, http_cache_dir_);
                    if (map_http_response_error(resp, "AssetLib API asset_id=" + aid, out.error_code, out.error_message)) {
                        out.ok = false; out.exit_code = 4; return;
                    }
                    JsonValue aj;
                    try {
                        aj = parse_json(resp.body);
                    } catch (...) {
                        out.ok = false; out.exit_code = 4;
                        out.error_code = "ERR_SCHEMA_INVALID";
                        out.error_message = "Invalid JSON from AssetLib API for asset_id=" + aid;
                        return;
                    }
                    ResolvedPackage rp;
                    rp.pkg_id = pkg_id; rp.source = "assetlib"; rp.asset_id = aid;
                    rp.registry_url = api_base + "/asset/" + aid;
                    rp.version = aj.get_string("version_string", spec.get_string("version", "1.0.0"));
                    rp.download_url = aj.get_string("download_url");
                    rp.strip_single_root = true;
                    rp.subfolder = spec.get_string("subfolder", "");
                    rp.auto_enable = spec.get_bool("auto_enable", false);
                    out.packages[pkg_id] = std::move(rp);
                    continue;
                }

                if (src == "github") {
                    std::string repo = spec.get_string("repo");
                    std::string rstr = spec.get_string("version");
                    auto rng = SemVerRange::parse(rstr);
                    if (!rng || repo.empty()) {
                        out.ok = false; out.exit_code = 2; out.error_code = "ERR_MANIFEST_INVALID";
                        out.error_message = "Invalid github repo or SemVer range for '" + pkg_id + "'"; return;
                    }
                    if (!check_or_record_origin(pkg_id, "github:" + repo)) return;
                    if (offline) {
                        if (!existing_lock.is_object() || !existing_lock.at_or_null("packages").contains(pkg_id)) {
                            out.ok = false; out.exit_code = 4; out.error_code = "ERR_NETWORK_TIMEOUT";
                            out.error_message = "Offline mode: github package '" + pkg_id + "' not in godot-lock.json"; return;
                        }
                        const auto& lp = existing_lock.at_or_null("packages").at_or_null(pkg_id);
                        ResolvedPackage rp;
                        rp.pkg_id = pkg_id; rp.source = "github"; rp.version = lp.get_string("version");
                        rp.github_repo = repo;
                        rp.github_tag = lp.at_or_null("resolved_from").get_string("tag");
                        rp.download_url = lp.at_or_null("download").get_string("url");
                        rp.archive_sha256 = lp.at_or_null("download").get_string("archive_sha256");
                        rp.strip_single_root = true;
                        rp.auto_enable = spec.get_bool("auto_enable", lp.get_bool("auto_enable", false));
                        load_extraction_from_lock(rp, lp, pkg_id);
                        out.packages[pkg_id] = std::move(rp);
                        continue;
                    }
                    bool keep_lock = (prefer_lock || (!update_targets.empty() && !update_targets.count(pkg_id))) &&
                                     existing_lock.is_object() && existing_lock.at_or_null("packages").contains(pkg_id);
                    if (keep_lock) {
                        const auto& lp = existing_lock.at_or_null("packages").at_or_null(pkg_id);
                        auto lsv = SemVer::parse(lp.get_string("version"));
                        if (lp.get_string("source") == "github" &&
                            lp.at_or_null("resolved_from").get_string("repo") == repo &&
                            lsv && rng->matches(*lsv)) {
                            ResolvedPackage rp;
                            rp.pkg_id = pkg_id; rp.source = "github"; rp.version = lp.get_string("version");
                            rp.github_repo = repo;
                            rp.github_tag = lp.at_or_null("resolved_from").get_string("tag");
                            rp.download_url = lp.at_or_null("download").get_string("url");
                            rp.archive_sha256 = lp.at_or_null("download").get_string("archive_sha256");
                            rp.strip_single_root = true;
                            rp.auto_enable = spec.get_bool("auto_enable", lp.get_bool("auto_enable", false));
                            load_extraction_from_lock(rp, lp, pkg_id);
                            out.packages[pkg_id] = std::move(rp);
                            continue;
                        }
                    }
                    std::string best_ver, best_tag, best_dl;
                    if (!resolve_github_release(repo, *rng, pkg_id, best_ver, best_tag, best_dl, out.exit_code, out.error_code, out.error_message)) {
                        out.ok = false; return;
                    }
                    ResolvedPackage rp;
                    rp.pkg_id = pkg_id; rp.source = "github"; rp.version = best_ver;
                    rp.github_repo = repo; rp.github_tag = best_tag;
                    rp.registry_url = "https://api.github.com/repos/" + repo + "/releases?per_page=100";
                    rp.download_url = best_dl; rp.strip_single_root = true;
                    rp.subfolder = spec.get_string("subfolder", "");
                    if (spec.contains("exclude") && spec.at_or_null("exclude").is_array()) {
                        for (const auto& ex : spec.at_or_null("exclude").as_array()) rp.exclude.push_back(ex.as_string());
                    }
                    rp.auto_enable = spec.get_bool("auto_enable", false);
                    out.packages[pkg_id] = std::move(rp);
                    continue;
                }

                if (src == "registry") {
                    std::string rstr = spec.get_string("version");
                    auto rng = SemVerRange::parse(rstr);
                    if (!rng) {
                        out.ok = false; out.exit_code = 2;
                        out.error_code = "ERR_MANIFEST_INVALID";
                        out.error_message = "Invalid SemVer range for '" + pkg_id + "': " + rstr;
                        return;
                    }
                    std::string alias = spec.get_string("registry", "default");
                    if (!registries.contains(alias)) {
                        out.ok = false; out.exit_code = 2;
                        out.error_code = "ERR_MANIFEST_INVALID";
                        out.error_message = "Unknown registry alias '" + alias + "' for '" + pkg_id + "'";
                        return;
                    }
                    if (!check_or_record_origin(pkg_id, "registry:" + registries.get_string(alias))) return;
                    preferred_alias[pkg_id] = alias;
                    constraints[pkg_id].push_back({"root", rstr, *rng});
                    queue.push_back(pkg_id);
                }
            }
        };

        seed_map("dependencies");
        if (!out.ok) return out;
        seed_map("dev_dependencies");
        if (!out.ok) return out;

        std::set<std::string> expanded_version_key;
        int guard_iters = 0;
        constexpr int kMaxResolveIters = 1000;
        while (!queue.empty()) {
            if (++guard_iters > kMaxResolveIters) {
                out.ok = false;
                out.exit_code = 3;
                out.error_code = "ERR_SEMVER_CONFLICT";
                out.error_message = "Dependency resolution exceeded iteration limit (" + std::to_string(kMaxResolveIters) + ")";
                return out;
            }
            std::string pkg_id = queue.front();
            queue.pop_front();

            std::string alias = "default";
            if (root_specs.count(pkg_id) && root_specs[pkg_id].contains("registry")) {
                alias = root_specs[pkg_id].get_string("registry", "default");
            } else if (preferred_alias.count(pkg_id)) {
                alias = preferred_alias[pkg_id];
            }

            bool is_overridden = false;
            std::optional<SemVerRange> override_range;
            if (overrides.is_object() && overrides.contains(pkg_id)) {
                const auto& ov = overrides.at_or_null(pkg_id);
                if (ov.is_string()) {
                    override_range = SemVerRange::parse(ov.as_string());
                    is_overridden = true;
                } else if (ov.is_object()) {
                    std::string ov_source = ov.get_string("source", "registry");
                    if (ov_source == "local") {
                        if (resolved_non_reg_overrides.count(pkg_id)) continue;
                        resolved_non_reg_overrides.insert(pkg_id);
                        std::string ov_rel = ov.get_string("path");
                        fs::path ov_abs = safe_weakly_canonical(project_root / ov_rel);
                        std::error_code ov_ec;
                        if (!fs::exists(ov_abs, ov_ec)) {
                            out.ok = false; out.exit_code = 6;
                            out.error_code = "ERR_LOCAL_DEP_MISSING";
                            out.error_message = "Local override path not found for '" + pkg_id + "': " + ov_abs.string();
                            return out;
                        }
                        if (!seed_local_tree(pkg_id, ov_abs, ov, true)) return out;
                        out.packages[pkg_id].auto_enable = ov.get_bool("auto_enable", root_specs.count(pkg_id) ? root_specs[pkg_id].get_bool("auto_enable", false) : false);
                        out.packages[pkg_id].overridden = true;
                        out.warnings.push_back("Override for '" + pkg_id + "' redirects to local path '" + ov_rel + "'");
                        continue;
                    }
                    if (ov_source == "github") {
                        if (resolved_non_reg_overrides.count(pkg_id)) continue;
                        resolved_non_reg_overrides.insert(pkg_id);
                        std::string ov_repo = ov.get_string("repo");
                        std::string ov_ver_str = ov.get_string("version");
                        auto ov_range = SemVerRange::parse(ov_ver_str);
                        if (!ov_range || ov_repo.empty()) {
                            out.ok = false; out.exit_code = 2;
                            out.error_code = "ERR_MANIFEST_INVALID";
                            out.error_message = "Invalid github override for '" + pkg_id + "'";
                            return out;
                        }
                        if (offline) {
                            if (!existing_lock.is_object() || !existing_lock.at_or_null("packages").contains(pkg_id)) {
                                out.ok = false; out.exit_code = 4; out.error_code = "ERR_NETWORK_TIMEOUT";
                                out.error_message = "Offline mode: github override '" + pkg_id + "' not in godot-lock.json";
                                return out;
                            }
                            const auto& lp = existing_lock.at_or_null("packages").at_or_null(pkg_id);
                            ResolvedPackage rp;
                            rp.pkg_id = pkg_id; rp.source = "github"; rp.version = lp.get_string("version");
                            rp.github_repo = ov_repo;
                            rp.github_tag = lp.at_or_null("resolved_from").get_string("tag");
                            rp.download_url = lp.at_or_null("download").get_string("url");
                            rp.archive_sha256 = lp.at_or_null("download").get_string("archive_sha256");
                            rp.strip_single_root = true;
                            rp.auto_enable = ov.get_bool("auto_enable", false);
                            rp.overridden = true;
                            load_extraction_from_lock(rp, lp, pkg_id);
                            if (ov.contains("exclude") && ov.at_or_null("exclude").is_array()) {
                                rp.exclude.clear();
                                for (const auto& ex : ov.at_or_null("exclude").as_array()) rp.exclude.push_back(ex.as_string());
                            }
                            out.packages[pkg_id] = std::move(rp);
                            continue;
                        }
                        std::string best_ver, best_tag, best_dl;
                        if (!resolve_github_release(ov_repo, *ov_range, pkg_id, best_ver, best_tag, best_dl, out.exit_code, out.error_code, out.error_message)) {
                            out.ok = false; return out;
                        }
                        ResolvedPackage rp;
                        rp.pkg_id = pkg_id; rp.source = "github"; rp.version = best_ver;
                        rp.github_repo = ov_repo; rp.github_tag = best_tag;
                        rp.registry_url = "https://api.github.com/repos/" + ov_repo + "/releases?per_page=100";
                        rp.download_url = best_dl; rp.strip_single_root = true;
                        rp.subfolder = ov.get_string("subfolder", "");
                        if (ov.contains("exclude") && ov.at_or_null("exclude").is_array()) {
                            for (const auto& ex : ov.at_or_null("exclude").as_array()) rp.exclude.push_back(ex.as_string());
                        }
                        rp.auto_enable = ov.get_bool("auto_enable", false);
                        rp.overridden = true;
                        out.packages[pkg_id] = std::move(rp);
                        out.warnings.push_back("Override for '" + pkg_id + "' redirects to github:" + ov_repo + "@" + best_ver);
                        continue;
                    }
                    if (ov_source == "assetlib") {
                        if (resolved_non_reg_overrides.count(pkg_id)) continue;
                        resolved_non_reg_overrides.insert(pkg_id);
                        std::string aid = ov.get_string("asset_id");
                        if (offline) {
                            if (!existing_lock.is_object() || !existing_lock.at_or_null("packages").contains(pkg_id)) {
                                out.ok = false; out.exit_code = 4; out.error_code = "ERR_NETWORK_TIMEOUT";
                                out.error_message = "Offline mode: assetlib override '" + pkg_id + "' not in godot-lock.json";
                                return out;
                            }
                            const auto& lp = existing_lock.at_or_null("packages").at_or_null(pkg_id);
                            ResolvedPackage rp;
                            rp.pkg_id = pkg_id; rp.source = "assetlib"; rp.asset_id = aid;
                            rp.version = lp.get_string("version");
                            rp.download_url = lp.at_or_null("download").get_string("url");
                            rp.archive_sha256 = lp.at_or_null("download").get_string("archive_sha256");
                            rp.overridden = true;
                            load_extraction_from_lock(rp, lp, pkg_id);
                            out.packages[pkg_id] = std::move(rp);
                            continue;
                        }
                        std::string api_base = registries.contains("assetlib") ? registries.get_string("assetlib") : "https://godotengine.org/asset-library/api";
                        if (!api_base.empty() && api_base.back() == '/') api_base.pop_back();
                        auto resp = http_get(api_base + "/asset/" + aid, {{"Accept", "application/json"}}, "", mirrors_, timeout_sec_, "", max_retries_, http_cache_dir_);
                        if (map_http_response_error(resp, "AssetLib API asset_id=" + aid, out.error_code, out.error_message)) {
                            out.ok = false; out.exit_code = 4; return out;
                        }
                        JsonValue aj;
                        try { aj = parse_json(resp.body); } catch (...) {
                            out.ok = false; out.exit_code = 4; out.error_code = "ERR_SCHEMA_INVALID";
                            out.error_message = "Invalid JSON from AssetLib API for asset_id=" + aid;
                            return out;
                        }
                        ResolvedPackage rp;
                        rp.pkg_id = pkg_id; rp.source = "assetlib"; rp.asset_id = aid;
                        rp.registry_url = api_base + "/asset/" + aid;
                        rp.version = aj.get_string("version_string", ov.get_string("version", "1.0.0"));
                        rp.download_url = aj.get_string("download_url");
                        rp.strip_single_root = true;
                        rp.subfolder = ov.get_string("subfolder", "");
                        rp.auto_enable = ov.get_bool("auto_enable", false);
                        rp.overridden = true;
                        out.packages[pkg_id] = std::move(rp);
                        continue;
                    }
                    if (ov_source == "asset_store") {
                        if (resolved_non_reg_overrides.count(pkg_id)) continue;
                        resolved_non_reg_overrides.insert(pkg_id);
                        std::string store_url = ov.get_string("store_url");
                        std::string b_alias = ov.get_string("registry", "default");
                        if (offline) {
                            if (!existing_lock.is_object() || !existing_lock.at_or_null("packages").contains(pkg_id)) {
                                out.ok = false; out.exit_code = 4; out.error_code = "ERR_NETWORK_TIMEOUT";
                                out.error_message = "Offline mode: asset_store override '" + pkg_id + "' not in godot-lock.json";
                                return out;
                            }
                            const auto& lp = existing_lock.at_or_null("packages").at_or_null(pkg_id);
                            ResolvedPackage rp;
                            rp.pkg_id = pkg_id; rp.source = "asset_store"; rp.store_url = store_url;
                            rp.version = lp.get_string("version");
                            rp.registry_alias = lp.at_or_null("resolved_from").get_string("bridge_registry", b_alias);
                            rp.registry_url = lp.at_or_null("resolved_from").get_string("bridge_registry_url");
                            rp.download_url = lp.at_or_null("download").get_string("url");
                            rp.archive_sha256 = lp.at_or_null("download").get_string("archive_sha256");
                            rp.overridden = true;
                            load_extraction_from_lock(rp, lp, pkg_id);
                            out.packages[pkg_id] = std::move(rp);
                            continue;
                        }
                        if (!registries.contains(b_alias)) {
                            out.ok = false; out.exit_code = 4; out.error_code = "ERR_UNSUPPORTED_OPERATION";
                            out.error_message = "Asset Store override requires a configured static bridge registry";
                            return out;
                        }
                        std::string b_url = registries.get_string(b_alias);
                        JsonValue pm; std::string ec, em;
                        if (!fetch_pkg_meta(b_alias, b_url, pkg_id, pm, ec, em)) {
                            out.ok = false; out.exit_code = 4; out.error_code = ec; out.error_message = em;
                            return out;
                        }
                        auto ov_rng = SemVerRange::parse(ov.get_string("version"));
                        if (!ov_rng) {
                            out.ok = false; out.exit_code = 2; out.error_code = "ERR_MANIFEST_INVALID";
                            out.error_message = "Invalid SemVer range in asset_store override for '" + pkg_id + "'";
                            return out;
                        }
                        std::string bver; SemVer bsv; JsonValue bvm; bool found = false;
                        for (const auto& [vs, vm] : pm.at_or_null("versions").as_object()) {
                            if (vm.get_bool("yanked", false)) continue;
                            auto sv = SemVer::parse(vs);
                            if (!sv || !ov_rng->matches(*sv)) continue;
                            if (!found || *sv > bsv) { found = true; bsv = *sv; bver = vs; bvm = vm; }
                        }
                        if (!found) {
                            out.ok = false; out.exit_code = 3; out.error_code = "ERR_SEMVER_CONFLICT";
                            out.error_message = "No matching asset_store override version for '" + pkg_id + "'";
                            return out;
                        }
                        ResolvedPackage rp;
                        rp.pkg_id = pkg_id; rp.source = "asset_store"; rp.store_url = store_url;
                        rp.version = bver; rp.registry_alias = b_alias; rp.registry_url = b_url;
                        rp.download_url = bvm.get_string("download_url");
                        rp.archive_sha256 = bvm.get_string("archive_sha256");
                        rp.overridden = true;
                        rp.subfolder = ov.get_string("subfolder", bvm.get_string("subfolder", ""));
                        rp.auto_enable = ov.get_bool("auto_enable", false);
                        out.packages[pkg_id] = std::move(rp);
                        continue;
                    }
                    if (ov_source == "registry") {
                        if (ov.contains("registry")) alias = ov.get_string("registry");
                        if (ov.contains("version")) override_range = SemVerRange::parse(ov.get_string("version"));
                        is_overridden = true;
                    }
                }
            }

            if (!registries.contains(alias)) {
                out.ok = false; out.exit_code = 2; out.error_code = "ERR_MANIFEST_INVALID";
                out.error_message = "Missing registry '" + alias + "' for transitive package '" + pkg_id + "'";
                return out;
            }
            std::string reg_url = registries.get_string(alias);

            if (offline) {
                if (!existing_lock.is_object() || !existing_lock.at_or_null("packages").contains(pkg_id)) {
                    out.ok = false; out.exit_code = 4; out.error_code = "ERR_NETWORK_TIMEOUT";
                    out.error_message = "Offline mode: package '" + pkg_id + "' not in godot-lock.json";
                    return out;
                }
                const auto& lp = existing_lock.at_or_null("packages").at_or_null(pkg_id);
                ResolvedPackage rp;
                rp.pkg_id = pkg_id; rp.source = lp.get_string("source", "registry");
                rp.version = lp.get_string("version");
                rp.overridden = lp.get_bool("overridden", false);
                rp.auto_enable = root_specs.count(pkg_id)
                    ? root_specs[pkg_id].get_bool("auto_enable", lp.get_bool("auto_enable", false))
                    : lp.get_bool("auto_enable", false);
                rp.download_url = lp.at_or_null("download").get_string("url");
                rp.archive_sha256 = lp.at_or_null("download").get_string("archive_sha256");
                rp.registry_alias = alias; rp.registry_url = reg_url;
                rp.dependencies = lp.at_or_null("dependencies");
                load_extraction_from_lock(rp, lp, pkg_id);
                out.packages[pkg_id] = rp;
                std::string exp_key = pkg_id + "@" + rp.version;
                if (expanded_version_key.insert(exp_key).second && rp.dependencies.is_object()) {
                    for (const auto& [tdep, _] : rp.dependencies.as_object()) {
                        if (!validate_transitive_id(tdep, pkg_id)) return out;
                        if (!preferred_alias.count(tdep)) preferred_alias[tdep] = alias;
                        queue.push_back(tdep);
                    }
                }
                continue;
            }

            JsonValue pkg_meta;
            std::string ecode, emsg;
            if (!fetch_pkg_meta(alias, reg_url, pkg_id, pkg_meta, ecode, emsg)) {
                out.ok = false; out.exit_code = 4; out.error_code = ecode; out.error_message = emsg;
                return out;
            }

            bool should_prefer_lock = prefer_lock || (!update_targets.empty() && !update_targets.count(pkg_id));
            std::string locked_ver;
            if (should_prefer_lock && existing_lock.is_object() && existing_lock.at_or_null("packages").contains(pkg_id)) {
                locked_ver = existing_lock.at_or_null("packages").at_or_null(pkg_id).get_string("version");
            }

            std::string best_ver;
            SemVer best_sv;
            JsonValue best_vmeta;
            bool found = false;
            bool flavor_rejected = false;
            bool godot_ver_rejected = false;
            std::string flavor_msg;
            std::string godot_ver_msg;

            auto check_constraints = [&](const SemVer& sv) -> bool {
                if (is_overridden && override_range) return override_range->matches(sv);
                for (const auto& c : constraints[pkg_id]) {
                    if (!c.range.matches(sv)) return false;
                }
                return true;
            };

            auto is_excluded = [&](const std::string& vstr) -> bool {
                auto eit = excluded_versions.find(pkg_id);
                return eit != excluded_versions.end() && eit->second.count(vstr) > 0;
            };

            for (const auto& [vstr, vmeta] : pkg_meta.at_or_null("versions").as_object()) {
                if (vmeta.get_bool("yanked", false) || is_excluded(vstr)) continue;
                auto sv = SemVer::parse(vstr);
                if (!sv || !check_constraints(*sv)) continue;
                std::string gv_str = vmeta.get_string("godot_version", ">=4.7.0 <5.0.0");
                auto gvr = SemVerRange::parse(gv_str);
                if (!gvr) {
                    out.ok = false; out.exit_code = 4; out.error_code = "ERR_SCHEMA_INVALID";
                    out.error_message = "Invalid godot_version constraint '" + gv_str + "' for '" + pkg_id + "@" + vstr + "'";
                    return out;
                }
                if (!gvr->matches(host_sv)) {
                    godot_ver_rejected = true;
                    godot_ver_msg = "Package '" + pkg_id + "@" + vstr + "' requires godot_version '" + gv_str + "' (host is " + host_godot_version_ + ")";
                    continue;
                }
                std::string vf = vmeta.get_string("engine_flavor", "any");
                if (vf != "any" && vf != host_engine_flavor_) {
                    flavor_rejected = true;
                    flavor_msg = "Package '" + pkg_id + "@" + vstr + "' requires engine_flavor='" + vf + "'";
                    continue;
                }
                if (!locked_ver.empty() && vstr == locked_ver) {
                    best_ver = vstr; best_sv = *sv; best_vmeta = vmeta; found = true;
                    break;
                }
                if (!found || *sv > best_sv) {
                    found = true; best_ver = vstr; best_sv = *sv; best_vmeta = vmeta;
                }
            }

            if (!found) {
                bool backtracked = false;
                if (!is_overridden) {
                    for (const auto& c : constraints[pkg_id]) {
                        auto at_pos = c.requester.rfind('@');
                        if (at_pos != std::string::npos) {
                            std::string parent_id = c.requester.substr(0, at_pos);
                            std::string parent_ver = c.requester.substr(at_pos + 1);
                            if (parent_id != pkg_id && out.packages.count(parent_id) &&
                                out.packages[parent_id].source == "registry" &&
                                out.packages[parent_id].version == parent_ver &&
                                !(overrides.is_object() && overrides.contains(parent_id))) {
                                excluded_versions[parent_id].insert(parent_ver);
                                for (auto& [cid, clist] : constraints) {
                                    clist.erase(
                                        std::remove_if(clist.begin(), clist.end(), [&](const Constraint& x) {
                                            return x.requester == c.requester;
                                        }),
                                        clist.end()
                                    );
                                }
                                expanded_version_key.erase(c.requester);
                                out.packages.erase(parent_id);
                                queue.push_front(pkg_id);
                                queue.push_front(parent_id);
                                backtracked = true;
                                break;
                            }
                        }
                    }
                }
                if (backtracked) continue;
                if (flavor_rejected) {
                    out.ok = false; out.exit_code = 3;
                    out.error_code = "ERR_ENGINE_FLAVOR_MISMATCH";
                    out.error_message = flavor_msg;
                    return out;
                }
                if (godot_ver_rejected) {
                    out.ok = false; out.exit_code = 3;
                    out.error_code = "ERR_GODOT_VERSION_INCOMPATIBLE";
                    out.error_message = godot_ver_msg;
                    return out;
                }
                JsonValue chains = JsonValue::array();
                std::string detail;
                for (const auto& c : constraints[pkg_id]) {
                    std::string s = c.requester + " -> " + pkg_id + " (" + c.range_str + ")";
                    chains.as_array_mut().push_back(s);
                    if (!detail.empty()) detail += " vs ";
                    detail += s;
                }
                JsonValue ctx = JsonValue::object();
                ctx.as_object_mut()["package"] = pkg_id;
                ctx.as_object_mut()["chains"] = std::move(chains);
                JsonValue rem = JsonValue::array();
                JsonValue r = JsonValue::object();
                r.as_object_mut()["action"] = std::string("add_override");
                r.as_object_mut()["description"] = "Pin '" + pkg_id + "' in root godot.json overrides";
                r.as_object_mut()["command"] = "gdpm override " + pkg_id + " <version>";
                r.as_object_mut()["safe_auto"] = false;
                rem.as_array_mut().push_back(std::move(r));

                out.ok = false; out.exit_code = 3;
                out.error_code = "ERR_SEMVER_CONFLICT";
                out.error_message = "Cannot converge '" + pkg_id + "': " + detail;
                out.error_context = std::move(ctx);
                out.remediation = std::move(rem);
                return out;
            }

            if (is_overridden) {
                for (const auto& c : constraints[pkg_id]) {
                    if (!c.range.matches(best_sv)) {
                        out.warnings.push_back("Override for '" + pkg_id + "@" + best_ver + "' bypasses constraint '" + c.range_str + "' from " + c.requester);
                    }
                }
            }

            auto prev_it = out.packages.find(pkg_id);
            if (prev_it != out.packages.end() && prev_it->second.version != best_ver) {
                std::string old_requester = pkg_id + "@" + prev_it->second.version;
                std::vector<std::string> relaxed_targets;
                for (auto& [cid, clist] : constraints) {
                    size_t before = clist.size();
                    clist.erase(
                        std::remove_if(clist.begin(), clist.end(), [&](const Constraint& c) {
                            return c.requester == old_requester;
                        }),
                        clist.end()
                    );
                    if (clist.size() < before) relaxed_targets.push_back(cid);
                }
                expanded_version_key.erase(old_requester);
                for (const auto& rt : relaxed_targets) {
                    if (!constraints[rt].empty()) queue.push_back(rt);
                }
            }

            ResolvedPackage rp;
            rp.pkg_id = pkg_id;
            rp.source = "registry";
            rp.version = best_ver;
            rp.overridden = is_overridden;
            rp.registry_alias = alias;
            rp.registry_url = reg_url;
            rp.download_url = best_vmeta.get_string("download_url");
            rp.archive_sha256 = best_vmeta.get_string("archive_sha256");
            rp.strip_single_root = best_vmeta.get_bool("strip_single_root", true);
            rp.subfolder = root_specs.count(pkg_id)
                ? root_specs[pkg_id].get_string("subfolder", best_vmeta.get_string("subfolder", ""))
                : best_vmeta.get_string("subfolder", "");
            if (root_specs.count(pkg_id) && root_specs[pkg_id].contains("exclude") &&
                root_specs[pkg_id].at_or_null("exclude").is_array()) {
                for (const auto& ex : root_specs[pkg_id].at_or_null("exclude").as_array()) {
                    rp.exclude.push_back(ex.as_string());
                }
            }
            rp.auto_enable = root_specs.count(pkg_id) ? root_specs[pkg_id].get_bool("auto_enable", false) : false;
            if (best_vmeta.contains("executable_paths") && best_vmeta.at_or_null("executable_paths").is_array()) {
                for (const auto& ep : best_vmeta.at_or_null("executable_paths").as_array()) rp.executable_paths.push_back(ep.as_string());
            }
            rp.godot_version = best_vmeta.get_string("godot_version", ">=4.7.0 <5.0.0");
            rp.requires_editor = best_vmeta.get_bool("requires_editor", false);
            rp.bin = best_vmeta.contains("bin") ? best_vmeta.at_or_null("bin") : JsonValue::object();
            rp.dependencies = best_vmeta.contains("dependencies") ? best_vmeta.at_or_null("dependencies") : JsonValue::object();
            out.packages[pkg_id] = rp;

            std::string exp_key = pkg_id + "@" + best_ver;
            if (!expanded_version_key.insert(exp_key).second) continue;

            if (rp.dependencies.is_object()) {
                for (const auto& [tdep, trange_val] : rp.dependencies.as_object()) {
                    if (!validate_transitive_id(tdep, pkg_id + "@" + best_ver)) return out;
                    std::string trstr = trange_val.as_string();
                    auto trng = SemVerRange::parse(trstr);
                    if (!trng) {
                        out.ok = false; out.exit_code = 4; out.error_code = "ERR_SCHEMA_INVALID";
                        out.error_message = "Invalid transitive SemVer range '" + trstr + "' for '" + tdep + "' declared by '" + pkg_id + "@" + best_ver + "'";
                        return out;
                    }

                    std::string t_orig = "registry:" + reg_url;
                    bool target_has_override = overrides.is_object() && overrides.contains(tdep);
                    if (!target_has_override && !check_or_record_origin(tdep, t_orig)) return out;
                    if (!target_has_override && !preferred_alias.count(tdep)) {
                        preferred_alias[tdep] = alias;
                    }

                    if (out.packages.count(tdep) && out.packages[tdep].source == "registry") {
                        auto chosen_sv = SemVer::parse(out.packages[tdep].version);
                        if (chosen_sv && trng->matches(*chosen_sv)) {
                            if (out.packages[tdep].dependencies.contains(pkg_id)) {
                                out.warnings.push_back("Circular dependency detected (" + pkg_id + " -> " + tdep + " -> " + pkg_id + "), converged on " + tdep + "@" + out.packages[tdep].version);
                            }
                            constraints[tdep].push_back({pkg_id + "@" + best_ver, trstr, *trng});
                            continue;
                        }
                    }

                    constraints[tdep].push_back({pkg_id + "@" + best_ver, trstr, *trng});
                    queue.push_back(tdep);
                }
            }
        }

        std::set<std::string> reachable;
        std::deque<std::string> reach_q;
        for (const auto& [root_id, _] : root_specs) {
            if (out.packages.count(root_id) && reachable.insert(root_id).second) {
                reach_q.push_back(root_id);
            }
        }
        while (!reach_q.empty()) {
            std::string cur = reach_q.front();
            reach_q.pop_front();
            auto pit = out.packages.find(cur);
            if (pit == out.packages.end() || !pit->second.dependencies.is_object()) continue;
            for (const auto& [dep_id, _] : pit->second.dependencies.as_object()) {
                if (out.packages.count(dep_id) && reachable.insert(dep_id).second) {
                    reach_q.push_back(dep_id);
                }
            }
        }
        std::set<std::string> prod_reachable;
        std::deque<std::string> prod_q;
        if (manifest.contains("dependencies") && manifest.at_or_null("dependencies").is_object()) {
            for (const auto& [root_id, _] : manifest.at_or_null("dependencies").as_object()) {
                if (reachable.count(root_id) && prod_reachable.insert(root_id).second) {
                    prod_q.push_back(root_id);
                }
            }
        }
        while (!prod_q.empty()) {
            std::string cur = prod_q.front();
            prod_q.pop_front();
            auto pit = out.packages.find(cur);
            if (pit == out.packages.end() || !pit->second.dependencies.is_object()) continue;
            for (const auto& [dep_id, _] : pit->second.dependencies.as_object()) {
                if (reachable.count(dep_id) && prod_reachable.insert(dep_id).second) {
                    prod_q.push_back(dep_id);
                }
            }
        }
        for (auto it = out.packages.begin(); it != out.packages.end(); ) {
            if (!reachable.count(it->first)) {
                it = out.packages.erase(it);
            } else {
                it->second.is_dev = !prod_reachable.count(it->first);
                ++it;
            }
        }
        return out;
    }
};

}
