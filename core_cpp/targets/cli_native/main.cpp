#include "../../src/engine.hpp"
#include "../../include/gdpm_c_api.h"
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
              << "  exec / dlx <tool>      Run ephemeral Godot tool (gdx)\n\n"
              << "Agent & Automation Options:\n"
              << "  --json                 Emit a single JSON envelope to stdout\n"
              << "  --dry-run              Preview operations and plan_hash without disk writes\n"
              << "  --fields <csv>         Project dotted data fields (e.g. plan_hash,risk_summary.tool_scripts)\n"
              << "  --limit <n>            Cap list/search/outdated result count (default 50)\n"
              << "  --cursor <n>           Offset cursor for paginated list/search/outdated results\n";
}

int main(int argc, char** argv) {
    if (argc < 2) { print_help(); return 0; }

    std::vector<std::string> args(argv + 1, argv + argc);
    std::string cmd = args[0];
    if (cmd == "-h" || cmd == "--help") { print_help(); return 0; }
    if (cmd == "-V" || cmd == "--version") {
        std::cout << "gdpm " << gdpm::kGdpmVersion << " (C++20 Native Core, ABI v" << gdpm_abi_version() << ")\n";
        return 0;
    }

    if (cmd == "i") cmd = "install";
    else if (cmd == "ci") cmd = "ci-install";
    else if (cmd == "rm") cmd = "remove";
    else if (cmd == "ls") cmd = "list";
    else if (cmd == "up") cmd = "update";

    std::string project = ".";
    bool read_only = false;
    bool json_mode = false;
    gdpm::JsonValue req = gdpm::JsonValue::object();

    size_t idx = 1;
    if (cmd == "store") {
        if (idx < args.size() && args[idx].rfind("-", 0) != 0) {
            cmd = "store_" + args[idx++];
        } else {
            bool jm = false;
            for (size_t k = idx; k < args.size(); ++k) if (args[k] == "--json") jm = true;
            auto cr = gdpm::CommandResult::fail("store", 2, "ERR_INVALID_ARGS", "Usage: gdpm store <status|verify|prune>");
            if (jm) std::cout << gdpm::dump_json_compact(cr.to_envelope(0)) << "\n";
            else std::cerr << "[gdpm ERROR] ERR_INVALID_ARGS: Usage: gdpm store <status|verify|prune>\n";
            return 2;
        }
    } else if (cmd == "export-prepare") {
        cmd = "export_prepare";
    }

    req.as_object_mut()["command"] = cmd;
    req.as_object_mut()["is_tty"] = gdpm::is_interactive_stdin();

    auto parse_nonneg_int = [&](const std::string& val, int64_t& out) -> bool {
        try {
            size_t pos = 0;
            long long n = std::stoll(val, &pos, 10);
            if (pos != val.size() || n < 0) return false;
            out = int64_t(n);
            return true;
        } catch (...) {
            return false;
        }
    };

    std::string arg_parse_error;
    std::vector<std::string> positionals;
    gdpm::JsonValue tool_args = gdpm::JsonValue::array();
    bool after_dashdash = false;
    for (; idx < args.size(); ++idx) {
        const std::string& a = args[idx];
        if (after_dashdash) {
            tool_args.as_array_mut().push_back(a);
            continue;
        }
        if (a == "--" && (cmd == "exec" || cmd == "dlx")) {
            after_dashdash = true;
            continue;
        }
        if (a == "--project" && idx + 1 < args.size()) { project = args[++idx]; }
        else if (a == "--store-dir" && idx + 1 < args.size()) { req.as_object_mut()["store_dir"] = args[++idx]; }
        else if (a == "--cache-dir" && idx + 1 < args.size()) { req.as_object_mut()["cache_dir"] = args[++idx]; }
        else if (a == "--package" && idx + 1 < args.size()) { req.as_object_mut()["package"] = args[++idx]; }
        else if (a == "--import-method" && idx + 1 < args.size()) { req.as_object_mut()["import_method"] = args[++idx]; }
        else if (a == "--format" && idx + 1 < args.size()) { req.as_object_mut()["format"] = args[++idx]; }
        else if (a == "--target" && idx + 1 < args.size()) { req.as_object_mut()["target"] = args[++idx]; }
        else if (a == "--godot-bin" && idx + 1 < args.size()) { req.as_object_mut()["godot_bin"] = args[++idx]; }
        else if (a == "--out" && idx + 1 < args.size()) { req.as_object_mut()["out"] = args[++idx]; }
        else if (a == "--schema" && idx + 1 < args.size()) { req.as_object_mut()["schema"] = args[++idx]; }
        else if (a == "--name" && idx + 1 < args.size()) { req.as_object_mut()["name"] = args[++idx]; }
        else if (a == "--template" && idx + 1 < args.size()) { req.as_object_mut()["template"] = args[++idx]; }
        else if (a == "--platform" && idx + 1 < args.size()) { req.as_object_mut()["platform"] = args[++idx]; }
        else if (a == "--max-age" && idx + 1 < args.size()) {
            int64_t v = 0;
            if (!parse_nonneg_int(args[++idx], v)) { arg_parse_error = "Invalid integer for --max-age: " + args[idx]; }
            else req.as_object_mut()["max_age_days"] = v;
        }
        else if (a == "--registry" && idx + 1 < args.size()) { req.as_object_mut()["registry"] = args[++idx]; }
        else if (a == "--subfolder" && idx + 1 < args.size()) { req.as_object_mut()["subfolder"] = args[++idx]; }
        else if (a == "--local" && idx + 1 < args.size()) { req.as_object_mut()["local"] = args[++idx]; }
        else if (a == "--limit" && idx + 1 < args.size()) {
            int64_t v = 0;
            if (!parse_nonneg_int(args[++idx], v)) { arg_parse_error = "Invalid integer for --limit: " + args[idx]; }
            else req.as_object_mut()["limit"] = v;
        }
        else if (a == "--cursor" && idx + 1 < args.size()) {
            int64_t v = 0;
            if (!parse_nonneg_int(args[++idx], v)) { arg_parse_error = "Invalid integer for --cursor: " + args[idx]; }
            else req.as_object_mut()["cursor"] = v;
        }
        else if (a == "--fields" && idx + 1 < args.size()) { req.as_object_mut()["fields"] = args[++idx]; }
        else if (a == "--dev") { req.as_object_mut()["dev"] = true; }
        else if (a == "--link") { req.as_object_mut()["link"] = true; }
        else if (a == "--exact") { req.as_object_mut()["exact"] = true; }
        else if (a == "--write-git-config") { req.as_object_mut()["write_git_config"] = true; }
        else if (a == "--quarantine") { req.as_object_mut()["quarantine"] = true; }
        else if (a == "--repair") { req.as_object_mut()["repair"] = true; }
        else if (a == "--check-only") { req.as_object_mut()["check_only"] = true; }
        else if (a == "--no-cache") { req.as_object_mut()["no_cache"] = true; }
        else if (a == "--run") { req.as_object_mut()["execute"] = true; }
        else if (a == "--verbose") { req.as_object_mut()["verbose"] = true; }
        else if (a == "--quiet") { req.as_object_mut()["quiet"] = true; }
        else if (a == "--no-color") { req.as_object_mut()["no_color"] = true; }
        else if (a == "--json") { json_mode = true; }
        else if (a == "--dry-run") { req.as_object_mut()["dry_run"] = true; }
        else if (a == "--offline") { req.as_object_mut()["offline"] = true; }
        else if (a == "--production") { req.as_object_mut()["production"] = true; }
        else if (a == "--force") { req.as_object_mut()["force"] = true; }
        else if (a == "--fast") { req.as_object_mut()["fast"] = true; }
        else if (a == "--strict") { req.as_object_mut()["strict"] = true; }
        else if (a == "--dereference") { req.as_object_mut()["dereference"] = true; }
        else if (a == "--restore") { req.as_object_mut()["restore"] = true; }
        else if (a == "--remove") { req.as_object_mut()["remove"] = true; }
        else if (a == "--yes" || a == "-y") { req.as_object_mut()["yes"] = true; }
        else if (a == "--read-only") { read_only = true; }
        else if (a == "--frozen-lockfile") { req.as_object_mut()["frozen_lockfile"] = true; }
        else if (a == "--transport" && idx + 1 < args.size()) { ++idx; }
        else { positionals.push_back(a); }
    }
    req.as_object_mut()["project"] = project;

    if (!arg_parse_error.empty()) {
        auto cr = gdpm::CommandResult::fail(cmd, 2, "ERR_INVALID_ARGS", arg_parse_error);
        if (json_mode) std::cout << gdpm::dump_json_compact(cr.to_envelope(0)) << "\n";
        else std::cerr << "[gdpm ERROR] ERR_INVALID_ARGS: " << arg_parse_error << "\n";
        return 2;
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
    std::string req_str = gdpm::dump_json_compact(req);
    gdpm_result_t res = gdpm_exec_command(ctx, req_str.c_str(), nullptr, nullptr);

    if (json_mode) {
        std::cout << res.json_envelope << "\n";
    } else {
        auto env = gdpm::parse_json(res.json_envelope);
        if (env.get_bool("ok")) {
            std::cout << "[gdpm] " << cmd << " succeeded (" << env.get_int("duration_ms") << " ms)\n";
        } else {
            const auto& err = env.at_or_null("error");
            std::cerr << "[gdpm ERROR] " << err.get_string("code") << ": " << err.get_string("message") << "\n";
        }
    }

    int code = res.exit_code;
    gdpm_result_free(&res);
    gdpm_ctx_destroy(ctx);
    return code;
}
