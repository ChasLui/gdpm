#pragma once
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#if defined(__APPLE__)
#include <crt_externs.h>
#elif !defined(_WIN32)
extern char** environ;
#endif

namespace gdpm {

struct GdpmRcConfig {
    std::string github_token;
    std::map<std::string, std::string> registry_tokens;
    std::map<std::string, std::string> registry_ca_bundles;
    std::map<std::string, std::string> registry_urls;
    std::map<std::string, std::string> mirrors;
    long request_timeout_sec = 30;
    int max_retries = 3;

    static std::string trim(std::string s) {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) s.erase(s.begin());
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
        return s;
    }

    static std::string strip_inline_comment(const std::string& raw) {
        bool in_single = false;
        bool in_double = false;
        bool escaped = false;
        for (size_t i = 0; i < raw.size(); ++i) {
            char ch = raw[i];
            if (escaped) {
                escaped = false;
                continue;
            }
            if (in_double && ch == '\\') {
                escaped = true;
                continue;
            }
            if (!in_single && ch == '"') {
                in_double = !in_double;
                continue;
            }
            if (!in_double && ch == '\'') {
                in_single = !in_single;
                continue;
            }
            if (!in_single && !in_double && (ch == '#' || ch == ';')) {
                return raw.substr(0, i);
            }
        }
        return raw;
    }

    static std::string unquote(std::string s) {
        s = trim(std::move(s));
        if (s.size() >= 2 && (s.front() == '"' || s.front() == '\'')) {
            char q = s.front();
            std::string out;
            out.reserve(s.size() - 2);
            bool escaped = false;
            size_t i = 1;
            for (; i < s.size(); ++i) {
                char ch = s[i];
                if (q == '"' && escaped) {
                    if (ch == '"' || ch == '\\') out.push_back(ch);
                    else if (ch == 'n') out.push_back('\n');
                    else if (ch == 'r') out.push_back('\r');
                    else if (ch == 't') out.push_back('\t');
                    else { out.push_back('\\'); out.push_back(ch); }
                    escaped = false;
                    continue;
                }
                if (q == '"' && ch == '\\') {
                    escaped = true;
                    continue;
                }
                if (ch == q) {
                    if (trim(s.substr(i + 1)).empty()) return out;
                    return s;
                }
                out.push_back(ch);
            }
        }
        return s;
    }

    static bool parse_strict_long(const std::string& s, long& out) {
        if (s.empty()) return false;
        try {
            size_t pos = 0;
            long val = std::stol(s, &pos, 10);
            if (pos != s.size()) return false;
            out = val;
            return true;
        } catch (...) {
            return false;
        }
    }

    static size_t find_unquoted_eq(const std::string& line) {
        bool in_single = false;
        bool in_double = false;
        bool escaped = false;
        for (size_t i = 0; i < line.size(); ++i) {
            char ch = line[i];
            if (escaped) { escaped = false; continue; }
            if (in_double && ch == '\\') { escaped = true; continue; }
            if (!in_single && ch == '"') { in_double = !in_double; continue; }
            if (!in_double && ch == '\'') { in_single = !in_single; continue; }
            if (!in_single && !in_double && ch == '=') return i;
        }
        return std::string::npos;
    }

    void load_file(const std::filesystem::path& path) {
        std::ifstream f(path);
        if (!f) return;
        std::string line, section, reg_alias;
        bool first_line = true;
        while (std::getline(f, line)) {
            if (first_line) {
                first_line = false;
                if (line.size() >= 3 &&
                    static_cast<unsigned char>(line[0]) == 0xEF &&
                    static_cast<unsigned char>(line[1]) == 0xBB &&
                    static_cast<unsigned char>(line[2]) == 0xBF) {
                    line.erase(0, 3);
                }
            }
            line = trim(strip_inline_comment(line));
            if (line.empty()) continue;
            if (line.front() == '[' && line.back() == ']') {
                std::string hdr = trim(line.substr(1, line.size() - 2));
                if (hdr.size() > 8 && hdr.compare(0, 8, "registry") == 0 &&
                    (hdr[8] == ' ' || hdr[8] == '\t')) {
                    section = "registry";
                    reg_alias = unquote(hdr.substr(9));
                } else {
                    section = hdr;
                    reg_alias.clear();
                }
                continue;
            }
            auto eq = find_unquoted_eq(line);
            if (eq == std::string::npos) continue;
            std::string k = unquote(line.substr(0, eq));
            std::string v = unquote(line.substr(eq + 1));
            if (section == "auth" && k == "github_token") {
                if (!v.empty()) github_token = v;
            } else if (section == "registry" && !reg_alias.empty()) {
                if (k == "token" && !v.empty()) registry_tokens[reg_alias] = v;
                else if (k == "ca_bundle" && !v.empty()) registry_ca_bundles[reg_alias] = v;
                else if (k == "url" && !v.empty()) registry_urls[reg_alias] = v;
            } else if (section == "mirrors") {
                if (!k.empty() && k.back() == '/' && !v.empty()) {
                    if (v.back() != '/') v.push_back('/');
                    mirrors[k] = v;
                }
            } else if (section == "network") {
                long parsed = 0;
                if (k == "request_timeout_sec" && parse_strict_long(v, parsed)) {
                    request_timeout_sec = std::clamp(parsed, 1L, 600L);
                } else if (k == "max_retries" && parse_strict_long(v, parsed)) {
                    max_retries = static_cast<int>(std::clamp(parsed, 0L, 10L));
                }
            }
        }
    }

    static char** process_environ() {
#if defined(__APPLE__)
        return *_NSGetEnviron();
#elif defined(_WIN32)
        return _environ;
#else
        return environ;
#endif
    }

    static GdpmRcConfig load(const std::filesystem::path& project_root) {
        GdpmRcConfig cfg;
        if (const char* home = std::getenv("HOME"); home && *home) {
            cfg.load_file(std::filesystem::path(home) / ".gdpmrc");
        } else if (const char* user_profile = std::getenv("USERPROFILE"); user_profile && *user_profile) {
            cfg.load_file(std::filesystem::path(user_profile) / ".gdpmrc");
        }
        cfg.load_file(project_root / ".gdpmrc");
        if (const char* gt = std::getenv("GITHUB_TOKEN"); gt && *gt) cfg.github_token = gt;
        else if (const char* ght = std::getenv("GH_TOKEN"); ght && *ght) cfg.github_token = ght;
        static constexpr const char* kPrefix = "GDPM_TOKEN_";
        static constexpr size_t kPrefixLen = 11;
        char** envp = process_environ();
        if (envp) {
            for (char** cur = envp; *cur != nullptr; ++cur) {
                std::string entry(*cur);
                if (entry.compare(0, kPrefixLen, kPrefix) == 0) {
                    auto eq = entry.find('=');
                    if (eq != std::string::npos && eq > kPrefixLen) {
                        std::string alias = entry.substr(kPrefixLen, eq - kPrefixLen);
                        std::string val = entry.substr(eq + 1);
                        std::transform(alias.begin(), alias.end(), alias.begin(), [](unsigned char c) {
                            return static_cast<char>(std::tolower(c));
                        });
                        if (!val.empty()) {
                            cfg.registry_tokens[alias] = std::move(val);
                        }
                    }
                }
            }
        }
        return cfg;
    }
};

}
