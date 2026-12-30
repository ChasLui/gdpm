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
    if (!resp.error.empty() || resp.status_code == 0 || resp.status_code >= 400) {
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

        std::string base = reg_url.substr(0, reg_url.rfind('/') + 1);
        std::string tmpl = idx_json.get_string("packages_path_template", "packages/{name}.json");
        auto ph = tmpl.find("{name}");
        if (ph != std::string::npos) tmpl.replace(ph, 6, pkg_id);
        auto presp = http_get(base + tmpl, hdrs, "", mirrors_, timeout_sec_, ca, max_retries_, http_cache_dir_);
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
        for (const auto& rel : rels.as_array()) {
            if (rel.get_bool("draft", false)) continue;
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
                        if (aname.size() > 4 && aname.substr(aname.size() - 4) == ".zip") {
                            best_dl = a.get_string("browser_download_url");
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
        auto host_sv = SemVer::parse(host_godot_version_).value_or(SemVer{4, 7, 2, ""});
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
        std::map<std::string, bool> is_prod_reachable;
        std::map<std::string, JsonValue> root_specs;
        std::set<std::string> visited_local_paths;
        std::deque<std::string> queue;

        auto enqueue_override_if_object = [&](const std::string& pkg_id, bool is_dev) -> bool {
            if (!overrides.is_object() || !overrides.contains(pkg_id)) return false;
            const auto& ov = overrides.at_or_null(pkg_id);
            if (!ov.is_object()) return false;
            std::string ov_src = ov.get_string("source", "registry");
            if (ov_src == "local" || ov_src == "github") {
                if (!is_dev) is_prod_reachable[pkg_id] = true;
                else if (!is_prod_reachable.count(pkg_id)) is_prod_reachable[pkg_id] = false;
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

        auto seed_map = [&](const std::string& field, bool is_dev) {
            if (!manifest.contains(field) || !manifest.at_or_null(field).is_object()) return;
            for (const auto& [pkg_id, spec] : manifest.at_or_null(field).as_object()) {
                if (!validate_transitive_id(pkg_id, "root")) return;
                root_specs[pkg_id] = spec;
                if (!is_dev) is_prod_reachable[pkg_id] = true;
                else if (!is_prod_reachable.count(pkg_id)) is_prod_reachable[pkg_id] = false;

                if (enqueue_override_if_object(pkg_id, is_dev)) {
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
                    visited_local_paths.insert(abs_p.string());
                    ResolvedPackage rp;
                    rp.pkg_id = pkg_id; rp.source = "local"; rp.version = "0.0.0-local";
                    rp.local_path = rel; rp.abs_local_path = abs_p;
                    rp.link = spec.get_bool("link", false);
                    rp.auto_enable = spec.get_bool("auto_enable", false);
                    rp.is_dev = !is_prod_reachable[pkg_id];
                    std::string orig_key = "local:" + abs_p.string();
                    if (source_origin.count(pkg_id) && source_origin[pkg_id] != orig_key) {
                        out.ok = false; out.exit_code = 3; out.error_code = "ERR_SOURCE_CONFLICT";
                        out.error_message = "Conflicting sources for '" + pkg_id + "': " + source_origin[pkg_id] + " vs " + orig_key;
                        return;
                    }
                    out.packages[pkg_id] = rp;
                    source_origin[pkg_id] = orig_key;

                    std::deque<std::pair<std::string, fs::path>> local_q;
                    local_q.push_back({pkg_id, abs_p});
                    while (!local_q.empty()) {
                        auto [cur_pkg, cur_dir] = local_q.front();
                        local_q.pop_front();
                        std::string lmraw;
                        if (!read_file_text(cur_dir / "godot.json", lmraw)) continue;
                        JsonValue lm;
                        try { lm = parse_json(lmraw); } catch (...) { continue; }
                        if (!lm.contains("dependencies") || !lm.at_or_null("dependencies").is_object()) continue;
                        for (const auto& [sub_id, sub_spec] : lm.at_or_null("dependencies").as_object()) {
                            if (!validate_transitive_id(sub_id, cur_pkg)) return;
                            if (is_prod_reachable[cur_pkg]) is_prod_reachable[sub_id] = true;
                            else if (!is_prod_reachable.count(sub_id)) is_prod_reachable[sub_id] = false;

                            std::string sub_src = sub_spec.get_string("source", "registry");
                            if (sub_src == "local") {
                                std::string sub_rel = sub_spec.get_string("path");
                                fs::path sub_abs = safe_weakly_canonical(cur_dir / sub_rel);
                                std::error_code sub_ec;
                                if (!fs::exists(sub_abs, sub_ec)) {
                                    out.ok = false; out.exit_code = 6;
                                    out.error_code = "ERR_LOCAL_DEP_MISSING";
                                    out.error_message = "Nested local dependency not found: " + sub_abs.string();
                                    return;
                                }
                                if (visited_local_paths.count(sub_abs.string())) {
                                    out.warnings.push_back("Circular local dependency detected: " + cur_pkg + " -> " + sub_id);
                                    continue;
                                }
                                visited_local_paths.insert(sub_abs.string());
                                ResolvedPackage srp;
                                srp.pkg_id = sub_id; srp.source = "local"; srp.version = "0.0.0-local";
                                srp.local_path = safe_relative_generic(sub_abs, project_root);
                                srp.abs_local_path = sub_abs;
                                srp.link = sub_spec.get_bool("link", false);
                                srp.is_dev = !is_prod_reachable[sub_id];
                                out.packages[sub_id] = srp;
                                out.packages[cur_pkg].dependencies.as_object_mut()[sub_id] = "local:" + sub_rel;
                                local_q.push_back({sub_id, sub_abs});
                            } else if (sub_src == "registry") {
                                std::string rstr = sub_spec.get_string("version");
                                auto rng = SemVerRange::parse(rstr);
                                if (!rng) {
                                    out.ok = false; out.exit_code = 2; out.error_code = "ERR_MANIFEST_INVALID";
                                    out.error_message = "Invalid SemVer range: " + rstr; return;
                                }
                                if (sub_spec.contains("registry") && sub_spec.at_or_null("registry").is_string()) {
                                    preferred_alias[sub_id] = sub_spec.get_string("registry");
                                }
                                constraints[sub_id].push_back({cur_pkg, rstr, *rng});
                                out.packages[cur_pkg].dependencies.as_object_mut()[sub_id] = rstr;
                                queue.push_back(sub_id);
                            }
                        }
                    }
                    continue;
                }

                if (src == "asset_store") {
                    std::string store_url = spec.get_string("store_url");
                    std::string bridge_alias = spec.get_string("registry", "default");
                    if (offline && existing_lock.is_object() && existing_lock.at_or_null("packages").contains(pkg_id)) {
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
                        rp.subfolder = spec.get_string("subfolder", "");
                        rp.auto_enable = spec.get_bool("auto_enable", lp.get_bool("auto_enable", false));
                        rp.is_dev = !is_prod_reachable[pkg_id];
                        out.packages[pkg_id] = std::move(rp);
                        source_origin[pkg_id] = "asset_store:" + store_url;
                        continue;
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
                    std::string rstr = spec.get_string("version");
                    auto rng = SemVerRange::parse(rstr);
                    if (!rng) {
                        out.ok = false; out.exit_code = 2;
                        out.error_code = "ERR_MANIFEST_INVALID";
                        out.error_message = "Invalid SemVer range for '" + pkg_id + "': " + rstr;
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
                        if (gvr && !gvr->matches(host_sv)) continue;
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
                    rp.is_dev = !is_prod_reachable[pkg_id];
                    out.packages[pkg_id] = rp;
                    source_origin[pkg_id] = "asset_store:" + store_url;
                    if (rp.dependencies.is_object()) {
                        for (const auto& [tdep, trange_val] : rp.dependencies.as_object()) {
                            if (!validate_transitive_id(tdep, pkg_id + "@" + best_ver)) return;
                            auto trng = SemVerRange::parse(trange_val.as_string());
                            if (!trng) continue;
                            if (!preferred_alias.count(tdep)) preferred_alias[tdep] = bridge_alias;
                            constraints[tdep].push_back({pkg_id + "@" + best_ver, trange_val.as_string(), *trng});
                            if (is_prod_reachable[pkg_id]) is_prod_reachable[tdep] = true;
                            else if (!is_prod_reachable.count(tdep)) is_prod_reachable[tdep] = false;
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
                        rp.subfolder = spec.get_string("subfolder", "");
                        rp.auto_enable = spec.get_bool("auto_enable", lp.get_bool("auto_enable", false));
                        rp.is_dev = !is_prod_reachable[pkg_id];
                        out.packages[pkg_id] = std::move(rp);
                        source_origin[pkg_id] = "assetlib:" + aid;
                        continue;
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
                    rp.is_dev = !is_prod_reachable[pkg_id];
                    out.packages[pkg_id] = std::move(rp);
                    source_origin[pkg_id] = "assetlib:" + aid;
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
                        rp.subfolder = spec.get_string("subfolder", "");
                        if (spec.contains("exclude") && spec.at_or_null("exclude").is_array()) {
                            for (const auto& ex : spec.at_or_null("exclude").as_array()) rp.exclude.push_back(ex.as_string());
                        }
                        rp.auto_enable = spec.get_bool("auto_enable", lp.get_bool("auto_enable", false));
                        rp.is_dev = !is_prod_reachable[pkg_id];
                        out.packages[pkg_id] = std::move(rp);
                        source_origin[pkg_id] = "github:" + repo;
                        continue;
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
                    rp.is_dev = !is_prod_reachable[pkg_id];
                    out.packages[pkg_id] = std::move(rp);
                    source_origin[pkg_id] = "github:" + repo;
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
                    std::string orig_key = "registry:" + registries.get_string(alias);
                    if (source_origin.count(pkg_id) && source_origin[pkg_id] != orig_key) {
                        out.ok = false; out.exit_code = 3; out.error_code = "ERR_SOURCE_CONFLICT";
                        out.error_message = "Conflicting sources for '" + pkg_id + "': " + source_origin[pkg_id] + " vs " + orig_key;
                        return;
                    }
                    source_origin[pkg_id] = orig_key;
                    preferred_alias[pkg_id] = alias;
                    constraints[pkg_id].push_back({"root", rstr, *rng});
                    queue.push_back(pkg_id);
                }
            }
        };

        seed_map("dependencies", false);
        if (!out.ok) return out;
        seed_map("dev_dependencies", true);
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
                        std::string ov_rel = ov.get_string("path");
                        fs::path ov_abs = safe_weakly_canonical(project_root / ov_rel);
                        std::error_code ov_ec;
                        if (!fs::exists(ov_abs, ov_ec)) {
                            out.ok = false; out.exit_code = 6;
                            out.error_code = "ERR_LOCAL_DEP_MISSING";
                            out.error_message = "Local override path not found for '" + pkg_id + "': " + ov_abs.string();
                            return out;
                        }
                        ResolvedPackage rp;
                        rp.pkg_id = pkg_id;
                        rp.source = "local";
                        rp.version = "0.0.0-local";
                        rp.local_path = ov_rel;
                        rp.abs_local_path = ov_abs;
                        rp.link = ov.get_bool("link", false);
                        rp.auto_enable = ov.get_bool("auto_enable", root_specs.count(pkg_id) ? root_specs[pkg_id].get_bool("auto_enable", false) : false);
                        rp.overridden = true;
                        rp.is_dev = !is_prod_reachable[pkg_id];
                        out.packages[pkg_id] = rp;
                        out.warnings.push_back("Override for '" + pkg_id + "' redirects to local path '" + ov_rel + "'");
                        std::string local_raw;
                        if (read_file_text(ov_abs / "godot.json", local_raw)) {
                            try {
                                JsonValue local_manifest = parse_json(local_raw);
                                if (local_manifest.contains("dependencies") && local_manifest.at_or_null("dependencies").is_object()) {
                                    for (const auto& [sub_id, sub_spec] : local_manifest.at_or_null("dependencies").as_object()) {
                                        if (!validate_transitive_id(sub_id, pkg_id)) return out;
                                        if (is_prod_reachable[pkg_id]) is_prod_reachable[sub_id] = true;
                                        else if (!is_prod_reachable.count(sub_id)) is_prod_reachable[sub_id] = false;
                                        if (sub_spec.get_string("source", "registry") == "registry") {
                                            std::string sub_range_str = sub_spec.get_string("version");
                                            auto sub_range = SemVerRange::parse(sub_range_str);
                                            if (sub_range) {
                                                if (sub_spec.contains("registry") && sub_spec.at_or_null("registry").is_string()) {
                                                    preferred_alias[sub_id] = sub_spec.get_string("registry");
                                                }
                                                constraints[sub_id].push_back({pkg_id, sub_range_str, *sub_range});
                                                out.packages[pkg_id].dependencies.as_object_mut()[sub_id] = sub_range_str;
                                                queue.push_back(sub_id);
                                            }
                                        }
                                    }
                                }
                            } catch (...) {}
                        }
                        continue;
                    }
                    if (ov_source == "github") {
                        std::string ov_repo = ov.get_string("repo");
                        std::string ov_ver_str = ov.get_string("version");
                        auto ov_range = SemVerRange::parse(ov_ver_str);
                        if (!ov_range || ov_repo.empty()) {
                            out.ok = false; out.exit_code = 2;
                            out.error_code = "ERR_MANIFEST_INVALID";
                            out.error_message = "Invalid github override for '" + pkg_id + "'";
                            return out;
                        }
                        if (offline && existing_lock.is_object() && existing_lock.at_or_null("packages").contains(pkg_id)) {
                            const auto& lp = existing_lock.at_or_null("packages").at_or_null(pkg_id);
                            ResolvedPackage rp;
                            rp.pkg_id = pkg_id; rp.source = "github"; rp.version = lp.get_string("version");
                            rp.github_repo = ov_repo;
                            rp.github_tag = lp.at_or_null("resolved_from").get_string("tag");
                            rp.download_url = lp.at_or_null("download").get_string("url");
                            rp.archive_sha256 = lp.at_or_null("download").get_string("archive_sha256");
                            rp.strip_single_root = true;
                            rp.subfolder = ov.get_string("subfolder", "");
                            rp.overridden = true;
                            rp.is_dev = !is_prod_reachable[pkg_id];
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
                        rp.overridden = true;
                        rp.is_dev = !is_prod_reachable[pkg_id];
                        out.packages[pkg_id] = std::move(rp);
                        out.warnings.push_back("Override for '" + pkg_id + "' redirects to github:" + ov_repo + "@" + best_ver);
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
                rp.is_dev = !is_prod_reachable[pkg_id];
                rp.overridden = lp.get_bool("overridden", false);
                rp.auto_enable = root_specs.count(pkg_id)
                    ? root_specs[pkg_id].get_bool("auto_enable", lp.get_bool("auto_enable", false))
                    : lp.get_bool("auto_enable", false);
                rp.download_url = lp.at_or_null("download").get_string("url");
                rp.archive_sha256 = lp.at_or_null("download").get_string("archive_sha256");
                rp.registry_alias = alias; rp.registry_url = reg_url;
                rp.dependencies = lp.at_or_null("dependencies");
                out.packages[pkg_id] = rp;
                std::string exp_key = pkg_id + "@" + rp.version;
                if (expanded_version_key.insert(exp_key).second && rp.dependencies.is_object()) {
                    for (const auto& [tdep, _] : rp.dependencies.as_object()) {
                        if (!validate_transitive_id(tdep, pkg_id)) return out;
                        if (!preferred_alias.count(tdep)) preferred_alias[tdep] = alias;
                        if (is_prod_reachable[pkg_id]) {
                            is_prod_reachable[tdep] = true;
                            if (out.packages.count(tdep)) out.packages[tdep].is_dev = false;
                        } else if (!is_prod_reachable.count(tdep)) {
                            is_prod_reachable[tdep] = false;
                        }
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

            for (const auto& [vstr, vmeta] : pkg_meta.at_or_null("versions").as_object()) {
                if (vmeta.get_bool("yanked", false)) continue;
                auto sv = SemVer::parse(vstr);
                if (!sv || !check_constraints(*sv)) continue;
                std::string gv_str = vmeta.get_string("godot_version", ">=4.7.0 <5.0.0");
                auto gvr = SemVerRange::parse(gv_str);
                if (gvr && !gvr->matches(host_sv)) {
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
                for (auto& [cid, clist] : constraints) {
                    clist.erase(
                        std::remove_if(clist.begin(), clist.end(), [&](const Constraint& c) {
                            return c.requester == old_requester;
                        }),
                        clist.end()
                    );
                }
                expanded_version_key.erase(old_requester);
            }

            ResolvedPackage rp;
            rp.pkg_id = pkg_id;
            rp.source = "registry";
            rp.version = best_ver;
            rp.is_dev = !is_prod_reachable[pkg_id];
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
                    if (!trng) continue;

                    std::string t_orig = "registry:" + reg_url;
                    bool target_has_override = overrides.is_object() && overrides.contains(tdep);
                    if (!target_has_override && source_origin.count(tdep) && source_origin[tdep] != t_orig) {
                        out.ok = false; out.exit_code = 3;
                        out.error_code = "ERR_SOURCE_CONFLICT";
                        out.error_message = "Transitive source conflict for '" + tdep + "': " + source_origin[tdep] + " vs " + t_orig;
                        return out;
                    }
                    if (!target_has_override) {
                        source_origin[tdep] = t_orig;
                        if (!preferred_alias.count(tdep)) preferred_alias[tdep] = alias;
                    }

                    if (is_prod_reachable[pkg_id]) {
                        is_prod_reachable[tdep] = true;
                        if (out.packages.count(tdep)) out.packages[tdep].is_dev = false;
                    } else if (!is_prod_reachable.count(tdep)) {
                        is_prod_reachable[tdep] = false;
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
        for (auto it = out.packages.begin(); it != out.packages.end(); ) {
            if (!reachable.count(it->first)) {
                it = out.packages.erase(it);
            } else {
                it->second.is_dev = !is_prod_reachable[it->first];
                ++it;
            }
        }
        return out;
    }
};

}
