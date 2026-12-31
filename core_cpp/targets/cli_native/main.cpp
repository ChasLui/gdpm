#include "engine.hpp"
#include "gdpm_c_api.h"
#include <iostream>
#include <string>
#include <vector>

static void print_help() {
    std::cout << "gdpm " << gdpm::kGdpmVersion << " (Godot 4.7.2 Native Package Manager)\n"
              << "Usage: gdpm <command> [options]\n\n"
              << "Commands:\n"
              << "  init                   Initialize godot.json and .godot_pm/.gdignore\n"
              << "  add <pkg>[@ver]        Add dependency to godot.json and install\n"
              << "  install, i             Resolve and materialize dependencies\n"
              << "  ci-install, ci         Deterministic frozen install for CI\n"
              << "  update, up             Re-resolve dependencies within SemVer ranges\n"
              << "  outdated               Check for newer compatible versions\n"
              << "  search <query>         Search configured static registries\n"
              << "  remove, rm <pkg>       Remove a dependency safely\n"
              << "  list, ls               List installed packages\n"
              << "  override <pkg> <ver>   Add or remove root override\n"
              << "  eject <pkg>            Convert hardlinked package to writable copy\n"
              << "  export-prepare         Audit/dereference symlinks before export\n"
              << "  pack                   Bundle plugin archive with SHA-256 manifest\n"
              << "  store <status|verify|prune>  Manage content-addressed store\n"
              << "  validate [file]        Offline Draft 2020-12 JSON Schema validation\n"
              << "  schema                 Export JSON Schema / TS .d.ts / Python .pyi\n"
              << "  mcp                    Start built-in MCP stdio server\n"
              << "  exec / dlx <tool>      Run ephemeral Godot tool (gdx)\n"
              << "\nAgent & Automation Options:\n"
              << "  --json                 Emit a single JSON envelope to stdout\n"
              << "  --dry-run              Preview operations and plan_hash without disk writes\n"
              << "  --fields <csv>         Project dotted data fields (e.g. plan_hash,risk_summary.tool_scripts)\n"
              << "  --limit <n>            Cap list/search/outdated result count (default 50)\n"
              << "  --cursor <n>           Offset cursor for paginated list/search/outdated results\n";
}

