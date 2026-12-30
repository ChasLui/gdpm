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
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (after_dashdash) {
            tool_args.as_array_mut().push_back(a);
            continue;
        }
        if (a == "--") { after_dashdash = true; continue; }
        if (!req.contains("tool")) {
            if (a == "-h" || a == "--help") {
                print_help();
                return 0;
            }
            if (a == "-V" || a == "--version") {
                std::cout << "gdx " << gdpm::kGdpmVersion << "\n";
                return 0;
            }
        }
        if (a == "--yes" || a == "-y") req.as_object_mut()["yes"] = true;
        else if (a == "--json") json_mode = true;
        else if (a == "--no-cache") req.as_object_mut()["no_cache"] = true;
        else if (a == "--run") req.as_object_mut()["execute"] = true;
        else if (a == "--cache-dir" || a == "--package" || a == "--project" || a == "--godot-bin") {
            if (i + 1 >= argc) {
                parse_err = "Missing value for flag " + a;
                break;
            }
            std::string key = a.substr(2);
            for (char& ch : key) if (ch == '-') ch = '_';
            req.as_object_mut()[key] = std::string(argv[++i]);
        } else if (!req.contains("tool") && a.size() >= 2 && a[0] == '-' && a[1] == '-') {
            parse_err = "Unknown option: " + a;
            break;
        } else if (!req.contains("tool")) {
            req.as_object_mut()["tool"] = a;
        } else {
            tool_args.as_array_mut().emplace_back(std::move(a));
        }
    }
    if (!parse_err.empty()) {
        auto cr = gdpm::CommandResult::fail("dlx", 2, "ERR_INVALID_ARGS", parse_err);
        if (json_mode) std::cout << gdpm::dump_json_compact(cr.to_envelope(0)) << "\n";
        else std::cerr << "[gdx ERROR] ERR_INVALID_ARGS: " << parse_err << "\n";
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
    if (json_mode) {
        std::cout << res.json_envelope << "\n";
    } else if (res.exit_code != 0) {
        std::cerr << res.json_envelope << "\n";
    } else {
        try {
            auto env = gdpm::parse_json(res.json_envelope);
            const auto& data = env.at_or_null("data");
            if (data.get_bool("executed", false)) {
                std::cout << data.get_string("tool_stdout");
                std::cerr << data.get_string("tool_stderr");
                code = static_cast<int>(data.get_int("tool_exit_code", 0));
            }
        } catch (...) {}
    }
    gdpm_result_free(&res);
    gdpm_ctx_destroy(ctx);
    return code;
}
