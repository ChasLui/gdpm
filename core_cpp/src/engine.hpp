#pragma once
#include "agent_support.hpp"
#include "json_util.hpp"
#include "../include/gdpm_c_api.h"
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

namespace gdpm {

inline constexpr const char* kGdpmVersion = "0.1.1";

struct CommandResult {
    int32_t exit_code = 0;
    bool ok = true;
    std::string command;
    JsonValue data = JsonValue::object();
    std::vector<std::string> warnings;
    std::string error_code;
    std::string error_message;
    JsonValue error_context = JsonValue::object();
    JsonValue remediation = JsonValue::array();

    static CommandResult success(const std::string& cmd, JsonValue d, std::vector<std::string> w = {}) {
        CommandResult r;
        r.exit_code = 0; r.ok = true; r.command = cmd;
        r.data = std::move(d); r.warnings = std::move(w);
        return r;
    }
    static CommandResult fail(
        const std::string& cmd, int32_t exit_c, const std::string& err_c,
        const std::string& msg, JsonValue ctx = JsonValue::object(),
        JsonValue rem = JsonValue::array()
    ) {
        CommandResult r;
        r.exit_code = exit_c; r.ok = false; r.command = cmd;
        r.data = nullptr;
        r.error_code = err_c; r.error_message = msg;
        r.error_context = std::move(ctx);
        if (rem.is_array() && !rem.as_array().empty()) {
            r.remediation = std::move(rem);
        } else {
            r.remediation = default_remediation_for_code(err_c);
        }
        return r;
    }

    JsonValue to_envelope(int64_t duration_ms) const {
        JsonValue env = JsonValue::object();
        auto& o = env.as_object_mut();
        o["schema_version"] = int64_t(1);
        o["command"] = command;
        o["gdpm_version"] = std::string(kGdpmVersion);
        o["ok"] = ok;
        o["exit_code"] = int64_t(exit_code);
        o["duration_ms"] = duration_ms;
        JsonValue warns = JsonValue::array();
        for (const auto& w : warnings) warns.as_array_mut().push_back(redact_secrets(w));
        o["warnings"] = std::move(warns);
        if (ok) {
            JsonValue safe_data = data;
            redact_json_value(safe_data);
            o["data"] = std::move(safe_data);
            o["error"] = nullptr;
        } else {
            o["data"] = nullptr;
            JsonValue err = JsonValue::object();
            auto& eo = err.as_object_mut();
            eo["code"] = error_code;
            eo["message"] = redact_secrets(error_message);
            JsonValue safe_context = error_context;
            redact_json_value(safe_context);
            eo["context"] = std::move(safe_context);
            JsonValue safe_remediation = remediation;
            redact_json_value(safe_remediation);
            eo["remediation"] = std::move(safe_remediation);
            o["error"] = std::move(err);
        }
        return env;
    }
};

class Engine {
    std::atomic<bool> cancelled_{false};
    std::mutex exec_mutex_;
    std::string host_godot_version_ = "4.7.2";
    std::string host_engine_flavor_ = "standard";

    CommandResult execute_internal(const JsonValue& req, gdpm_progress_cb cb, void* ud);

public:
    explicit Engine(const JsonValue& config = JsonValue::object());
    void cancel() { cancelled_.store(true); }
    void reset_cancel() { cancelled_.store(false); }
    bool is_cancelled() const { return cancelled_.load(); }
    const std::string& host_godot_version() const { return host_godot_version_; }
    const std::string& host_engine_flavor() const { return host_engine_flavor_; }
    CommandResult execute(const JsonValue& req, gdpm_progress_cb cb = nullptr, void* ud = nullptr);
    int run_mcp_stdio(const std::string& project_dir, bool read_only);
};

}
