#include "gdpm_c_api.h"
#include "engine.hpp"
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <new>

struct gdpm_ctx {
    gdpm::Engine engine;
    explicit gdpm_ctx(const gdpm::JsonValue& cfg) : engine(cfg) {}
};

extern "C" {

GDPM_API uint32_t gdpm_abi_version(void) {
    return 1;
}

GDPM_API const char* gdpm_core_version(void) {
    return gdpm::kGdpmVersion;
}

GDPM_API gdpm_ctx_t* gdpm_ctx_create(const char* config_json) {
    try {
        gdpm::JsonValue cfg = gdpm::JsonValue::object();
        if (config_json && *config_json) {
            try {
                cfg = gdpm::parse_json(config_json);
            } catch (...) {
                cfg = gdpm::JsonValue::object();
            }
        }
        return new (std::nothrow) gdpm_ctx(cfg);
    } catch (...) {
        return nullptr;
    }
}

GDPM_API void gdpm_ctx_destroy(gdpm_ctx_t* ctx) {
    delete ctx;
}

GDPM_API void gdpm_cancel(gdpm_ctx_t* ctx) {
    if (ctx) ctx->engine.cancel();
}

GDPM_API gdpm_result_t gdpm_exec_command(
    gdpm_ctx_t* ctx,
    const char* req_json,
    gdpm_progress_cb progress_cb,
    void* user_data
) {
    gdpm_result_t res{};
    try {
        auto t0 = std::chrono::steady_clock::now();
        gdpm::CommandResult cr;
        if (!ctx || !req_json) {
            cr = gdpm::CommandResult::fail("unknown", 2, "ERR_INVALID_ARGS", "Null ctx or req_json");
        } else {
            gdpm::JsonValue req;
            bool parsed_ok = false;
            std::string cmd_name = "unknown";
            try {
                req = gdpm::parse_json(req_json);
                if (req.is_object()) cmd_name = req.get_string("command", "unknown");
                parsed_ok = true;
            } catch (const std::exception& e) {
                cr = gdpm::CommandResult::fail("unknown", 2, "ERR_INVALID_ARGS", std::string("Invalid req_json: ") + e.what());
            } catch (...) {
                cr = gdpm::CommandResult::fail("unknown", 2, "ERR_INVALID_ARGS", "Invalid req_json");
            }
            if (parsed_ok) {
                try {
                    cr = ctx->engine.execute(req, progress_cb, user_data);
                } catch (const std::exception& e) {
                    cr = gdpm::CommandResult::fail(cmd_name, 1, "ERR_FS_IO_FAILED", std::string("Native command error: ") + e.what());
                } catch (...) {
                    cr = gdpm::CommandResult::fail(cmd_name, 1, "ERR_FS_IO_FAILED", "Unexpected native error during command execution");
                }
            }
        }
        auto t1 = std::chrono::steady_clock::now();
        int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
        std::string out = gdpm::dump_json_compact(cr.to_envelope(ms));
        res.json_envelope = static_cast<char*>(std::malloc(out.size() + 1));
        if (res.json_envelope) {
            std::memcpy(res.json_envelope, out.data(), out.size() + 1);
            res.json_len = out.size();
            res.exit_code = cr.exit_code;
        } else {
            res.json_len = 0;
            res.exit_code = 1;
        }
    } catch (...) {
        res.json_envelope = nullptr;
        res.json_len = 0;
        res.exit_code = 1;
    }
    return res;
}

GDPM_API void gdpm_result_free(gdpm_result_t* res) {
    if (res && res->json_envelope) {
        std::free(res->json_envelope);
        res->json_envelope = nullptr;
        res->json_len = 0;
    }
}

}
