#pragma once
#include "sha256.hpp"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>
#if !defined(_WIN32)
#include <unistd.h>
#else
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
#if !defined(__EMSCRIPTEN__)
#include <curl/curl.h>
#include <thread>
#endif

namespace gdpm {

struct HttpResponse {
    long status_code = 0;
    std::string body;
    std::map<std::string, std::string> headers;
    std::string error;
    std::string file_sha256;
    uint64_t bytes_written = 0;
    bool from_cache = false;
};

inline std::string http_lower_ascii(std::string value) {
    for (char& ch : value) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return value;
}

inline std::string extract_scheme_lower(const std::string& url) {
    auto scheme_end = url.find("://");
    if (scheme_end == std::string::npos) return "";
    return http_lower_ascii(url.substr(0, scheme_end));
}

inline std::string extract_host_port(const std::string& url) {
    auto scheme_end = url.find("://");
    if (scheme_end == std::string::npos) return "";
    std::string scheme = http_lower_ascii(url.substr(0, scheme_end));
    size_t start = scheme_end + 3;
    size_t end = url.find_first_of("/?#", start);
    std::string authority = (end == std::string::npos) ? url.substr(start) : url.substr(start, end - start);
    size_t at_pos = authority.rfind('@');
    if (at_pos != std::string::npos) authority = authority.substr(at_pos + 1);
    authority = http_lower_ascii(std::move(authority));
    if (scheme == "http" && authority.size() > 3 && authority.compare(authority.size() - 3, 3, ":80") == 0) {
        authority.erase(authority.size() - 3);
    } else if (scheme == "https" && authority.size() > 4 && authority.compare(authority.size() - 4, 4, ":443") == 0) {
        authority.erase(authority.size() - 4);
    }
    return authority;
}

inline std::string extract_host_only(const std::string& url) {
    std::string hp = extract_host_port(url);
    if (hp.empty()) return "";
    if (hp.front() == '[') {
        auto rb = hp.find(']');
        return (rb == std::string::npos) ? hp : hp.substr(1, rb - 1);
    }
    auto colon = hp.rfind(':');
    return (colon == std::string::npos) ? hp : hp.substr(0, colon);
}

inline bool is_cloud_metadata_host(const std::string& url) {
    std::string h = extract_host_only(url);
    if (h.empty()) return false;
    if (h == "metadata.google.internal" || h == "metadata.goog" || h == "fd00:ec2::254") return true;
    if (h.rfind("169.254.", 0) == 0) return true;
    if (h.rfind("fe80:", 0) == 0) return true;
    return false;
}

inline bool is_private_or_loopback_host(const std::string& url) {
    std::string h = extract_host_only(url);
    if (h.empty()) return false;
    if (h == "localhost" || h == "::1" || h == "0.0.0.0" || h == "::") return true;
    if (h.rfind("127.", 0) == 0 || h.rfind("10.", 0) == 0 || h.rfind("192.168.", 0) == 0) return true;
    if (h.rfind("172.", 0) == 0) {
        auto dot2 = h.find('.', 4);
        if (dot2 != std::string::npos && dot2 > 4) {
            try {
                int second = std::stoi(h.substr(4, dot2 - 4));
                if (second >= 16 && second <= 31) return true;
            } catch (...) {}
        }
    }
    if (h.rfind("fc", 0) == 0 || h.rfind("fd", 0) == 0) {
        if (h.find(':') != std::string::npos) return true;
    }
    return false;
}

inline void strip_sensitive_headers(std::map<std::string, std::string>& headers) {
    for (auto it = headers.begin(); it != headers.end(); ) {
        std::string key = http_lower_ascii(it->first);
        if (key == "authorization" || key == "proxy-authorization" || key == "cookie" ||
            key == "x-api-key" || key == "private-token") {
            it = headers.erase(it);
        } else {
            ++it;
        }
    }
}

inline bool percent_decode_url_path_strict(const std::string& input, std::string& out) {
    out.clear();
    out.reserve(input.size());
    auto hex_val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '%' && i + 2 < input.size()) {
            int hi = hex_val(input[i + 1]);
            int lo = hex_val(input[i + 2]);
            if (hi >= 0 && lo >= 0) {
                char decoded = static_cast<char>((hi << 4) | lo);
                if (decoded == '\0') return false;
                out.push_back(decoded);
                i += 2;
                continue;
            }
        }
        if (input[i] == '\0') return false;
        out.push_back(input[i]);
    }
    return true;
}

