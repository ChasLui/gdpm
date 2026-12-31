#include "engine_internal.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <iostream>

namespace gdpm {

namespace {

using CommandHandler = CommandResult (*)(const RequestContext&);

struct CommandEntry {
    const char* name;
    CommandHandler handler;
};

constexpr CommandEntry kCommands[] = {
    {"init", cmd_init},
    {"schema", cmd_schema},
    {"validate", cmd_validate},
    {"override", cmd_override},
    {"store_status", cmd_store},
    {"store_verify", cmd_store},
    {"store_prune", cmd_store},
    {"pack", cmd_pack},
    {"eject", cmd_eject},
    {"export_prepare", cmd_export_prepare},
    {"search", cmd_search},
    {"list", cmd_list_or_inspect},
    {"inspect", cmd_list_or_inspect},
    {"remove", cmd_remove},
    {"add", cmd_add},
    {"outdated", cmd_outdated},
    {"install", cmd_install_or_plan},
    {"ci-install", cmd_install_or_plan},
    {"update", cmd_install_or_plan},
    {"plan", cmd_install_or_plan},
    {"exec", cmd_exec_or_dlx},
    {"dlx", cmd_exec_or_dlx},
};

struct CancelResetGuard {
    Engine& engine;
    ~CancelResetGuard() { engine.reset_cancel(); }
};

bool read_bounded_line(std::istream& in, size_t max_bytes, std::string& out_line, bool& out_overflow) {
    out_line.clear();
    out_overflow = false;
    char ch = 0;
    bool got_any = false;
    while (in.get(ch)) {
        got_any = true;
        if (ch == '\n') break;
        if (out_line.size() < max_bytes) {
            out_line.push_back(ch);
        } else {
            out_overflow = true;
        }
    }
    if (!out_line.empty() && out_line.back() == '\r') out_line.pop_back();
    return got_any || !out_line.empty() || out_overflow;
}

}

Engine::Engine(const JsonValue& config) {
    if (config.is_object()) {
        host_godot_version_ = config.get_string("host_godot_version", "4.7.2");
        host_engine_flavor_ = config.get_string("host_engine_flavor", "standard");
    }
}

CommandResult Engine::execute(const JsonValue& req, gdpm_progress_cb cb, void* ud) {
    std::lock_guard<std::mutex> lock(exec_mutex_);
    CancelResetGuard reset_guard{*this};
    bool has_fields_filter = false;
    std::string fields_expr;
    if (req.is_object() && req.contains("fields") && !req.at_or_null("fields").is_null()) {
        if (!req.at_or_null("fields").is_string()) {
            return CommandResult::fail(req.get_string("command", "unknown"), 2, "ERR_INVALID_ARGS", "fields must be a string");
        }
        fields_expr = req.get_string("fields");
        if (parse_fields_csv(fields_expr).empty()) {
            return CommandResult::fail(req.get_string("command", "unknown"), 2, "ERR_INVALID_ARGS",
                "Invalid --fields selector: no valid field paths");
        }
        has_fields_filter = true;
    }
    CommandResult result = execute_internal(req, cb, ud);
    if (result.ok && has_fields_filter && result.data.is_object()) {
        result.data = project_json_fields(result.data, fields_expr);
    }
    return result;
}

CommandResult Engine::execute_internal(const JsonValue& req, gdpm_progress_cb cb, void* ud) {
    std::string cmd = req.get_string("command", "");
    if (cmd.empty()) {
        return CommandResult::fail("unknown", 2, "ERR_INVALID_ARGS", "Missing command");
    }
    RequestContext ctx{
        req,
        cmd,
        fs::path(req.get_string("project", ".")),
        req.get_string("store_dir", ""),
        req.contains("host_godot_version") ? req.get_string("host_godot_version", host_godot_version_) : host_godot_version_,
        req.contains("host_engine_flavor") ? req.get_string("host_engine_flavor", host_engine_flavor_) : host_engine_flavor_,
        req.get_bool("offline", false),
        req.get_bool("dry_run", false),
        req.get_bool("production", false),
        req.get_bool("force", false),
        req.get_bool("already_locked", false),
        cb,
        ud,
        this,
    };
    for (const auto& entry : kCommands) {
        if (cmd == entry.name) {
            return entry.handler(ctx);
        }
    }
    return CommandResult::fail(cmd, 2, "ERR_INVALID_ARGS", "Unknown command: " + cmd);
}

int Engine::run_mcp_stdio(const std::string& project_dir, bool read_only) {
    std::string line;
    std::string last_plan_hash;
    JsonValue last_plan_req = JsonValue::object();

    auto safe_exec = [&](const JsonValue& q, int64_t& duration_ms) -> CommandResult {
        auto t0 = std::chrono::steady_clock::now();
        CommandResult cr;
        try {
            cr = execute(q);
        } catch (const std::exception& e) {
            cr = CommandResult::fail(q.get_string("command", "unknown"), 1, "ERR_FS_IO_FAILED", e.what());
        } catch (...) {
            cr = CommandResult::fail(q.get_string("command", "unknown"), 1, "ERR_FS_IO_FAILED", "Unexpected error");
        }
        auto t1 = std::chrono::steady_clock::now();
        duration_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
        return cr;
    };

    auto make_schema_obj = [](JsonValue properties, const std::vector<std::string>& required_fields = {}) {
        JsonValue schema = JsonValue::object();
        schema.as_object_mut()["type"] = std::string("object");
        schema.as_object_mut()["properties"] = std::move(properties);
        if (!required_fields.empty()) {
            JsonValue required_arr = JsonValue::array();
            for (const auto& field : required_fields) {
                required_arr.as_array_mut().push_back(field);
            }
            schema.as_object_mut()["required"] = std::move(required_arr);
        }
        schema.as_object_mut()["additionalProperties"] = false;
        return schema;
    };

    auto make_prop = [](const std::string& type_name, const std::string& description) {
        JsonValue prop = JsonValue::object();
        prop.as_object_mut()["type"] = type_name;
        prop.as_object_mut()["description"] = description;
        return prop;
    };

    auto make_enum_prop = [](const std::vector<std::string>& values, const std::string& description) {
        JsonValue prop = JsonValue::object();
        prop.as_object_mut()["type"] = std::string("string");
        JsonValue enum_arr = JsonValue::array();
        for (const auto& val : values) {
            enum_arr.as_array_mut().push_back(val);
        }
        prop.as_object_mut()["enum"] = std::move(enum_arr);
        prop.as_object_mut()["description"] = description;
        return prop;
    };

    auto make_annotations = [](bool is_read_only, bool is_destructive, bool is_idempotent, bool is_open_world) {
        JsonValue ann = JsonValue::object();
        ann.as_object_mut()["readOnlyHint"] = is_read_only;
        ann.as_object_mut()["destructiveHint"] = is_destructive;
        ann.as_object_mut()["idempotentHint"] = is_idempotent;
        ann.as_object_mut()["openWorldHint"] = is_open_world;
        return ann;
    };

    auto emit_rpc_error = [](const JsonValue& id, int64_t code, const std::string& message) {
        JsonValue resp = JsonValue::object();
        resp.as_object_mut()["jsonrpc"] = std::string("2.0");
        resp.as_object_mut()["id"] = id;
        JsonValue err = JsonValue::object();
        err.as_object_mut()["code"] = code;
        err.as_object_mut()["message"] = redact_secrets(message);
        resp.as_object_mut()["error"] = std::move(err);
        std::cout << dump_json_compact(resp) << "\n" << std::flush;
    };

    constexpr size_t kMaxRpcFrameBytes = 1048576;
    bool frame_overflow = false;
    while (read_bounded_line(std::cin, kMaxRpcFrameBytes, line, frame_overflow)) {
        if (frame_overflow) {
            emit_rpc_error(nullptr, -32600, "JSON-RPC frame exceeds 1 MiB limit");
            continue;
        }
        bool only_ws = std::all_of(line.begin(), line.end(), [](unsigned char ch) {
            return std::isspace(ch) != 0;
        });
        if (only_ws) continue;
        JsonValue req;
        try {
            req = parse_json(line);
        } catch (const std::exception& e) {
            emit_rpc_error(nullptr, -32700, std::string("Parse error: ") + e.what());
            continue;
        }
        if (!req.is_object()) {
            emit_rpc_error(nullptr, -32600, "JSON-RPC request must be an object");
            continue;
        }

        if (!req.contains("id")) continue;
        JsonValue id = req.at_or_null("id");
        std::string method = req.get_string("method");
        JsonValue params = req.contains("params") ? req.at_or_null("params") : JsonValue::object();

        JsonValue resp = JsonValue::object();
        resp.as_object_mut()["jsonrpc"] = std::string("2.0");
        resp.as_object_mut()["id"] = id;

        if (method == "initialize") {
            JsonValue res = JsonValue::object();
            res.as_object_mut()["protocolVersion"] = std::string("2024-11-05");
            JsonValue info = JsonValue::object();
            info.as_object_mut()["name"] = std::string("gdpm");
            info.as_object_mut()["version"] = std::string(kGdpmVersion);
            res.as_object_mut()["serverInfo"] = std::move(info);
            JsonValue caps = JsonValue::object();
            caps.as_object_mut()["tools"] = JsonValue::object();
            caps.as_object_mut()["resources"] = JsonValue::object();
            caps.as_object_mut()["prompts"] = JsonValue::object();
            res.as_object_mut()["capabilities"] = std::move(caps);
            res.as_object_mut()["instructions"] = std::string(
                "Use gdpm_inspect first, then gdpm_plan to review risk_summary and obtain plan_hash before calling gdpm_apply. "
                "Keep auto_enable false for third-party plugins and inspect gdpm://project/lockfile-summary instead of raw lockfiles."
            );
            resp.as_object_mut()["result"] = std::move(res);
        } else if (method == "ping") {
            resp.as_object_mut()["result"] = JsonValue::object();
        } else if (method == "tools/list") {
            JsonValue tools = JsonValue::array();
            auto add_tool = [&](const std::string& name, const std::string& desc, bool ro,
                                JsonValue input_schema, JsonValue annotations) {
                if (read_only && !ro) return;
                JsonValue t = JsonValue::object();
                t.as_object_mut()["name"] = name;
                t.as_object_mut()["description"] = desc;
                t.as_object_mut()["inputSchema"] = std::move(input_schema);
                t.as_object_mut()["annotations"] = std::move(annotations);
                tools.as_array_mut().push_back(std::move(t));
            };

            JsonValue inspect_props = JsonValue::object();
            inspect_props.as_object_mut()["limit"] = make_prop("integer", "Maximum number of packages to return.");
            inspect_props.as_object_mut()["cursor"] = make_prop("integer", "Offset cursor for package pagination.");
            inspect_props.as_object_mut()["fields"] = make_prop("string", "Comma-separated dotted fields to project.");
            add_tool("gdpm_inspect", "Inspect godot.json, lockfile sync, ejected packages, editor state, and host flavor", true,
                     make_schema_obj(std::move(inspect_props)), make_annotations(true, false, true, false));

            JsonValue search_props = JsonValue::object();
            search_props.as_object_mut()["query"] = make_prop("string", "Case-insensitive keyword filter.");
            search_props.as_object_mut()["tag"] = make_prop("string", "Exact case-insensitive tag filter.");
            search_props.as_object_mut()["bridge_source"] = make_prop("string", "Filter by bridge_source (asset_store, assetlib, or native).");
            search_props.as_object_mut()["compatible_only"] = make_prop("boolean", "Only return packages compatible with host Godot version.");
            search_props.as_object_mut()["limit"] = make_prop("integer", "Maximum results to return (default 50).");
            search_props.as_object_mut()["cursor"] = make_prop("integer", "Offset cursor for pagination.");
            search_props.as_object_mut()["registry"] = make_prop("string", "Registry alias from godot.json.");
            add_tool("gdpm_search", "Search configured Godot package registries", true,
                     make_schema_obj(std::move(search_props)), make_annotations(true, false, true, true));

            JsonValue outdated_props = JsonValue::object();
            outdated_props.as_object_mut()["limit"] = make_prop("integer", "Maximum outdated items to return.");
            outdated_props.as_object_mut()["cursor"] = make_prop("integer", "Offset cursor for pagination.");
            outdated_props.as_object_mut()["offline"] = make_prop("boolean", "Use offline lockfile data only.");
            add_tool("gdpm_outdated", "Check outdated dependencies", true,
                     make_schema_obj(std::move(outdated_props)), make_annotations(true, false, true, true));

            JsonValue plan_props = JsonValue::object();
            plan_props.as_object_mut()["mode"] = make_enum_prop({"install", "update", "remove"}, "Planned operation mode.");
            plan_props.as_object_mut()["pkg"] = make_prop("string", "Target package ID when mode is remove.");
            plan_props.as_object_mut()["production"] = make_prop("boolean", "Exclude dev_dependencies from the plan.");
            plan_props.as_object_mut()["offline"] = make_prop("boolean", "Resolve offline from existing lockfile and CAS.");
            plan_props.as_object_mut()["store_dir"] = make_prop("string", "Optional CAS store directory override.");
            add_tool("gdpm_plan", "Generate dry-run dependency plan with plan_hash and risk_summary", true,
                     make_schema_obj(std::move(plan_props)), make_annotations(true, false, true, true));

            JsonValue store_status_props = JsonValue::object();
            store_status_props.as_object_mut()["store_dir"] = make_prop("string", "Optional CAS store directory override.");
            add_tool("gdpm_store_status", "Inspect CAS store health and deduplication", true,
                     make_schema_obj(std::move(store_status_props)), make_annotations(true, false, true, false));

            JsonValue apply_props = JsonValue::object();
            apply_props.as_object_mut()["plan_hash"] = make_prop("string", "Exact plan_hash returned by the latest gdpm_plan call.");
            add_tool("gdpm_apply", "Apply a previously planned change using single-use plan_hash", false,
                     make_schema_obj(std::move(apply_props), {"plan_hash"}), make_annotations(false, false, true, true));

            JsonValue eject_props = JsonValue::object();
            eject_props.as_object_mut()["pkg"] = make_prop("string", "Installed package ID to eject.");
            eject_props.as_object_mut()["dry_run"] = make_prop("boolean", "Preview eject without modifying disk.");
            add_tool("gdpm_eject", "Eject a hardlinked package to a local writable copy", false,
                     make_schema_obj(std::move(eject_props), {"pkg"}), make_annotations(false, false, true, false));

            JsonValue export_props = JsonValue::object();
            export_props.as_object_mut()["dereference"] = make_prop("boolean", "Convert symlinked packages to real directories.");
            export_props.as_object_mut()["restore"] = make_prop("boolean", "Restore symlinks saved by a prior dereference.");
            export_props.as_object_mut()["force"] = make_prop("boolean", "Discard local edits when restoring symlinks.");
            export_props.as_object_mut()["dry_run"] = make_prop("boolean", "Audit without changing disk state.");
            add_tool("gdpm_export_prepare", "Audit and dereference symlinks before export", false,
                     make_schema_obj(std::move(export_props)), make_annotations(false, false, true, false));

            JsonValue prune_props = JsonValue::object();
            prune_props.as_object_mut()["dry_run"] = make_prop("boolean", "Preview removals without deleting blobs (default true).");
            prune_props.as_object_mut()["max_age_days"] = make_prop("integer", "Minimum unreferenced blob age in days.");
            prune_props.as_object_mut()["force"] = make_prop("boolean", "Ignore max_age_days while keeping active window guard.");
            prune_props.as_object_mut()["store_dir"] = make_prop("string", "Optional CAS store directory override.");
            add_tool("gdpm_store_prune", "Prune orphaned CAS objects respecting TTL", false,
                     make_schema_obj(std::move(prune_props)), make_annotations(false, true, false, false));

            JsonValue gdx_props = JsonValue::object();
            gdx_props.as_object_mut()["tool"] = make_prop("string", "Tool name or tool@version identifier.");
            gdx_props.as_object_mut()["yes"] = make_prop("boolean", "Explicitly approve remote execution.");
            gdx_props.as_object_mut()["no_cache"] = make_prop("boolean", "Use an isolated temporary directory.");
            gdx_props.as_object_mut()["execute"] = make_prop("boolean", "Execute the resolved tool binary immediately.");
            JsonValue gdx_args_prop = make_prop("array", "Arguments forwarded to the tool.");
            JsonValue gdx_args_items = JsonValue::object();
            gdx_args_items.as_object_mut()["type"] = std::string("string");
            gdx_args_prop.as_object_mut()["items"] = std::move(gdx_args_items);
            gdx_props.as_object_mut()["args"] = std::move(gdx_args_prop);
            gdx_props.as_object_mut()["godot_bin"] = make_prop("string", "Optional Godot executable override.");
            add_tool("gdpm_gdx_run", "Run an approved gdx ephemeral tool", false,
                     make_schema_obj(std::move(gdx_props), {"tool"}), make_annotations(false, true, false, true));

            JsonValue res = JsonValue::object();
            res.as_object_mut()["tools"] = std::move(tools);
            resp.as_object_mut()["result"] = std::move(res);
        } else if (method == "prompts/list") {
            JsonValue prompts = JsonValue::array();
            auto add_prompt = [&](const std::string& name, const std::string& desc, JsonValue args_arr) {
                JsonValue p = JsonValue::object();
                p.as_object_mut()["name"] = name;
                p.as_object_mut()["description"] = desc;
                p.as_object_mut()["arguments"] = std::move(args_arr);
                prompts.as_array_mut().push_back(std::move(p));
            };
            auto make_arg = [](const std::string& name, const std::string& desc, bool required) {
                JsonValue arg = JsonValue::object();
                arg.as_object_mut()["name"] = name;
                arg.as_object_mut()["description"] = desc;
                arg.as_object_mut()["required"] = required;
                return arg;
            };
            add_prompt("gdpm_safe_upgrade", "Inspect outdated dependencies, plan update, audit risk_summary, and apply via plan_hash.", JsonValue::array());
            add_prompt("gdpm_security_audit", "Audit project health, CAS permissions, @tool/EditorPlugin/.gdextension risk files, and symlinks.", JsonValue::array());
            JsonValue conflict_args = JsonValue::array();
            conflict_args.as_array_mut().push_back(make_arg("package", "Conflicting package ID from ERR_SEMVER_CONFLICT.", true));
            add_prompt("gdpm_resolve_conflict", "Diagnose dependency conflict chains and propose a minimal root override.", std::move(conflict_args));
            add_prompt("gdpm_ci_setup", "Verify deterministic lockfile readiness and emit the two-step headless CI workflow.", JsonValue::array());
            JsonValue res = JsonValue::object();
            res.as_object_mut()["prompts"] = std::move(prompts);
            resp.as_object_mut()["result"] = std::move(res);
        } else if (method == "prompts/get") {
            std::string prompt_name = params.get_string("name");
            JsonValue prompt_args = params.contains("arguments") ? params.at_or_null("arguments") : JsonValue::object();
            std::string prompt_desc;
            std::string prompt_text;
            if (prompt_name == "gdpm_safe_upgrade") {
                prompt_desc = "Safe two-phase dependency upgrade workflow";
                prompt_text = "Call gdpm_inspect, then gdpm_outdated, then gdpm_plan with mode='update'. "
                              "Summarize risk_summary (tool_scripts, editor_plugins, gdextensions, executable_paths) before calling gdpm_apply with plan_hash.";
            } else if (prompt_name == "gdpm_security_audit") {
                prompt_desc = "Security and export readiness audit workflow";
                prompt_text = "Read gdpm://project/health, gdpm://project/lockfile-summary, and gdpm://store/status. "
                              "Run gdpm_plan to surface @tool, EditorPlugin, .gdextension, and executable_paths risks, and confirm auto_enable remains false.";
            } else if (prompt_name == "gdpm_resolve_conflict") {
                std::string pkg = prompt_args.get_string("package", "<pkg>");
                prompt_desc = "SemVer diamond conflict remediation workflow";
                prompt_text = "Inspect the ERR_SEMVER_CONFLICT chains for '" + pkg + "'. "
                              "Propose the smallest compatible version pin via gdpm override " + pkg + " <version>, then re-run gdpm_plan.";
            } else if (prompt_name == "gdpm_ci_setup") {
                prompt_desc = "Two-step headless CI readiness workflow";
                prompt_text = "Verify godot-lock.json matches manifest_hash using gdpm_inspect. "
                              "Configure CI Step 1 as 'gdpm ci-install' and Step 2 as 'godot --headless --import'. Never combine --headless --editor --script.";
            } else {
                emit_rpc_error(id, -32602, "Unknown prompt name: " + prompt_name);
                continue;
            }
            JsonValue messages = JsonValue::array();
            JsonValue msg = JsonValue::object();
            msg.as_object_mut()["role"] = std::string("user");
            JsonValue content = JsonValue::object();
            content.as_object_mut()["type"] = std::string("text");
            content.as_object_mut()["text"] = prompt_text;
            msg.as_object_mut()["content"] = std::move(content);
            messages.as_array_mut().push_back(std::move(msg));
            JsonValue res = JsonValue::object();
            res.as_object_mut()["description"] = prompt_desc;
            res.as_object_mut()["messages"] = std::move(messages);
            resp.as_object_mut()["result"] = std::move(res);
        } else if (method == "resources/list") {
            JsonValue resources = JsonValue::array();
            for (const char* uri : {"gdpm://project/manifest", "gdpm://project/lockfile-summary",
                                    "gdpm://project/health", "gdpm://store/status", "gdpm://errors/catalog"}) {
                JsonValue r = JsonValue::object();
                r.as_object_mut()["uri"] = std::string(uri);
                r.as_object_mut()["mimeType"] = std::string("application/json");
                resources.as_array_mut().push_back(std::move(r));
            }
            JsonValue res = JsonValue::object();
            res.as_object_mut()["resources"] = std::move(resources);
            resp.as_object_mut()["result"] = std::move(res);
        } else if (method == "resources/read") {
            std::string uri = params.get_string("uri");
            std::string text = "{}";
            if (uri == "gdpm://project/manifest") {
                read_file_text(fs::path(project_dir) / "godot.json", text);
                text = redact_secrets(text);
            } else if (uri == "gdpm://project/lockfile-summary") {
                std::string lraw;
                if (read_file_text(fs::path(project_dir) / "godot-lock.json", lraw)) {
                    try {
                        JsonValue lk = parse_json(lraw);
                        JsonValue sum = JsonValue::object();
                        sum.as_object_mut()["lockfile_version"] = lk.get_int("lockfile_version", 1);
                        sum.as_object_mut()["manifest_hash"] = lk.get_string("manifest_hash");
                        JsonValue pkgs = JsonValue::object();
                        if (lk.contains("packages") && lk.at_or_null("packages").is_object()) {
                            for (const auto& [k, v] : lk.at_or_null("packages").as_object()) {
                                JsonValue p = JsonValue::object();
                                p.as_object_mut()["version"] = v.get_string("version");
                                p.as_object_mut()["source"] = v.get_string("source");
                                p.as_object_mut()["dependencies"] = v.at_or_null("dependencies");
                                pkgs.as_object_mut()[k] = std::move(p);
                            }
                        }
                        sum.as_object_mut()["packages"] = std::move(pkgs);
                        text = dump_json_compact(sum);
                    } catch (...) {}
                }
            } else if (uri == "gdpm://project/health") {
                JsonValue q = JsonValue::object();
                q.as_object_mut()["command"] = std::string("inspect");
                q.as_object_mut()["project"] = project_dir;
                int64_t ms = 0;
                text = dump_json_compact(safe_exec(q, ms).to_envelope(ms));
            } else if (uri == "gdpm://store/status") {
                JsonValue q = JsonValue::object();
                q.as_object_mut()["command"] = std::string("store_status");
                q.as_object_mut()["project"] = project_dir;
                int64_t ms = 0;
                text = dump_json_compact(safe_exec(q, ms).to_envelope(ms));
            } else if (uri == "gdpm://errors/catalog") {
                text = dump_json_compact(build_error_catalog_json());
            } else {
                emit_rpc_error(id, -32602, "Unknown resource URI: " + uri);
                continue;
            }
            JsonValue contents = JsonValue::array();
            JsonValue cobj = JsonValue::object();
            cobj.as_object_mut()["uri"] = uri;
            cobj.as_object_mut()["mimeType"] = std::string("application/json");
            cobj.as_object_mut()["text"] = text;
            contents.as_array_mut().push_back(std::move(cobj));
            JsonValue res = JsonValue::object();
            res.as_object_mut()["contents"] = std::move(contents);
            resp.as_object_mut()["result"] = std::move(res);
        } else if (method == "tools/call") {
            std::string tname = params.get_string("name");
            JsonValue args = params.contains("arguments") ? params.at_or_null("arguments") : JsonValue::object();
            JsonValue cmd_req = JsonValue::object();
            cmd_req.as_object_mut()["project"] = project_dir;
            int64_t ms = 0;
            CommandResult cr;
            if (tname == "gdpm_inspect") {
                cmd_req.as_object_mut()["command"] = std::string("inspect");
                if (args.contains("limit")) cmd_req.as_object_mut()["limit"] = args.get_int("limit", 50);
                if (args.contains("cursor")) cmd_req.as_object_mut()["cursor"] = args.get_int("cursor", 0);
                if (args.contains("fields")) cmd_req.as_object_mut()["fields"] = args.get_string("fields");
                cr = safe_exec(cmd_req, ms);
            } else if (tname == "gdpm_search") {
                cmd_req.as_object_mut()["command"] = std::string("search");
                cmd_req.as_object_mut()["query"] = args.get_string("query", "");
                if (args.contains("tag")) cmd_req.as_object_mut()["tag"] = args.get_string("tag");
                if (args.contains("bridge_source")) cmd_req.as_object_mut()["bridge_source"] = args.get_string("bridge_source");
                if (args.contains("compatible_only")) cmd_req.as_object_mut()["compatible_only"] = args.get_bool("compatible_only", false);
                if (args.contains("limit")) cmd_req.as_object_mut()["limit"] = args.get_int("limit", 50);
                if (args.contains("cursor")) cmd_req.as_object_mut()["cursor"] = args.get_int("cursor", 0);
                if (args.contains("registry")) cmd_req.as_object_mut()["registry"] = args.get_string("registry");
                cr = safe_exec(cmd_req, ms);
            } else if (tname == "gdpm_outdated") {
                cmd_req.as_object_mut()["command"] = std::string("outdated");
                if (args.contains("limit")) cmd_req.as_object_mut()["limit"] = args.get_int("limit", 50);
                if (args.contains("cursor")) cmd_req.as_object_mut()["cursor"] = args.get_int("cursor", 0);
                if (args.contains("offline")) cmd_req.as_object_mut()["offline"] = args.get_bool("offline", false);
                cr = safe_exec(cmd_req, ms);
            } else if (tname == "gdpm_plan") {
                cmd_req.as_object_mut()["command"] = std::string("plan");
                cmd_req.as_object_mut()["mode"] = args.get_string("mode", "install");
                if (args.contains("pkg")) cmd_req.as_object_mut()["pkg"] = args.get_string("pkg");
                if (args.contains("production")) cmd_req.as_object_mut()["production"] = args.get_bool("production", false);
                if (args.contains("offline")) cmd_req.as_object_mut()["offline"] = args.get_bool("offline", false);
                if (args.contains("store_dir")) cmd_req.as_object_mut()["store_dir"] = args.get_string("store_dir");
                cr = safe_exec(cmd_req, ms);
                if (cr.ok) {
                    last_plan_hash = cr.data.get_string("plan_hash");
                    last_plan_req = cmd_req;
                }
            } else if (tname == "gdpm_apply") {
                if (read_only) {
                    cr = CommandResult::fail("apply", 5, "ERR_USER_REJECTED", "MCP server is in --read-only mode");
                } else {
                    std::string ph = args.get_string("plan_hash");
                    if (ph.empty() || last_plan_hash.empty() || ph != last_plan_hash) {
                        cr = CommandResult::fail("apply", 7, "ERR_LOCKFILE_DRIFT", "plan_hash mismatch or already consumed; run gdpm_plan first");
                    } else {
                        ScopedFileLock apply_lock;
                        std::string lerr;
                        ensure_gdignore(fs::path(project_dir) / ".godot_pm");
                        if (!apply_lock.lock(fs::path(project_dir) / ".godot_pm" / "project.lock", lerr)) {
                            cr = CommandResult::fail("apply", 6, "ERR_FS_IO_FAILED", lerr);
                        } else {
                            JsonValue plan_check_req = last_plan_req;
                            auto live_plan = safe_exec(plan_check_req, ms);
                            std::string live_ph = live_plan.ok ? live_plan.data.get_string("plan_hash") : "";
                            if (live_ph != ph) {
                                last_plan_hash.clear();
                                cr = CommandResult::fail("apply", 7, "ERR_LOCKFILE_DRIFT", "State drifted since gdpm_plan; re-run gdpm_plan");
                            } else {
                                JsonValue apply_req = last_plan_req;
                                std::string planned_mode = last_plan_req.get_string("mode", "install");
                                apply_req.as_object_mut()["command"] = planned_mode;
                                apply_req.as_object_mut()["dry_run"] = false;
                                apply_req.as_object_mut()["already_locked"] = true;
                                if (planned_mode == "install" || planned_mode == "update") {
                                    apply_req.as_object_mut()["expected_plan_hash"] = ph;
                                }
                                last_plan_hash.clear();
                                cr = safe_exec(apply_req, ms);
                            }
                        }
                    }
                }
            } else if (tname == "gdpm_store_status") {
                cmd_req.as_object_mut()["command"] = std::string("store_status");
                if (args.contains("store_dir")) cmd_req.as_object_mut()["store_dir"] = args.get_string("store_dir");
                cr = safe_exec(cmd_req, ms);
            } else if (!read_only && tname == "gdpm_eject") {
                cmd_req.as_object_mut()["command"] = std::string("eject");
                cmd_req.as_object_mut()["pkg"] = args.get_string("pkg");
                cmd_req.as_object_mut()["dry_run"] = args.get_bool("dry_run", false);
                cr = safe_exec(cmd_req, ms);
            } else if (!read_only && tname == "gdpm_export_prepare") {
                cmd_req.as_object_mut()["command"] = std::string("export_prepare");
                cmd_req.as_object_mut()["dereference"] = args.get_bool("dereference", false);
                cmd_req.as_object_mut()["restore"] = args.get_bool("restore", false);
                cmd_req.as_object_mut()["force"] = args.get_bool("force", false);
                cmd_req.as_object_mut()["dry_run"] = args.get_bool("dry_run", false);
                cr = safe_exec(cmd_req, ms);
            } else if (!read_only && tname == "gdpm_store_prune") {
                cmd_req.as_object_mut()["command"] = std::string("store_prune");
                cmd_req.as_object_mut()["dry_run"] = args.get_bool("dry_run", true);
                if (args.contains("max_age_days")) cmd_req.as_object_mut()["max_age_days"] = args.get_int("max_age_days", 14);
                cmd_req.as_object_mut()["force"] = args.get_bool("force", false);
                if (args.contains("store_dir")) cmd_req.as_object_mut()["store_dir"] = args.get_string("store_dir");
                cr = safe_exec(cmd_req, ms);
            } else if (!read_only && tname == "gdpm_gdx_run") {
                cmd_req.as_object_mut()["command"] = std::string("dlx");
                cmd_req.as_object_mut()["tool"] = args.get_string("tool");
                cmd_req.as_object_mut()["yes"] = args.get_bool("yes", false);
                cmd_req.as_object_mut()["no_cache"] = args.get_bool("no_cache", false);
                if (args.contains("execute")) cmd_req.as_object_mut()["execute"] = args.get_bool("execute", false);
                if (args.contains("args") && args.at_or_null("args").is_array()) cmd_req.as_object_mut()["args"] = args.at_or_null("args");
                if (args.contains("godot_bin")) cmd_req.as_object_mut()["godot_bin"] = args.get_string("godot_bin");
                cr = safe_exec(cmd_req, ms);
            } else {
                std::string err_cmd = tname.empty() ? "mcp" : tname;
                cr = CommandResult::fail(err_cmd, read_only ? 5 : 2, read_only ? "ERR_USER_REJECTED" : "ERR_INVALID_ARGS", "Unsupported or read-only blocked tool: " + err_cmd);
            }
            JsonValue content = JsonValue::array();
            JsonValue item = JsonValue::object();
            item.as_object_mut()["type"] = std::string("text");
            item.as_object_mut()["text"] = dump_json_compact(cr.to_envelope(ms));
            content.as_array_mut().push_back(std::move(item));
            JsonValue res = JsonValue::object();
            res.as_object_mut()["content"] = std::move(content);
            res.as_object_mut()["isError"] = !cr.ok;
            resp.as_object_mut()["result"] = std::move(res);
        } else {
            emit_rpc_error(id, -32601, "Method not found: " + method);
            continue;
        }

        std::cout << dump_json_compact(resp) << "\n" << std::flush;
    }
    return 0;
}

}
