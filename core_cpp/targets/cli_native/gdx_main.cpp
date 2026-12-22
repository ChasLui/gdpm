#include "../../src/engine.hpp"
#include "../../include/gdpm_c_api.h"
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
        else if (a == "--cache-dir" && i + 1 < argc) req.as_object_mut()["cache_dir"] = std::string(argv[++i]);
        else if (a == "--package" && i + 1 < argc) req.as_object_mut()["package"] = std::string(argv[++i]);
        else if (a == "--project" && i + 1 < argc) req.as_object_mut()["project"] = std::string(argv[++i]);
        else if (a == "--godot-bin" && i + 1 < argc) req.as_object_mut()["godot_bin"] = std::string(argv[++i]);
        else if (!req.contains("tool")) req.as_object_mut()["tool"] = a;
        else tool_args.as_array_mut().emplace_back(std::move(a));
    }
    req.as_object_mut()["args"] = std::move(tool_args);
    gdpm_ctx_t* ctx = gdpm_ctx_create("{}");
    auto res = gdpm_exec_command(ctx, gdpm::dump_json_compact(req).c_str(), nullptr, nullptr);
    int code = res.exit_code;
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