inline bool has_rfc3986_scheme_prefix(const std::string& url) {
    auto sep = url.find("://");
    if (sep == std::string::npos || sep == 0) return false;
    unsigned char first = static_cast<unsigned char>(url[0]);
    if (!std::isalpha(first)) return false;
    for (size_t i = 1; i < sep; ++i) {
        unsigned char c = static_cast<unsigned char>(url[i]);
        if (!std::isalnum(c) && c != '+' && c != '-' && c != '.') return false;
    }
    return true;
}

inline std::string resolve_redirect_url(const std::string& current_url, const std::string& location) {
    if (has_rfc3986_scheme_prefix(location)) return location;
    auto sc = current_url.find("://");
    if (sc == std::string::npos) return location;
    std::string scheme = http_lower_ascii(current_url.substr(0, sc));
    if (location.rfind("//", 0) == 0) return scheme + ":" + location;
    size_t auth_end = current_url.find_first_of("/?#", sc + 3);
    std::string origin = (auth_end == std::string::npos) ? current_url : current_url.substr(0, auth_end);
    if (!location.empty() && location.front() == '/') return origin + location;
    std::string path_part = (auth_end == std::string::npos) ? "/" : current_url.substr(auth_end);
    size_t q = path_part.find_first_of("?#");
    if (q != std::string::npos) path_part = path_part.substr(0, q);
    if (!location.empty() && (location.front() == '?' || location.front() == '#')) {
        return origin + path_part + location;
    }
    size_t last_slash = path_part.rfind('/');
    std::string base_dir = (last_slash == std::string::npos) ? "/" : path_part.substr(0, last_slash + 1);
    return origin + base_dir + location;
}

inline int compute_backoff_ms(int base_delay_ms, int attempt) {
    if (base_delay_ms <= 0) return 0;
    int clamped = std::clamp(attempt, 0, 10);
    uint64_t delay = static_cast<uint64_t>(base_delay_ms) << static_cast<unsigned>(clamped);
    return static_cast<int>(std::min<uint64_t>(delay, 4000ULL));
}

inline std::string rewrite_mirror_url(
    const std::string& url,
    const std::map<std::string, std::string>& mirrors,
    bool& crossed_host
) {
    crossed_host = false;
    std::string best_prefix;
    std::string best_target;
    std::string url_scheme = extract_scheme_lower(url);
    std::string url_host = extract_host_port(url);
    auto sep = url.find("://");
    size_t path_start = (sep == std::string::npos) ? url.size() : url.find('/', sep + 3);
    std::string url_norm_prefix = (path_start == std::string::npos)
        ? http_lower_ascii(url)
        : (http_lower_ascii(url.substr(0, path_start)) + url.substr(path_start));

    for (const auto& [prefix, target] : mirrors) {
        if (prefix.empty() || prefix.back() != '/' || target.empty()) continue;
        auto psep = prefix.find("://");
        size_t ppath_start = (psep == std::string::npos) ? prefix.size() : prefix.find('/', psep + 3);
        std::string pnorm = (ppath_start == std::string::npos)
            ? http_lower_ascii(prefix)
            : (http_lower_ascii(prefix.substr(0, ppath_start)) + prefix.substr(ppath_start));
        if (url_norm_prefix.rfind(pnorm, 0) == 0 && pnorm.size() > best_prefix.size()) {
            best_prefix = pnorm;
            best_target = target;
            if (best_target.back() != '/') best_target.push_back('/');
        }
    }
    if (!best_prefix.empty()) {
        std::string rewritten = best_target + url.substr(best_prefix.size());
        crossed_host = (url_host != extract_host_port(rewritten)) ||
                       (url_scheme != extract_scheme_lower(rewritten));
        return rewritten;
    }
    return url;
}

#if !defined(__EMSCRIPTEN__)
struct StreamCtx {
    std::ofstream* ofs = nullptr;
    Sha256* hasher = nullptr;
    std::string* body = nullptr;
    uint64_t total = 0;
    uint64_t max_bytes = 32ULL * 1024 * 1024;
    bool limit_exceeded = false;
};