namespace {

enum class FlagKind { Bool, String, NonNegInt, DiscardValue };

struct FlagSpec {
    const char* flag;
    const char* json_key;
    FlagKind kind;
};

constexpr FlagSpec kFlagSpecs[] = {
    {"--store-dir", "store_dir", FlagKind::String},
    {"--cache-dir", "cache_dir", FlagKind::String},
    {"--package", "package", FlagKind::String},
    {"--import-method", "import_method", FlagKind::String},
    {"--format", "format", FlagKind::String},
    {"--target", "target", FlagKind::String},
    {"--godot-bin", "godot_bin", FlagKind::String},
    {"--out", "out", FlagKind::String},
    {"--schema", "schema", FlagKind::String},
    {"--name", "name", FlagKind::String},
    {"--template", "template", FlagKind::String},
    {"--platform", "platform", FlagKind::String},
    {"--mode", "mode", FlagKind::String},
    {"--pkg", "pkg", FlagKind::String},
    {"--expected-plan-hash", "expected_plan_hash", FlagKind::String},
    {"--max-age", "max_age_days", FlagKind::NonNegInt},
    {"--registry", "registry", FlagKind::String},
    {"--subfolder", "subfolder", FlagKind::String},
    {"--local", "local", FlagKind::String},
    {"--tag", "tag", FlagKind::String},
    {"--source", "source", FlagKind::String},
    {"--host-godot-version", "host_godot_version", FlagKind::String},
    {"--host-engine-flavor", "host_engine_flavor", FlagKind::String},
    {"--limit", "limit", FlagKind::NonNegInt},
    {"--cursor", "cursor", FlagKind::NonNegInt},
    {"--fields", "fields", FlagKind::String},
    {"--transport", "transport", FlagKind::String},
    {"--compatible", "compatible", FlagKind::Bool},
    {"--no-default-registry", "no_default_registry", FlagKind::Bool},
    {"--dev", "dev", FlagKind::Bool},
    {"--link", "link", FlagKind::Bool},
    {"--exact", "exact", FlagKind::Bool},
    {"--write-git-config", "write_git_config", FlagKind::Bool},
    {"--quarantine", "quarantine", FlagKind::Bool},
    {"--repair", "repair", FlagKind::Bool},
    {"--check-only", "check_only", FlagKind::Bool},
    {"--no-cache", "no_cache", FlagKind::Bool},
    {"--run", "execute", FlagKind::Bool},
    {"--verbose", "verbose", FlagKind::Bool},
    {"--quiet", "quiet", FlagKind::Bool},
    {"--no-color", "no_color", FlagKind::Bool},
    {"--dry-run", "dry_run", FlagKind::Bool},
    {"--offline", "offline", FlagKind::Bool},
    {"--production", "production", FlagKind::Bool},
    {"--force", "force", FlagKind::Bool},
    {"--fast", "fast", FlagKind::Bool},
    {"--strict", "strict", FlagKind::Bool},
    {"--dereference", "dereference", FlagKind::Bool},
    {"--restore", "restore", FlagKind::Bool},
    {"--remove", "remove", FlagKind::Bool},
    {"--yes", "yes", FlagKind::Bool},
    {"-y", "yes", FlagKind::Bool},
    {"--frozen-lockfile", "frozen_lockfile", FlagKind::Bool},
};

const FlagSpec* find_flag_spec(const std::string& arg) {
    for (const auto& spec : kFlagSpecs) {
        if (arg == spec.flag) return &spec;
    }
    return nullptr;
}

bool is_known_flag_token(const std::string& tok) {
    return tok == "--json" || tok == "--read-only" || tok == "--project" || find_flag_spec(tok) != nullptr;
}

bool parse_nonneg_int(const std::string& val, int64_t& out) {
    if (val.empty()) return false;
    try {
        size_t pos = 0;
        long long n = std::stoll(val, &pos, 10);
        if (pos != val.size() || n < 0) return false;
        out = int64_t(n);
        return true;
    } catch (...) {
        return false;
    }
}

void emit_cli_error(const std::string& cmd, bool json_mode, const std::string& msg) {
    auto cr = gdpm::CommandResult::fail(cmd, 2, "ERR_INVALID_ARGS", msg);
    if (json_mode) std::cout << gdpm::dump_json_compact(cr.to_envelope(0)) << "\n";
    else std::cerr << "[gdpm ERROR] ERR_INVALID_ARGS: " << gdpm::redact_secrets(msg) << "\n";
}

}

