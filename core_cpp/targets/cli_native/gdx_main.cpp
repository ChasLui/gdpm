#include "engine.hpp"
#include "gdpm_c_api.h"
#include <iostream>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    auto print_help = []() {
        std::cout << "gdx " << gdpm::kGdpmVersion << " (Godot 4.7.2 Ephemeral Tool Runner)\n"
                  << "Usage: gdx [--yes] [--no-cache] [--project <dir>] [--godot-bin <path>] [--json] <tool>[@ver] [--] <tool-args>\n"
                  << "Options:\n"
                  << "  -h, --help      Show this help message\n"
                  << "  -V, --version   Show version\n";
    };
    if (argc < 2) {
        print_help();
        return 0;
    }
    gdpm::JsonValue req = gdpm::JsonValue::object();
    req.as_object_mut()["command"] = std::string("dlx");
    req.as_object_mut()["is_tty"] = gdpm::is_interactive_stdin();
    bool json_mode = false;
    bool after_dashdash = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--") break;
        if (a == "--json") json_mode = true;
    }
    std::string parse_err;
    gdpm::JsonValue tool_args = gdpm::JsonValue::array();
    auto is_gdx_known_flag = [](const std::string& tok) {
        return tok == "--yes" || tok == "-y" || tok == "--json" || tok == "--no-cache" ||
               tok == "--run" || tok == "--cache-dir" || tok == "--package" ||
               tok == "--project" || tok == "--godot-bin";
    };
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (after_dashdash) {
            tool_args.as_array_mut().push_back(a);
            continue;
        }
        if (req.contains("tool")) {
            if (a == "--" && tool_args.as_array().empty()) {
                after_dashdash = true;
                continue;
            }
            tool_args.as_array_mut().emplace_back(std::move(a));
            continue;
        }
        if (a == "--") { after_dashdash = true; continue; }
        if (a == "-h" || a == "--help") {
            print_help();
            return 0;
        }
        if (a == "-V" || a == "--version") {
            std::cout << "gdx " << gdpm::kGdpmVersion << "\n";
            return 0;
        }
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
        if (flag_name == "--yes" || flag_name == "-y") req.as_object_mut()["yes"] = has_eq ? (eq_val == "true" || eq_val == "1") : true;
        else if (flag_name == "--json") json_mode = has_eq ? (eq_val == "true" || eq_val == "1") : true;
        else if (flag_name == "--no-cache") req.as_object_mut()["no_cache"] = has_eq ? (eq_val == "true" || eq_val == "1") : true;
        else if (flag_name == "--run") req.as_object_mut()["execute"] = has_eq ? (eq_val == "true" || eq_val == "1") : true;
        else if (flag_name == "--cache-dir" || flag_name == "--package" || flag_name == "--project" || flag_name == "--godot-bin") {
            std::string val;
            if (has_eq) {
                val = eq_val;
            } else {
                if (i + 1 >= argc || is_gdx_known_flag(argv[i + 1])) {
                    parse_err = "Missing value for flag " + flag_name;
                    break;
                }
                val = argv[++i];
            }
            std::string key = flag_name.substr(2);
            for (char& ch : key) if (ch == '-') ch = '_';
            req.as_object_mut()[key] = std::move(val);
        } else if (a.size() >= 2 && a[0] == '-') {
            parse_err = "Unknown option: " + a;
            break;
        } else {
            req.as_object_mut()["tool"] = a;
        }
    }
    if (!parse_err.empty()) {
        auto cr = gdpm::CommandResult::fail("dlx", 2, "ERR_INVALID_ARGS", parse_err);
        if (json_mode) std::cout << gdpm::dump_json_compact(cr.to_envelope(0)) << "\n";
        else std::cerr << "[gdx ERROR] ERR_INVALID_ARGS: " << gdpm::redact_secrets(parse_err) << "\n";
        return 2;
    }
    req.as_object_mut()["args"] = std::move(tool_args);
    gdpm_ctx_t* ctx = gdpm_ctx_create("{}");
    if (!ctx) {
        auto cr = gdpm::CommandResult::fail("dlx", 1, "ERR_FS_IO_FAILED", "Failed to allocate gdpm context");
        if (json_mode) std::cout << gdpm::dump_json_compact(cr.to_envelope(0)) << "\n";
        else std::cerr << "[gdx ERROR] Failed to allocate gdpm context\n";
        return 1;
    }
    auto res = gdpm_exec_command(ctx, gdpm::dump_json_compact(req).c_str(), nullptr, nullptr);
    int code = res.exit_code;
    if (!res.json_envelope) {
        std::cerr << "[gdx ERROR] Empty native response\n";
        gdpm_ctx_destroy(ctx);
        return code != 0 ? code : 1;
    }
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
        if (env_ok && code == 0) {
            const auto& data = parsed_env.at_or_null("data");
            if (data.is_object() && data.get_bool("executed", false)) {
                code = static_cast<int>(data.get_int("tool_exit_code", 0));
            }
        }
    } else if (code != 0) {
        std::cerr << gdpm::redact_secrets(res.json_envelope) << "\n";
    } else if (env_ok) {
        const auto& data = parsed_env.at_or_null("data");
        if (data.is_object() && data.get_bool("executed", false)) {
            std::cout << data.get_string("tool_stdout");
            std::cerr << gdpm::redact_secrets(data.get_string("tool_stderr"));
            code = static_cast<int>(data.get_int("tool_exit_code", 0));
        }
    }
    gdpm_result_free(&res);
    gdpm_ctx_destroy(ctx);
    return code;
}
