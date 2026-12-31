#pragma once
#include "cas_linker.hpp"
#include "engine.hpp"
#include "http_client.hpp"
#include "json_util.hpp"
#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace gdpm {

struct GdpmRcConfig;

inline constexpr const char* kDefaultCommunityRegistryUrl = "https://raw.githubusercontent.com/ChasLui/gdpm-registry/main/index.json";

struct RequestContext {
    const JsonValue& req;
    std::string cmd;
    fs::path project_root;
    std::string store_override;
    std::string host_godot_version;
    std::string host_engine_flavor;
    bool offline = false;
    bool dry_run = false;
    bool production = false;
    bool force = false;
    bool already_locked = false;
    gdpm_progress_cb progress_cb = nullptr;
    void* progress_ud = nullptr;
    const Engine* engine = nullptr;

    void emit_progress(const char* stage, uint64_t current, uint64_t total) const {
        if (progress_cb) progress_cb(stage, current, total, progress_ud);
    }

    bool is_cancelled() const {
        return engine && engine->is_cancelled();
    }
};

std::string iso8601_now();
int64_t read_live_editor_pid(const fs::path& project_root);
void emit_editor_reload_signal(
    const fs::path& project_root,
    const std::string& command,
    const std::string& manifest_hash
);
bool resolve_install_root_safe(
    const fs::path& project_root,
    const JsonValue& manifest,
    fs::path& out_path,
    std::string& err_out
);
fs::path resolve_store_dir(
    const fs::path& project_root,
    const JsonValue& manifest,
    const std::string& override_dir
);
std::string compute_manifest_hash(const JsonValue& manifest);
std::string build_manifest_hash_or_empty(const fs::path& project_root);
void sync_project_godot_plugin(
    const fs::path& project_root,
    const std::string& res_cfg_path,
    bool enable
);
JsonValue make_remediation(
    const std::string& action,
    const std::string& desc,
    const std::string& cmd,
    bool safe_auto
);
bool load_and_parse_json_file(
    const fs::path& path,
    JsonValue& out_doc,
    std::string& err_out
);
bool load_validated_manifest(
    const fs::path& project_root,
    JsonValue& out_manifest,
    std::string& err_out
);
bool atomic_swap_directory(
    const fs::path& staging,
    const fs::path& dest,
    const fs::path& backup,
    std::string& err_out
);
void synthesize_missing_uids(
    const fs::path& pkg_dir,
    const std::string& pkg_id,
    const JsonValue& files_map
);
std::string detect_single_root_prefix(const std::vector<std::string>& entry_names);
bool is_remote_origin_url(
    const std::string& url,
    const std::map<std::string, std::string>& mirrors
);
bool is_file_url(const std::string& url);
void apply_pagination_array(
    JsonValue& out_obj,
    const std::string& items_key,
    std::vector<JsonValue> all_items,
    int64_t limit,
    int64_t cursor
);
std::string sanitize_pkg_slug(const std::string& raw);
std::string resolve_default_registry_url(const GdpmRcConfig& rc);
std::string build_ts_types();
std::string build_pyi_types();

CommandResult cmd_schema(const RequestContext& ctx);
CommandResult cmd_init(const RequestContext& ctx);
CommandResult cmd_validate(const RequestContext& ctx);
CommandResult cmd_override(const RequestContext& ctx);
CommandResult cmd_search(const RequestContext& ctx);
CommandResult cmd_list_or_inspect(const RequestContext& ctx);
CommandResult cmd_remove(const RequestContext& ctx);
CommandResult cmd_add(const RequestContext& ctx);
CommandResult cmd_outdated(const RequestContext& ctx);
CommandResult cmd_store(const RequestContext& ctx);
CommandResult cmd_pack(const RequestContext& ctx);
CommandResult cmd_eject(const RequestContext& ctx);
CommandResult cmd_export_prepare(const RequestContext& ctx);
CommandResult cmd_install_or_plan(const RequestContext& ctx);
CommandResult cmd_exec_or_dlx(const RequestContext& ctx);

}