inline size_t curl_write_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    size_t n = size * nmemb;
    auto* ctx = static_cast<StreamCtx*>(userdata);
    if (ctx->total + n > ctx->max_bytes) {
        ctx->limit_exceeded = true;
        return 0;
    }
    if (ctx->ofs) {
        ctx->ofs->write(ptr, static_cast<std::streamsize>(n));
        if (!(*ctx->ofs)) return 0;
    }
    if (ctx->hasher) ctx->hasher->update(reinterpret_cast<const uint8_t*>(ptr), n);
    if (ctx->body) ctx->body->append(ptr, n);
    ctx->total += n;
    return n;
}

inline size_t curl_header_cb(char* buffer, size_t size, size_t nitems, void* userdata) {
    size_t n = size * nitems;
    auto* hdrs = static_cast<std::map<std::string, std::string>*>(userdata);
    std::string line(buffer, n);
    if (line.rfind("HTTP/", 0) == 0) {
        hdrs->clear();
        return n;
    }
    auto colon = line.find(':');
    if (colon != std::string::npos) {
        std::string key = line.substr(0, colon);
        for (char& ch : key) {
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        }
        std::string val = line.substr(colon + 1);
        while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) val.erase(val.begin());
        while (!val.empty() && (val.back() == '\r' || val.back() == '\n' || val.back() == ' ' || val.back() == '\t')) val.pop_back();
        (*hdrs)[key] = val;
    }
    return n;
}

inline bool is_retryable_http_status(long status_code) {
    return status_code == 429 || status_code == 500 || status_code == 502 ||
           status_code == 503 || status_code == 504;
}

inline bool is_retryable_curl_code(CURLcode curl_code) {
    return curl_code == CURLE_OPERATION_TIMEDOUT ||
           curl_code == CURLE_COULDNT_CONNECT ||
           curl_code == CURLE_RECV_ERROR ||
           curl_code == CURLE_GOT_NOTHING;
}

inline bool parse_retry_after_seconds(const std::map<std::string, std::string>& headers, long& out_seconds) {
    auto iter = headers.find("retry-after");
    if (iter == headers.end() || iter->second.empty()) {
        return false;
    }
    const std::string& raw = iter->second;
    for (unsigned char ch : raw) {
        if (!std::isdigit(ch)) {
            return false;
        }
    }
    try {
        out_seconds = std::stol(raw);
        return out_seconds >= 0;
    } catch (...) {
        return false;
    }
}

inline int retry_base_delay_ms() {
    if (const char* env_ms = std::getenv("GDPM_RETRY_BASE_MS"); env_ms && *env_ms) {
        try {
            int parsed = std::stoi(env_ms);
            if (parsed >= 0 && parsed <= 5000) {
                return parsed;
            }
        } catch (...) {}
    }
    return 200;
}

inline bool read_http_cache_files(
    const std::filesystem::path& cache_root,
    const std::string& cache_key,
    std::string& out_etag,
    std::string& out_last_modified,
    std::string& out_body
) {
    std::filesystem::path entry_path = cache_root / (cache_key + ".cache");
    std::ifstream ifs(entry_path, std::ios::binary);
    if (!ifs) return false;
    std::string header_len_str;
    if (!std::getline(ifs, out_etag) || !std::getline(ifs, out_last_modified) || !std::getline(ifs, header_len_str)) {
        return false;
    }
    if (!out_etag.empty() && out_etag.back() == '\r') out_etag.pop_back();
    if (!out_last_modified.empty() && out_last_modified.back() == '\r') out_last_modified.pop_back();
    if (!header_len_str.empty() && header_len_str.back() == '\r') header_len_str.pop_back();
    size_t expected_len = 0;
    try {
        size_t pos = 0;
        expected_len = static_cast<size_t>(std::stoull(header_len_str, &pos, 10));
        if (pos != header_len_str.size()) return false;
    } catch (...) {
        return false;
    }
    std::ostringstream buffer;
    buffer << ifs.rdbuf();
    out_body = buffer.str();
    if (out_body.size() != expected_len) return false;
    return !out_etag.empty() || !out_last_modified.empty();
}

inline void ensure_curl_global_init() {
    static std::once_flag init_flag;
    std::call_once(init_flag, []() { ::curl_global_init(CURL_GLOBAL_DEFAULT); });
}

inline void remove_http_cache_entry(const std::filesystem::path& cache_root, const std::string& cache_key) {
    std::error_code ec;
    std::filesystem::remove(cache_root / (cache_key + ".cache"), ec);
}

