#pragma once
#include "cas_linker.hpp"
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

namespace gdpm {

struct GdpmRcConfig {
    std::string github_token;
    std::map<std::string, std::string> registry_tokens;
    std::map<std::string, std::string> registry_ca_bundles;
    std::map<std::string, std::string> mirrors; // prefix (must end with '/') -> target prefix
    int max_concurrency = 4;
    long request_timeout_sec = 30;
    int max_retries = 3;

    static std::string trim(std::string s) {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) s.erase(s.begin());
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
        return s;
    }
    static std::string unquote(std::string s) {
        s = trim(std::move(s));
        if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\''))) {
            return s.substr(1, s.size() - 2);
        }
        return s;
    }

    void load_file(const fs::path& path) {
        std::ifstream f(path);
        if (!f) return;
        std::string line, section, reg_alias;
        while (std::getline(f, line)) {
            line = trim(line);
            if (line.empty() || line[0] == ';' || line[0] == '#') continue;
            if (line.front() == '[' && line.back() == ']') {
                std::string hdr = trim(line.substr(1, line.size() - 2));
                if (hdr.rfind("registry ", 0) == 0) {
                    section = "registry";
                    reg_alias = unquote(hdr.substr(9));
                } else {
                    section = hdr;
                    reg_alias.clear();
                }
                continue;
            }
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = trim(line.substr(0, eq));
            std::string v = unquote(line.substr(eq + 1));
            if (section == "auth" && k == "github_token") {
                github_token = v;
            } else if (section == "registry" && !reg_alias.empty()) {
                if (k == "token") registry_tokens[reg_alias] = v;
                else if (k == "ca_bundle") registry_ca_bundles[reg_alias] = v;
            } else if (section == "mirrors") {
                if (!k.empty() && k.back() == '/' && !v.empty()) {
                    mirrors[k] = v;
                }
            } else if (section == "network") {
                try {
                    if (k == "max_concurrency") max_concurrency = std::stoi(v);
                    else if (k == "request_timeout_sec") request_timeout_sec = std::stol(v);
                    else if (k == "max_retries") max_retries = std::stoi(v);
                } catch (...) {}
            }
        }
    }

    static GdpmRcConfig load(const fs::path& project_root) {
        GdpmRcConfig cfg;
        if (const char* home = std::getenv("HOME"); home && *home) {
            cfg.load_file(fs::path(home) / ".gdpmrc");
        } else if (const char* user_profile = std::getenv("USERPROFILE"); user_profile && *user_profile) {
            cfg.load_file(fs::path(user_profile) / ".gdpmrc");
        }
        // Higher precedence: project local .gdpmrc
        cfg.load_file(project_root / ".gdpmrc");
        // Highest precedence: environment variables
        if (const char* gt = std::getenv("GITHUB_TOKEN"); gt && *gt) cfg.github_token = gt;
        else if (const char* ght = std::getenv("GH_TOKEN"); ght && *ght) cfg.github_token = ght;
        return cfg;
    }
};

} // namespace gdpm