int main(int argc, char** argv) {
    if (argc < 2) { print_help(); return 0; }

    std::vector<std::string> args(argv + 1, argv + argc);
    std::string project = ".";
    bool read_only = false;
    bool json_mode = false;
    for (const auto& a : args) {
        if (a == "--") break;
        if (a == "--json") json_mode = true;
    }
    gdpm::JsonValue req = gdpm::JsonValue::object();

    std::string arg_parse_error;
    std::string cmd;
    size_t idx = 0;
    while (idx < args.size()) {
        const std::string& a = args[idx];
        if (a == "-h" || a == "--help") { print_help(); return 0; }
        if (a == "-V" || a == "--version") {
            std::cout << "gdpm " << gdpm::kGdpmVersion << " (C++20 Native Core, ABI v" << gdpm_abi_version() << ")\n";
            return 0;
        }
        if (a == "--") { ++idx; break; }
        if (a == "--json") { json_mode = true; ++idx; continue; }
        if (a == "--read-only") { read_only = true; ++idx; continue; }
        std::string flag_name = a;
        std::string eq_val;
        bool has_eq = false;
        if (a.size() >= 2 && a[0] == '-' && a[1] == '-') {
            auto eq_pos = a.find('=');
            if (eq_pos != std::string::npos) {
                flag_name = a.substr(0, eq_pos);
                eq_val = a.substr(eq_pos + 1);
                has_eq = true;
            }
        }
        if (flag_name == "--project") {
            if (has_eq) {
                project = eq_val;
            } else {
                if (idx + 1 >= args.size() || is_known_flag_token(args[idx + 1])) {
                    arg_parse_error = "Missing value for flag --project";
                    break;
                }
                project = args[++idx];
            }
            ++idx;
            continue;
        }
        if (const FlagSpec* spec = find_flag_spec(flag_name)) {
            if (spec->kind == FlagKind::Bool) {
                if (has_eq) {
                    if (eq_val == "true" || eq_val == "1") req.as_object_mut()[spec->json_key] = true;
                    else if (eq_val == "false" || eq_val == "0") req.as_object_mut()[spec->json_key] = false;
                    else { arg_parse_error = "Invalid boolean for " + flag_name + ": " + eq_val; break; }
                } else {
                    req.as_object_mut()[spec->json_key] = true;
                }
            } else {
                std::string val;
                if (has_eq) {
                    val = eq_val;
                } else {
                    if (idx + 1 >= args.size() || is_known_flag_token(args[idx + 1])) {
                        arg_parse_error = std::string("Missing value for flag ") + spec->flag;
                        break;
                    }
                    val = args[++idx];
                }
                if (spec->kind == FlagKind::String) {
                    req.as_object_mut()[spec->json_key] = val;
                } else if (spec->kind == FlagKind::NonNegInt) {
                    int64_t parsed = 0;
                    if (!parse_nonneg_int(val, parsed)) {
                        arg_parse_error = std::string("Invalid integer for ") + spec->flag + ": " + val;
                        break;
                    }
                    req.as_object_mut()[spec->json_key] = parsed;
                }
            }
            ++idx;
            continue;
        }
        if (a.size() >= 2 && a[0] == '-') {
            arg_parse_error = "Unknown option: " + a;
            break;
        }
        cmd = a;
        ++idx;
        break;
    }

    if (!arg_parse_error.empty()) {
        emit_cli_error(cmd.empty() ? "unknown" : cmd, json_mode, arg_parse_error);
        return 2;
    }
    if (cmd.empty()) {
        print_help();
        return 0;
    }

    if (cmd == "i") cmd = "install";
    else if (cmd == "ci") cmd = "ci-install";
    else if (cmd == "rm") cmd = "remove";
    else if (cmd == "ls") cmd = "list";
    else if (cmd == "up") cmd = "update";

    if (cmd == "store") {
        if (idx < args.size() && args[idx].rfind("-", 0) != 0) {
            cmd = "store_" + args[idx++];
        } else {
            emit_cli_error("store", json_mode, "Usage: gdpm store <status|verify|prune>");
            return 2;
        }
    } else if (cmd == "export-prepare") {
        cmd = "export_prepare";
    }

    req.as_object_mut()["command"] = cmd;
    req.as_object_mut()["is_tty"] = gdpm::is_interactive_stdin();

    std::vector<std::string> positionals;
    gdpm::JsonValue tool_args = gdpm::JsonValue::array();
    bool after_dashdash = false;
    for (; idx < args.size(); ++idx) {
        const std::string& a = args[idx];
        if (after_dashdash) {
            if (cmd == "exec" || cmd == "dlx") tool_args.as_array_mut().push_back(a);
            else positionals.push_back(a);
            continue;
        }
        if (a == "--") {
            after_dashdash = true;
            continue;
        }
        if (a == "--json") { json_mode = true; continue; }
        if (a == "--read-only") { read_only = true; continue; }
        std::string flag_name = a;
        std::string eq_val;
        bool has_eq = false;
        if (a.size() >= 2 && a[0] == '-' && a[1] == '-') {
            auto eq_pos = a.find('=');
            if (eq_pos != std::string::npos) {
                flag_name = a.substr(0, eq_pos);
                eq_val = a.substr(eq_pos + 1);
                has_eq = true;
            }
        }
        if (flag_name == "--project") {
            if (has_eq) {
                project = eq_val;
            } else {
                if (idx + 1 >= args.size() || is_known_flag_token(args[idx + 1])) {
                    arg_parse_error = "Missing value for flag --project";
                    break;
                }
                project = args[++idx];
            }
            continue;
        }
        if (const FlagSpec* spec = find_flag_spec(flag_name)) {
            if (spec->kind == FlagKind::Bool) {
                if (has_eq) {
                    if (eq_val == "true" || eq_val == "1") req.as_object_mut()[spec->json_key] = true;
                    else if (eq_val == "false" || eq_val == "0") req.as_object_mut()[spec->json_key] = false;
                    else { arg_parse_error = "Invalid boolean for " + flag_name + ": " + eq_val; break; }
                } else {
                    req.as_object_mut()[spec->json_key] = true;
                }
            } else {
                std::string val;
                if (has_eq) {
                    val = eq_val;
                } else {
                    if (idx + 1 >= args.size() || is_known_flag_token(args[idx + 1])) {
                        arg_parse_error = std::string("Missing value for flag ") + spec->flag;
                        break;
                    }
                    val = args[++idx];
                }
                if (spec->kind == FlagKind::String) {
                    req.as_object_mut()[spec->json_key] = val;
                } else if (spec->kind == FlagKind::NonNegInt) {
                    int64_t parsed = 0;
                    if (!parse_nonneg_int(val, parsed)) {
                        arg_parse_error = std::string("Invalid integer for ") + spec->flag + ": " + val;
                        break;
                    }
                    req.as_object_mut()[spec->json_key] = parsed;
                }
            }
            continue;
        }
        if (a.size() >= 2 && a[0] == '-') {
            arg_parse_error = "Unknown option: " + a;
            break;
        }
        positionals.push_back(a);
    }
    req.as_object_mut()["project"] = project;

    if (!arg_parse_error.empty()) {
        emit_cli_error(cmd, json_mode, arg_parse_error);
        return 2;
    }

    if (req.contains("transport")) {
        std::string transport = req.get_string("transport", "");
        if (cmd != "mcp" || transport != "stdio") {
            emit_cli_error(cmd, json_mode, "Unsupported --transport value: " + transport);
            return 2;
        }
    }

    if (cmd == "mcp") {
        gdpm::Engine engine;
        return engine.run_mcp_stdio(project, read_only);
    }

    if (cmd == "validate") {
        if (positionals.size() == 1) {
            req.as_object_mut()["file"] = positionals[0];
        } else if (positionals.size() >= 2) {
            gdpm::JsonValue files_arr = gdpm::JsonValue::array();
            for (const auto& fpath : positionals) files_arr.as_array_mut().push_back(fpath);
            req.as_object_mut()["files"] = std::move(files_arr);
        }
    }
    if (cmd == "update" && !positionals.empty()) {
        gdpm::JsonValue pkgs_arr = gdpm::JsonValue::array();
        for (const auto& pkg_name : positionals) pkgs_arr.as_array_mut().push_back(pkg_name);
        req.as_object_mut()["packages"] = std::move(pkgs_arr);
    }
    if (cmd == "add" && !positionals.empty()) req.as_object_mut()["spec"] = positionals[0];
    if (cmd == "search" && !positionals.empty()) req.as_object_mut()["query"] = positionals[0];
    if ((cmd == "remove" || cmd == "eject") && !positionals.empty()) req.as_object_mut()["pkg"] = positionals[0];
    if (cmd == "override") {
        if (!positionals.empty()) req.as_object_mut()["pkg"] = positionals[0];
        if (positionals.size() >= 2) req.as_object_mut()["version"] = positionals[1];
    }
    if (cmd == "exec" || cmd == "dlx") {
        if (!positionals.empty()) req.as_object_mut()["tool"] = positionals[0];
        for (size_t pos_idx = 1; pos_idx < positionals.size(); ++pos_idx) {
            tool_args.as_array_mut().push_back(positionals[pos_idx]);
        }
        req.as_object_mut()["args"] = std::move(tool_args);
    }

    gdpm_ctx_t* ctx = gdpm_ctx_create("{}");
    if (!ctx) {
        emit_cli_error(cmd, json_mode, "Failed to allocate gdpm context");
        return 1;
    }
    std::string req_str = gdpm::dump_json_compact(req);
    gdpm_result_t res = gdpm_exec_command(ctx, req_str.c_str(), nullptr, nullptr);

    if (!res.json_envelope) {
        emit_cli_error(cmd, json_mode, "Native core returned empty response");
        gdpm_ctx_destroy(ctx);
        return res.exit_code != 0 ? res.exit_code : 1;
    }

    int code = res.exit_code;
    gdpm::JsonValue parsed_env;
    bool env_ok = false;
    try {
        parsed_env = gdpm::parse_json(res.json_envelope);
        env_ok = parsed_env.is_object();
    } catch (...) {}
    if (env_ok) {
        code = static_cast<int>(parsed_env.get_int("exit_code", code));
    }

    if (json_mode) {
        std::cout << res.json_envelope << "\n";
        if (env_ok && code == 0 && (cmd == "exec" || cmd == "dlx")) {
            const auto& data = parsed_env.at_or_null("data");
            if (data.is_object() && data.get_bool("executed", false)) {
                code = static_cast<int>(data.get_int("tool_exit_code", 0));
            }
        }
    } else if (env_ok && parsed_env.get_bool("ok")) {
        const auto& data = parsed_env.at_or_null("data");
        if ((cmd == "exec" || cmd == "dlx") && data.is_object() && data.get_bool("executed", false)) {
            std::cout << data.get_string("tool_stdout");
            std::cerr << gdpm::redact_secrets(data.get_string("tool_stderr"));
            code = static_cast<int>(data.get_int("tool_exit_code", 0));
        } else if (!req.get_bool("quiet", false) && cmd == "search" && data.is_object() && data.at_or_null("results").is_array()) {
            const auto& results = data.at_or_null("results").as_array();
            if (results.empty()) {
                std::cout << "No matching packages.\n";
            } else {
                for (const auto& item : results) {
                    if (!item.is_object()) continue;
                    std::cout << item.get_string("name") << "@" << item.get_string("latest");
                    std::string bsrc = item.get_string("bridge_source");
                    if (!bsrc.empty()) std::cout << " [" << bsrc << "]";
                    std::string gvers = item.get_string("godot_versions");
                    if (!gvers.empty()) std::cout << " (" << gvers << ")";
                    std::string desc = item.get_string("description");
                    if (!desc.empty()) std::cout << " - " << gdpm::redact_secrets(desc);
                    if (item.contains("tags") && item.at_or_null("tags").is_array() && !item.at_or_null("tags").as_array().empty()) {
                        std::cout << " tags:";
                        const auto& tags = item.at_or_null("tags").as_array();
                        for (size_t ti = 0; ti < tags.size(); ++ti) {
                            if (ti > 0) std::cout << ",";
                            if (tags[ti].is_string()) std::cout << tags[ti].as_string();
                        }
                    }
                    std::cout << "\n";
                }
                if (data.get_bool("truncated", false)) {
                    std::cout << "... showing " << results.size() << " of " << data.get_int("total_count", 0)
                              << " (next cursor: " << data.get_int("next_cursor", 0) << ")\n";
                }
            }
        } else if (!req.get_bool("quiet", false) && (cmd == "list" || cmd == "inspect") && data.is_object() && data.at_or_null("packages").is_object()) {
            std::cout << data.get_string("name") << "@" << data.get_string("version")
                      << " (lockfile_synced=" << (data.get_bool("lockfile_synced", false) ? "true" : "false") << ")\n";
            for (const auto& [pname, pval] : data.at_or_null("packages").as_object()) {
                if (!pval.is_object()) continue;
                std::cout << "  " << pname << "@" << pval.get_string("version")
                          << " (" << pval.get_string("source", "registry") << ")\n";
            }
        } else if (!req.get_bool("quiet", false) && cmd == "outdated" && data.is_object() && data.at_or_null("outdated").is_array()) {
            const auto& items = data.at_or_null("outdated").as_array();
            if (items.empty()) {
                std::cout << "All dependencies are up to date.\n";
            } else {
                for (const auto& item : items) {
                    if (!item.is_object()) continue;
                    std::cout << item.get_string("package") << ": "
                              << item.get_string("current") << " -> "
                              << item.get_string("wanted") << "\n";
                }
            }
        } else {
            std::cout << "[gdpm] " << cmd << " succeeded (" << parsed_env.get_int("duration_ms") << " ms)\n";
        }
    } else if (env_ok) {
        const auto& err = parsed_env.at_or_null("error");
        std::cerr << "[gdpm ERROR] " << err.get_string("code") << ": " << gdpm::redact_secrets(err.get_string("message")) << "\n";
    } else {
        std::cerr << "[gdpm ERROR] " << gdpm::redact_secrets(res.json_envelope) << "\n";
    }

    gdpm_result_free(&res);
    gdpm_ctx_destroy(ctx);
    return code;
}