inline void write_http_cache_files(
    const std::filesystem::path& cache_root,
    const std::string& cache_key,
    const std::string& etag,
    const std::string& last_modified,
    const std::string& body
) {
    static std::atomic<uint64_t> cache_seq{0};
    unsigned long pid =
#if !defined(_WIN32)
        static_cast<unsigned long>(::getpid());
#else
        static_cast<unsigned long>(::GetCurrentProcessId());
#endif
    std::error_code ec;
    std::filesystem::create_directories(cache_root, ec);
    if (ec) return;
    std::filesystem::path entry_path = cache_root / (cache_key + ".cache");
    std::filesystem::path tmp_path = entry_path;
    tmp_path += ".tmp." + std::to_string(pid) + "." + std::to_string(cache_seq.fetch_add(1, std::memory_order_relaxed));
    {
        std::ofstream ofs(tmp_path, std::ios::binary | std::ios::trunc);
        if (!ofs) return;
        ofs << etag << "\n" << last_modified << "\n" << body.size() << "\n";
        ofs.write(body.data(), static_cast<std::streamsize>(body.size()));
        ofs.flush();
        if (!ofs) { std::filesystem::remove(tmp_path, ec); return; }
        ofs.close();
        if (ofs.fail()) { std::filesystem::remove(tmp_path, ec); return; }
    }
    std::filesystem::rename(tmp_path, entry_path, ec);
    if (ec) {
        std::filesystem::remove(tmp_path, ec);
    }
}
#endif

inline HttpResponse http_get(
    const std::string& initial_url,
    const std::map<std::string, std::string>& initial_headers,
    const std::string& download_file_path = "",
    const std::map<std::string, std::string>& mirrors = {},
    long timeout_sec = 30,
    const std::string& ca_bundle = "",
    int max_retries = 3,
    const std::string& cache_dir = ""
) {
    HttpResponse resp;
    if (initial_url.find('\0') != std::string::npos) {
        resp.error = "Security violation: NUL byte forbidden in URL";
        return resp;
    }
    bool mirror_crossed = false;
    std::string current_url = rewrite_mirror_url(initial_url, mirrors, mirror_crossed);
    auto base_headers = initial_headers;
    if (mirror_crossed) {
        strip_sensitive_headers(base_headers);
    }

    if (extract_scheme_lower(current_url) == "file") {
        std::string local_path = current_url.substr(7);
        if (local_path.rfind("localhost/", 0) == 0) {
            local_path.erase(0, 9);
        }
        auto qpos = local_path.find_first_of("?#");
        if (qpos != std::string::npos) local_path = local_path.substr(0, qpos);
        std::string decoded_path;
        if (!percent_decode_url_path_strict(local_path, decoded_path)) {
            resp.status_code = 0;
            resp.error = "Security violation: NUL byte forbidden in file:// URL";
            return resp;
        }
        local_path = std::move(decoded_path);
#if defined(_WIN32)
        if (local_path.size() >= 3 && local_path[0] == '/' &&
            std::isalpha(static_cast<unsigned char>(local_path[1])) && local_path[2] == ':') {
            local_path.erase(local_path.begin());
        }
#endif
        std::error_code ec;
        auto st = std::filesystem::status(local_path, ec);
        if (ec || !std::filesystem::is_regular_file(st)) {
            resp.status_code = 404;
            resp.error = "Local file not found: " + local_path;
            return resp;
        }
        if (!download_file_path.empty()) {
            std::error_code eq_ec;
            if (std::filesystem::weakly_canonical(local_path, eq_ec) ==
                std::filesystem::weakly_canonical(download_file_path, eq_ec)) {
                resp.status_code = 0;
                resp.error = "Source and destination paths are identical";
                return resp;
            }
        }
        uint64_t max_bytes = download_file_path.empty() ? (32ULL * 1024 * 1024) : (512ULL * 1024 * 1024);
        std::ifstream ifs(local_path, std::ios::binary);
        if (!ifs) {
            resp.status_code = 404;
            resp.error = "Local file not found: " + local_path;
            return resp;
        }
        resp.status_code = 200;
        if (!download_file_path.empty()) {
            std::filesystem::path dst_p(download_file_path);
            std::filesystem::path tmp_p = dst_p;
            tmp_p += ".dl.tmp." + std::to_string(
#if !defined(_WIN32)
                static_cast<unsigned long>(::getpid())
#else
                static_cast<unsigned long>(::GetCurrentProcessId())
#endif
            );
            std::ofstream ofs(tmp_p, std::ios::binary | std::ios::trunc);
            if (!ofs) {
                resp.status_code = 0;
                resp.error = "Cannot open destination file: " + download_file_path;
                return resp;
            }
            Sha256 hasher;
            std::vector<uint8_t> buf(65536);
            while (ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size())) || ifs.gcount() > 0) {
                auto n = static_cast<size_t>(ifs.gcount());
                if (resp.bytes_written + n > max_bytes) {
                    ofs.close();
                    std::filesystem::remove(tmp_p, ec);
                    resp.status_code = 0;
                    resp.error = "Response exceeded maximum allowed size";
                    return resp;
                }
                ofs.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(n));
                if (!ofs) {
                    ofs.close();
                    std::filesystem::remove(tmp_p, ec);
                    resp.status_code = 0;
                    resp.error = "Failed writing destination file: " + download_file_path;
                    return resp;
                }
                hasher.update(buf.data(), n);
                resp.bytes_written += n;
            }
            ofs.flush();
            ofs.close();
            if (ifs.bad() || ofs.fail()) {
                std::filesystem::remove(tmp_p, ec);
                resp.status_code = 0;
                resp.error = "Local file transfer I/O error";
                return resp;
            }
            std::filesystem::rename(tmp_p, dst_p, ec);
            if (ec) {
                std::filesystem::remove(tmp_p, ec);
                resp.status_code = 0;
                resp.error = "Failed committing destination file: " + download_file_path;
                return resp;
            }
            resp.file_sha256 = hasher.hex();
        } else {
            std::vector<char> buf(65536);
            while (ifs.read(buf.data(), static_cast<std::streamsize>(buf.size())) || ifs.gcount() > 0) {
                auto n = static_cast<size_t>(ifs.gcount());
                if (resp.body.size() + n > max_bytes) {
                    resp.status_code = 0;
                    resp.error = "Response exceeded maximum allowed size";
                    return resp;
                }
                resp.body.append(buf.data(), n);
            }
            if (ifs.bad()) {
                resp.status_code = 0;
                resp.error = "Failed reading local file: " + local_path;
                return resp;
            }
            resp.bytes_written = resp.body.size();
        }
        return resp;
    }

