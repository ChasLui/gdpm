#pragma once
#include "json_util.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
#if !defined(_WIN32)
#include <unistd.h>
#else
#include <cstdio>
#include <io.h>
#endif

namespace gdpm {

struct ErrorCatalogEntry {
    const char* code;
    int32_t exit_code;
    const char* action;
    const char* description;
    const char* command;
    bool safe_auto;
};

inline const std::array<ErrorCatalogEntry, 23>& canonical_error_catalog() {
    static constexpr std::array<ErrorCatalogEntry, 23> kCatalog = {{
        {"ERR_INVALID_ARGS", 2, "fix_cli_args", "Check command flags, positional arguments, and integer bounds.", "gdpm --help", false},
        {"ERR_MANIFEST_INVALID", 2, "validate_manifest", "Fix reported RFC 6901 violations in godot.json or godot-lock.json.", "gdpm validate --json", false},
        {"ERR_LOCKFILE_UNSUPPORTED", 2, "upgrade_gdpm", "Upgrade gdpm to support the lockfile_version present in godot-lock.json.", "", false},
        {"ERR_SEMVER_CONFLICT", 3, "add_override", "Pin the conflicting package version in root godot.json overrides.", "gdpm override <pkg> <version>", false},
        {"ERR_SOURCE_CONFLICT", 3, "align_package_source", "Ensure all references to the package use one consistent registry, repository, or local path.", "gdpm list --json", false},
        {"ERR_GODOT_VERSION_INCOMPATIBLE", 3, "adjust_godot_version", "Choose a package version matching the host Godot version or update host Godot.", "gdpm outdated --json", false},
        {"ERR_ENGINE_FLAVOR_MISMATCH", 3, "switch_engine_flavor", "Switch between standard Godot and Godot_mono (.NET) or update engine_flavor in godot.json.", "", false},
        {"ERR_REGISTRY_NOT_FOUND", 4, "verify_registry_url", "Confirm the package name and registry URL in godot.json.", "gdpm search <query> --json", false},
        {"ERR_AUTH_REQUIRED", 4, "configure_credentials", "Export GITHUB_TOKEN or configure credentials in .gdpmrc (never commit tokens to godot.json).", "", false},
        {"ERR_RATE_LIMITED", 4, "wait_or_authenticate", "Wait for rate-limit reset, configure GITHUB_TOKEN, or use a static JSON registry index.", "", false},
        {"ERR_UPSTREAM_5XX", 4, "retry_with_backoff", "Retry after a short delay or install from cached CAS with --offline.", "gdpm ci-install --offline", true},
        {"ERR_NETWORK_TIMEOUT", 4, "check_network_or_offline", "Check connectivity, .gdpmrc mirrors, or retry using --offline with a populated CAS.", "gdpm ci-install --offline", false},
        {"ERR_SCHEMA_INVALID", 4, "fix_registry_payload", "Verify the upstream registry index or package metadata returns valid JSON matching schemas/v1.", "", false},
        {"ERR_UNSUPPORTED_OPERATION", 4, "use_supported_source", "Use a static JSON registry index or source='github' instead of experimental endpoints.", "", false},
        {"ERR_HASH_MISMATCH", 5, "verify_integrity", "Do not bypass hash verification; inspect upstream archive integrity and verify the CAS store.", "gdpm store verify --json", false},
        {"ERR_ZIP_SECURITY_VIOLATION", 5, "reject_archive", "Reject the package archive due to path traversal, symlink, collision, CRC mismatch, or size limit violation.", "", false},
        {"ERR_USER_REJECTED", 5, "confirm_explicitly", "Review risks first; pass --yes in trusted CI for remote gdx or --force only when discarding edits is intended.", "", false},
        {"ERR_STORE_PERMISSION_UNSAFE", 5, "restrict_store_permissions", "Remove world-writable permissions from the CAS store directory (chmod 700).", "", false},
        {"ERR_FS_IO_FAILED", 6, "check_filesystem_state", "Check disk space, file permissions, and lock ownership, then retry.", "gdpm store status --json", false},
        {"ERR_LOCAL_DEP_MISSING", 6, "restore_local_path", "Verify the relative local dependency path exists relative to its declaring godot.json.", "", false},
        {"ERR_SELF_UPDATE_IN_EDITOR", 6, "update_outside_editor", "Close the Godot Editor before modifying or removing the gdpm plugin itself.", "", false},
        {"ERR_LOCKFILE_DRIFT", 7, "refresh_plan_or_lock", "Run gdpm install locally to update godot-lock.json or re-run gdpm_plan before gdpm_apply.", "gdpm install", false},
        {"ERR_CANCELLED", 130, "retry_if_needed", "Operation was cancelled before completion; re-run safely when ready.", "", false},
    }};
    return kCatalog;
}

inline int32_t default_exit_code_for_code(const std::string& error_code) {
    for (const auto& entry : canonical_error_catalog()) {
        if (error_code == entry.code) {
            return entry.exit_code;
        }
    }
    return 1;
}

inline JsonValue default_remediation_for_code(const std::string& error_code) {
    JsonValue remediation_list = JsonValue::array();
    for (const auto& entry : canonical_error_catalog()) {
        if (error_code == entry.code) {
            JsonValue item = JsonValue::object();
            item.as_object_mut()["action"] = std::string(entry.action);
            item.as_object_mut()["description"] = std::string(entry.description);
            if (entry.command && entry.command[0] != '\0') {
                item.as_object_mut()["command"] = std::string(entry.command);
            }
            item.as_object_mut()["safe_auto"] = entry.safe_auto;
            remediation_list.as_array_mut().push_back(std::move(item));
            return remediation_list;
        }
    }
    return remediation_list;
}

inline JsonValue build_error_catalog_json() {
    JsonValue catalog = JsonValue::array();
    for (const auto& entry : canonical_error_catalog()) {
        JsonValue obj = JsonValue::object();
        auto& fields = obj.as_object_mut();
        fields["code"] = std::string(entry.code);
        fields["exit_code"] = int64_t(entry.exit_code);
        fields["action"] = std::string(entry.action);
        fields["description"] = std::string(entry.description);
        if (entry.command && entry.command[0] != '\0') {
            fields["command"] = std::string(entry.command);
        }
        fields["safe_auto"] = entry.safe_auto;
        catalog.as_array_mut().push_back(std::move(obj));
    }
    return catalog;
}

inline char lower_ascii_char(char ch) {
    if (ch >= 'A' && ch <= 'Z') {
        return static_cast<char>(ch - 'A' + 'a');
    }
    return ch;
}

inline bool match_ci_prefix(const std::string& text, size_t offset, std::string_view prefix) {
    if (offset + prefix.size() > text.size()) {
        return false;
    }
    for (size_t index = 0; index < prefix.size(); ++index) {
        if (lower_ascii_char(text[offset + index]) != lower_ascii_char(prefix[index])) {
            return false;
        }
    }
    return true;
}

inline bool is_token_body_char(unsigned char ch) {
    return std::isalnum(ch) != 0 || ch == '_' || ch == '-';
}

inline bool is_word_boundary_before(const std::string& text, size_t offset) {
    if (offset == 0) {
        return true;
    }
    return !is_token_body_char(static_cast<unsigned char>(text[offset - 1]));
}

inline bool is_sensitive_query_key(const std::string& raw_key) {
    std::string lower_key;
    lower_key.reserve(raw_key.size());
    for (char ch : raw_key) {
        lower_key.push_back(lower_ascii_char(ch));
    }
    static constexpr std::array<const char*, 12> kSensitiveKeys = {{
        "token", "access_token", "api_key", "apikey", "secret", "password",
        "passwd", "sig", "signature", "x-amz-signature", "x-amz-credential",
        "x-amz-security-token"
    }};
    for (const char* candidate : kSensitiveKeys) {
        if (lower_key == candidate) {
            return true;
        }
    }
    return false;
}

inline std::string redact_header_values(const std::string& input) {
    static constexpr std::array<const char*, 6> kHeaders = {{
        "proxy-authorization:", "authorization:", "set-cookie:", "cookie:", "x-api-key:", "private-token:"
    }};
    std::string output;
    output.reserve(input.size());
    size_t pos = 0;
    while (pos < input.size()) {
        bool matched_header = false;
        if (is_word_boundary_before(input, pos)) {
            for (const char* header_name : kHeaders) {
                std::string_view header_view(header_name);
                if (match_ci_prefix(input, pos, header_view)) {
                    output.append(input, pos, header_view.size());
                    pos += header_view.size();
                    while (pos < input.size() && (input[pos] == ' ' || input[pos] == '\t')) {
                        output.push_back(input[pos]);
                        ++pos;
                    }
                    auto skip_value_token = [&]() {
                        while (pos < input.size() &&
                               input[pos] != ' ' && input[pos] != '\t' &&
                               input[pos] != '\r' && input[pos] != '\n' &&
                               input[pos] != ';' && input[pos] != '"' && input[pos] != '\'') {
                            ++pos;
                        }
                    };
                    if (header_view == "authorization:" || header_view == "proxy-authorization:") {
                        size_t first_start = pos;
                        skip_value_token();
                        size_t first_end = pos;
                        size_t ws_end = pos;
                        while (ws_end < input.size() && (input[ws_end] == ' ' || input[ws_end] == '\t')) {
                            ++ws_end;
                        }
                        if (ws_end > pos && ws_end < input.size() &&
                            input[ws_end] != '\r' && input[ws_end] != '\n' &&
                            input[ws_end] != '"' && input[ws_end] != '\'' && input[ws_end] != ',') {
                            size_t next_end = ws_end;
                            while (next_end < input.size() &&
                                   input[next_end] != ' ' && input[next_end] != '\t' &&
                                   input[next_end] != '\r' && input[next_end] != '\n' &&
                                   input[next_end] != ';' && input[next_end] != '"' && input[next_end] != '\'') {
                                ++next_end;
                            }
                            bool first_looks_like_scheme = (first_end > first_start) && (input[first_end - 1] != ':');
                            bool next_is_header = (next_end > ws_end && input[next_end - 1] == ':');
                            bool next_is_url = (input.compare(ws_end, 8, "https://") == 0 || input.compare(ws_end, 7, "http://") == 0);
                            bool next_is_known_token = (
                                input.compare(ws_end, 4, "ghp_") == 0 ||
                                input.compare(ws_end, 4, "gho_") == 0 ||
                                input.compare(ws_end, 4, "ghu_") == 0 ||
                                input.compare(ws_end, 4, "ghs_") == 0 ||
                                input.compare(ws_end, 4, "ghr_") == 0 ||
                                input.compare(ws_end, 11, "github_pat_") == 0 ||
                                input.compare(ws_end, 6, "glpat-") == 0 ||
                                input.compare(ws_end, 3, "sk-") == 0
                            );
                            if (first_looks_like_scheme && !next_is_header && !next_is_url && !next_is_known_token) {
                                pos = next_end;
                            }
                        }
                    } else if (header_view == "x-api-key:" || header_view == "private-token:") {
                        skip_value_token();
                    } else {
                        skip_value_token();
                        while (pos < input.size() && input[pos] == ';') {
                            size_t lookahead = pos + 1;
                            while (lookahead < input.size() && (input[lookahead] == ' ' || input[lookahead] == '\t')) {
                                ++lookahead;
                            }
                            size_t eq_pos = lookahead;
                            while (eq_pos < input.size() && is_token_body_char(static_cast<unsigned char>(input[eq_pos]))) {
                                ++eq_pos;
                            }
                            if (eq_pos > lookahead && eq_pos < input.size() && input[eq_pos] == '=') {
                                pos = eq_pos + 1;
                                skip_value_token();
                            } else {
                                break;
                            }
                        }
                    }
                    output += "[REDACTED]";
                    matched_header = true;
                    break;
                }
            }
        }
        if (!matched_header) {
            output.push_back(input[pos]);
            ++pos;
        }
    }
    return output;
}

inline std::string redact_url_userinfo(const std::string& input) {
    std::string output;
    output.reserve(input.size());
    size_t pos = 0;
    while (pos < input.size()) {
        size_t scheme_sep = input.find("://", pos);
        if (scheme_sep == std::string::npos) {
            output.append(input, pos, input.size() - pos);
            break;
        }
        size_t authority_start = scheme_sep + 3;
        output.append(input, pos, authority_start - pos);
        size_t authority_end = authority_start;
        while (authority_end < input.size()) {
            char ch = input[authority_end];
            if (ch == '/' || ch == '?' || ch == '#' || std::isspace(static_cast<unsigned char>(ch)) != 0 ||
                ch == '"' || ch == '\'' || ch == '<' || ch == '>' || ch == ')') {
                break;
            }
            ++authority_end;
        }
        size_t at_pos = input.rfind('@', authority_end - 1);
        if (at_pos != std::string::npos && at_pos >= authority_start && at_pos < authority_end) {
            output += "[REDACTED]@";
            output.append(input, at_pos + 1, authority_end - (at_pos + 1));
        } else {
            output.append(input, authority_start, authority_end - authority_start);
        }
        pos = authority_end;
    }
    return output;
}

inline std::string redact_query_parameters(const std::string& input) {
    std::string output;
    output.reserve(input.size());
    size_t pos = 0;
    while (pos < input.size()) {
        char ch = input[pos];
        if (ch == '?' || ch == '&') {
            output.push_back(ch);
            ++pos;
            size_t key_start = pos;
            while (pos < input.size() && input[pos] != '=' && input[pos] != '&' &&
                   input[pos] != '#' && std::isspace(static_cast<unsigned char>(input[pos])) == 0 &&
                   input[pos] != '"' && input[pos] != '\'' && input[pos] != ')') {
                ++pos;
            }
            if (pos < input.size() && input[pos] == '=') {
                std::string key = input.substr(key_start, pos - key_start);
                output.append(key);
                output.push_back('=');
                ++pos;
                size_t val_start = pos;
                while (pos < input.size() && input[pos] != '&' && input[pos] != '#' &&
                       std::isspace(static_cast<unsigned char>(input[pos])) == 0 &&
                       input[pos] != '"' && input[pos] != '\'' && input[pos] != ')' &&
                       input[pos] != ',' && input[pos] != ';') {
                    ++pos;
                }
                if (is_sensitive_query_key(key)) {
                    output += "[REDACTED]";
                } else {
                    output.append(input, val_start, pos - val_start);
                }
            } else {
                output.append(input, key_start, pos - key_start);
            }
        } else {
            output.push_back(ch);
            ++pos;
        }
    }
    return output;
}

inline std::string redact_known_tokens(const std::string& input) {
    static constexpr std::array<const char*, 8> kPrefixes = {{
        "github_pat_", "glpat-", "ghp_", "gho_", "ghu_", "ghs_", "ghr_", "sk-"
    }};
    std::string output;
    output.reserve(input.size());
    size_t pos = 0;
    while (pos < input.size()) {
        bool matched_token = false;
        if (is_word_boundary_before(input, pos)) {
            for (const char* prefix : kPrefixes) {
                std::string_view prefix_view(prefix);
                if (input.compare(pos, prefix_view.size(), prefix_view) == 0) {
                    size_t body_start = pos + prefix_view.size();
                    size_t body_end = body_start;
                    while (body_end < input.size() && is_token_body_char(static_cast<unsigned char>(input[body_end]))) {
                        ++body_end;
                    }
                    if (body_end - body_start >= 8) {
                        output += "[REDACTED_TOKEN]";
                        pos = body_end;
                        matched_token = true;
                        break;
                    }
                }
            }
        }
        if (!matched_token) {
            output.push_back(input[pos]);
            ++pos;
        }
    }
    return output;
}

inline std::string redact_pem_blocks(const std::string& input) {
    static constexpr std::string_view kBegin = "-----BEGIN ";
    static constexpr std::string_view kEndSuffix = "PRIVATE KEY-----";
    std::string output;
    output.reserve(input.size());
    size_t pos = 0;
    while (pos < input.size()) {
        size_t start = input.find(kBegin, pos);
        if (start == std::string::npos) {
            output.append(input, pos, input.size() - pos);
            break;
        }
        size_t hdr_end = input.find("-----", start + kBegin.size());
        if (hdr_end == std::string::npos) {
            output.append(input, pos, input.size() - pos);
            break;
        }
        std::string_view label(input.data() + start + kBegin.size(), hdr_end - (start + kBegin.size()));
        if (label.find("PRIVATE KEY") == std::string_view::npos) {
            output.append(input, pos, hdr_end + 5 - pos);
            pos = hdr_end + 5;
            continue;
        }
        output.append(input, pos, start - pos);
        output += "[REDACTED_PRIVATE_KEY]";
        size_t end_marker = input.find(kEndSuffix, hdr_end + 5);
        if (end_marker == std::string::npos) {
            break;
        }
        pos = end_marker + kEndSuffix.size();
    }
    return output;
}

inline bool is_sensitive_json_key(const std::string& raw_key) {
    std::string lower_key;
    lower_key.reserve(raw_key.size());
    for (char ch : raw_key) {
        lower_key.push_back(lower_ascii_char(ch));
    }
    static constexpr std::array<const char*, 9> kSensitive = {{
        "token", "secret", "password", "passwd", "authorization",
        "api_key", "apikey", "cookie", "private_key"
    }};
    for (const char* name : kSensitive) {
        if (lower_key == name) return true;
    }
    return false;
}

inline std::string redact_embedded_json_kv(const std::string& input) {
    std::string output;
    output.reserve(input.size());
    size_t pos = 0;
    while (pos < input.size()) {
        if (input[pos] == '"') {
            size_t key_start = pos + 1;
            size_t key_end = key_start;
            while (key_end < input.size() && input[key_end] != '"') {
                if (input[key_end] == '\\' && key_end + 1 < input.size()) {
                    key_end += 2;
                    continue;
                }
                ++key_end;
            }
            if (key_end < input.size() && input[key_end] == '"') {
                std::string key = input.substr(key_start, key_end - key_start);
                size_t cursor = key_end + 1;
                while (cursor < input.size() && (input[cursor] == ' ' || input[cursor] == '\t')) {
                    ++cursor;
                }
                if (cursor < input.size() && input[cursor] == ':' && is_sensitive_json_key(key)) {
                    ++cursor;
                    while (cursor < input.size() && (input[cursor] == ' ' || input[cursor] == '\t')) {
                        ++cursor;
                    }
                    if (cursor < input.size() && input[cursor] == '"') {
                        size_t val_start = cursor + 1;
                        size_t val_end = val_start;
                        while (val_end < input.size() && input[val_end] != '"') {
                            if (input[val_end] == '\\' && val_end + 1 < input.size()) {
                                val_end += 2;
                                continue;
                            }
                            ++val_end;
                        }
                        if (val_end < input.size() && input[val_end] == '"') {
                            std::string_view val_view(input.data() + val_start, val_end - val_start);
                            output.append(input, pos, val_start - pos);
                            if (!val_view.empty() && val_view != "[REDACTED]" &&
                                val_view != "[REDACTED_TOKEN]" && val_view != "[REDACTED_PRIVATE_KEY]") {
                                output += "[REDACTED]";
                            } else {
                                output.append(val_view);
                            }
                            output.push_back('"');
                            pos = val_end + 1;
                            continue;
                        }
                    }
                }
            }
        }
        output.push_back(input[pos]);
        ++pos;
    }
    return output;
}

inline std::string redact_secrets(const std::string& input) {
    if (input.empty()) {
        return input;
    }
    std::string step_zero = redact_pem_blocks(input);
    std::string step_one = redact_header_values(step_zero);
    std::string step_two = redact_url_userinfo(step_one);
    std::string step_three = redact_query_parameters(step_two);
    std::string step_four = redact_embedded_json_kv(step_three);
    return redact_known_tokens(step_four);
}

inline void redact_json_value(JsonValue& value) {
    if (value.is_string()) {
        value = JsonValue(redact_secrets(value.as_string()));
        return;
    }
    if (value.is_array()) {
        for (auto& element : value.as_array_mut()) {
            redact_json_value(element);
        }
        return;
    }
    if (value.is_object()) {
        for (auto& [key, element] : value.as_object_mut()) {
            if (element.is_string() && is_sensitive_json_key(key)) {
                const std::string& val_str = element.as_string();
                if (!val_str.empty() && val_str != "[REDACTED]" && val_str != "[REDACTED_TOKEN]" &&
                    val_str != "[REDACTED_PRIVATE_KEY]") {
                    element = JsonValue(std::string("[REDACTED]"));
                    continue;
                }
            }
            redact_json_value(element);
        }
    }
}

inline bool lookup_dotted_path(const JsonValue& source, const std::string& dotted_path, JsonValue& out_value) {
    const JsonValue* current = &source;
    size_t start = 0;
    while (start <= dotted_path.size()) {
        size_t dot = dotted_path.find('.', start);
        std::string segment = (dot == std::string::npos)
            ? dotted_path.substr(start)
            : dotted_path.substr(start, dot - start);
        if (segment.empty() || !current->is_object() || !current->contains(segment)) {
            return false;
        }
        current = &current->at_or_null(segment);
        if (dot == std::string::npos) {
            out_value = *current;
            return true;
        }
        start = dot + 1;
    }
    return false;
}

inline void insert_dotted_path(JsonValue& target, const std::string& dotted_path, JsonValue value) {
    JsonValue* current = &target;
    size_t start = 0;
    while (start <= dotted_path.size()) {
        size_t dot = dotted_path.find('.', start);
        std::string segment = (dot == std::string::npos)
            ? dotted_path.substr(start)
            : dotted_path.substr(start, dot - start);
        if (segment.empty()) {
            return;
        }
        if (dot == std::string::npos) {
            current->as_object_mut()[segment] = std::move(value);
            return;
        }
        if (!current->contains(segment) || !current->at_or_null(segment).is_object()) {
            current->as_object_mut()[segment] = JsonValue::object();
        }
        current = &current->as_object_mut()[segment];
        start = dot + 1;
    }
}

inline JsonValue project_json_fields(const JsonValue& source_object, const std::string& fields_csv) {
    if (!source_object.is_object() || fields_csv.empty()) {
        return source_object;
    }
    JsonValue projected = JsonValue::object();
    std::stringstream stream(fields_csv);
    std::string field_path;
    while (std::getline(stream, field_path, ',')) {
        while (!field_path.empty() && (field_path.front() == ' ' || field_path.front() == '\t')) {
            field_path.erase(field_path.begin());
        }
        while (!field_path.empty() && (field_path.back() == ' ' || field_path.back() == '\t')) {
            field_path.pop_back();
        }
        if (field_path.empty()) {
            continue;
        }
        JsonValue found_value;
        if (lookup_dotted_path(source_object, field_path, found_value)) {
            insert_dotted_path(projected, field_path, std::move(found_value));
        }
    }
    return projected;
}

inline bool is_interactive_stdin() {
    if (const char* ci_env = std::getenv("CI"); ci_env && *ci_env) {
        std::string ci_value(ci_env);
        std::transform(ci_value.begin(), ci_value.end(), ci_value.begin(), lower_ascii_char);
        if (ci_value != "0" && ci_value != "false") {
            return false;
        }
    }
    if (const char* non_interactive_env = std::getenv("GDPM_NON_INTERACTIVE"); non_interactive_env && *non_interactive_env) {
        std::string value(non_interactive_env);
        std::transform(value.begin(), value.end(), value.begin(), lower_ascii_char);
        if (value == "1" || value == "true") {
            return false;
        }
    }
#if !defined(_WIN32)
    return ::isatty(STDIN_FILENO) != 0;
#else
    return ::_isatty(::_fileno(stdin)) != 0;
#endif
}

}