#if defined(__EMSCRIPTEN__)
    (void)timeout_sec;
    (void)ca_bundle;
    (void)max_retries;
    (void)cache_dir;
    resp.status_code = 0;
    resp.error = "Direct HTTP(S) transport is disabled in browser WASM sandbox; use file:// virtual registry paths";
    return resp;
#else
    if (is_cloud_metadata_host(current_url)) {
        resp.error = "Security violation: access to link-local or cloud metadata host is forbidden";
        return resp;
    }
    bool initial_is_private = is_private_or_loopback_host(current_url);
    std::string active_ca_bundle = ca_bundle;

    ensure_curl_global_init();
    int retries_allowed = std::clamp(max_retries, 0, 10);
    int base_delay = retry_base_delay_ms();
    static std::atomic<uint64_t> dl_seq{0};

    for (int hop = 0; hop < 6; ++hop) {
        std::string current_scheme = extract_scheme_lower(current_url);
        if (current_scheme != "http" && current_scheme != "https") {
            resp.error = "Security violation: forbidden scheme";
            return resp;
        }
        if (is_cloud_metadata_host(current_url)) {
            resp.error = "Security violation: access to link-local or cloud metadata host is forbidden";
            return resp;
        }
        if (hop > 0 && !initial_is_private && is_private_or_loopback_host(current_url)) {
            resp.error = "Security violation: redirect from public host to private/loopback host is forbidden";
            return resp;
        }

        bool use_cache = download_file_path.empty() && !cache_dir.empty() &&
                         (current_scheme == "http" || current_scheme == "https");
        std::string cache_key;
        std::string cached_etag;
        std::string cached_last_modified;
        std::string cached_body;
        bool has_cache = false;
        auto req_headers = base_headers;

        if (use_cache) {
            std::filesystem::path cache_root(cache_dir);
            std::string key_material = current_url;
            for (const auto& [hk, hv] : base_headers) {
                std::string lk = http_lower_ascii(hk);
                if (lk == "accept" || lk == "authorization" || lk == "cookie" || lk == "x-api-key" || lk == "private-token") {
                    key_material += "\n" + lk + ":" + sha256_string(hv);
                }
            }
            cache_key = sha256_string(key_material);
            has_cache = read_http_cache_files(
                cache_root,
                cache_key,
                cached_etag,
                cached_last_modified,
                cached_body
            );
            if (has_cache) {
                if (!cached_etag.empty()) req_headers["If-None-Match"] = cached_etag;
                if (!cached_last_modified.empty()) req_headers["If-Modified-Since"] = cached_last_modified;
            }
        }

        bool follow_redirect = false;
        std::string next_redirect_url;

        for (int attempt = 0; attempt <= retries_allowed; ++attempt) {
            CURL* curl = curl_easy_init();
            if (!curl) {
                resp.error = "curl_easy_init failed";
                return resp;
            }

            resp = HttpResponse{};
            std::ofstream ofs;
            std::filesystem::path dl_tmp_path;
            Sha256 hasher;
            StreamCtx sctx;
            if (!download_file_path.empty()) {
                dl_tmp_path = download_file_path;
                dl_tmp_path += ".dl.tmp." + std::to_string(
#if !defined(_WIN32)
                    static_cast<unsigned long>(::getpid())
#else
                    static_cast<unsigned long>(::GetCurrentProcessId())
#endif
                ) + "." + std::to_string(dl_seq.fetch_add(1, std::memory_order_relaxed));
                ofs.open(dl_tmp_path, std::ios::binary | std::ios::trunc);
                if (!ofs) {
                    curl_easy_cleanup(curl);
                    resp.error = "Cannot open destination file: " + download_file_path;
                    return resp;
                }
                sctx.ofs = &ofs;
                sctx.hasher = &hasher;
                sctx.max_bytes = 512ULL * 1024 * 1024;
            } else {
                sctx.body = &resp.body;
                sctx.max_bytes = 32ULL * 1024 * 1024;
            }

            auto cleanup_dl_tmp = [&]() {
                std::error_code rm_ec;
                if (ofs.is_open()) ofs.close();
                if (!dl_tmp_path.empty()) std::filesystem::remove(dl_tmp_path, rm_ec);
            };

            struct curl_slist* hlist = nullptr;
            for (const auto& [k, v] : req_headers) {
                if (k.find_first_of("\r\n") != std::string::npos || v.find_first_of("\r\n") != std::string::npos ||
                    k.find('\0') != std::string::npos || v.find('\0') != std::string::npos) {
                    if (hlist) curl_slist_free_all(hlist);
                    cleanup_dl_tmp();
                    curl_easy_cleanup(curl);
                    resp.error = "Security violation: CRLF or NUL forbidden in HTTP header";
                    return resp;
                }
                struct curl_slist* next_node = curl_slist_append(hlist, (k + ": " + v).c_str());
                if (!next_node) {
                    if (hlist) curl_slist_free_all(hlist);
                    cleanup_dl_tmp();
                    curl_easy_cleanup(curl);
                    resp.error = "Out of memory building HTTP headers";
                    return resp;
                }
                hlist = next_node;
            }

            curl_easy_setopt(curl, CURLOPT_URL, current_url.c_str());
            curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hlist);
            curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
#if LIBCURL_VERSION_NUM >= 0x075500
            curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
#else
            curl_easy_setopt(curl, CURLOPT_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
#endif
            long connect_timeout = std::min<long>(timeout_sec, 15L);
            curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, connect_timeout);
            if (download_file_path.empty()) {
                curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_sec);
            } else {
                long archive_timeout = std::min<long>(std::max<long>(timeout_sec, timeout_sec * 4L), 600L);
                curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
                curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, timeout_sec);
                curl_easy_setopt(curl, CURLOPT_TIMEOUT, archive_timeout);
            }
            if (!active_ca_bundle.empty()) curl_easy_setopt(curl, CURLOPT_CAINFO, active_ca_bundle.c_str());
            curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "gzip");
            curl_easy_setopt(curl, CURLOPT_USERAGENT, "gdpm/0.2.0");
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sctx);
            curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, curl_header_cb);
            curl_easy_setopt(curl, CURLOPT_HEADERDATA, &resp.headers);

            CURLcode rc = curl_easy_perform(curl);
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &resp.status_code);
            curl_slist_free_all(hlist);
            curl_easy_cleanup(curl);

            bool write_failed = false;
            if (ofs.is_open()) {
                ofs.flush();
                if (ofs.fail()) write_failed = true;
                ofs.close();
                if (ofs.fail()) write_failed = true;
            }

            if (sctx.limit_exceeded) {
                cleanup_dl_tmp();
                resp.error = "Response exceeded maximum allowed size";
                return resp;
            }

            if (rc != CURLE_OK) {
                cleanup_dl_tmp();
                resp.error = curl_easy_strerror(rc);
                if (attempt < retries_allowed && is_retryable_curl_code(rc)) {
                    int delay_ms = compute_backoff_ms(base_delay, attempt);
                    if (delay_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
                    continue;
                }
                return resp;
            }

            if (write_failed) {
                cleanup_dl_tmp();
                resp.status_code = 0;
                resp.error = "Failed flushing downloaded file to disk";
                return resp;
            }

            if (resp.status_code == 304) {
                cleanup_dl_tmp();
                if (has_cache) {
                    resp.status_code = 200;
                    resp.body = cached_body;
                    resp.bytes_written = cached_body.size();
                    resp.from_cache = true;
                    return resp;
                }
                resp.error = "Unexpected HTTP 304 without cached entry";
                return resp;
            }

            if (resp.status_code == 301 || resp.status_code == 302 || resp.status_code == 303 ||
                resp.status_code == 307 || resp.status_code == 308) {
                cleanup_dl_tmp();
                auto it = resp.headers.find("location");
                if (it == resp.headers.end() || it->second.empty()) {
                    resp.error = "Redirect without Location header";
                    return resp;
                }
                std::string next_url = resolve_redirect_url(current_url, it->second);
                std::string next_scheme = extract_scheme_lower(next_url);
                if (next_url.find('\0') != std::string::npos || (next_scheme != "http" && next_scheme != "https")) {
                    resp.error = "Security violation: redirect to forbidden scheme";
                    return resp;
                }
                if (current_scheme == "https" && next_scheme == "http") {
                    resp.error = "Security violation: HTTPS to HTTP downgrade redirect forbidden";
                    return resp;
                }
                if (extract_host_port(next_url) != extract_host_port(current_url) || next_scheme != current_scheme) {
                    strip_sensitive_headers(base_headers);
                    active_ca_bundle.clear();
                }
                next_redirect_url = next_url;
                follow_redirect = true;
                break;
            }

            if (is_retryable_http_status(resp.status_code) && attempt < retries_allowed) {
                cleanup_dl_tmp();
                long retry_after_sec = 0;
                if (parse_retry_after_seconds(resp.headers, retry_after_sec)) {
                    if (retry_after_sec > 30) {
                        resp.error = "Upstream Retry-After exceeded 30s limit";
                        return resp;
                    }
                    if (retry_after_sec > 0 && base_delay > 0) {
                        std::this_thread::sleep_for(std::chrono::seconds(retry_after_sec));
                    }
                } else {
                    int delay_ms = compute_backoff_ms(base_delay, attempt);
                    if (delay_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
                }
                continue;
            }

            resp.bytes_written = sctx.total;
            if (!download_file_path.empty()) {
                if (resp.status_code >= 200 && resp.status_code < 300) {
                    std::error_code ren_ec;
                    std::filesystem::rename(dl_tmp_path, download_file_path, ren_ec);
                    if (ren_ec) {
                        cleanup_dl_tmp();
                        resp.status_code = 0;
                        resp.error = "Failed committing downloaded file: " + download_file_path;
                        return resp;
                    }
                    resp.file_sha256 = hasher.hex();
                } else {
                    cleanup_dl_tmp();
                }
            } else if (use_cache) {
                if (resp.status_code == 200) {
                    std::string etag;
                    std::string last_mod;
                    if (auto eit = resp.headers.find("etag"); eit != resp.headers.end()) etag = eit->second;
                    if (auto lit = resp.headers.find("last-modified"); lit != resp.headers.end()) last_mod = lit->second;
                    if (!etag.empty() || !last_mod.empty()) {
                        write_http_cache_files(std::filesystem::path(cache_dir), cache_key, etag, last_mod, resp.body);
                    } else if (has_cache) {
                        remove_http_cache_entry(std::filesystem::path(cache_dir), cache_key);
                    }
                } else if (has_cache && (resp.status_code == 404 || resp.status_code == 410)) {
                    remove_http_cache_entry(std::filesystem::path(cache_dir), cache_key);
                }
            }
            return resp;
        }

        if (follow_redirect) {
            current_url = next_redirect_url;
            continue;
        }
        return resp;
    }

    resp.error = "Too many redirects (>5)";
    return resp;
#endif
}

}
