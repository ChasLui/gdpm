#pragma once
#include "sha256.hpp"
#include <algorithm>
#include <array>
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

inline void strip_sensitive_headers(std::map<std::string, std::string>& headers) {
    for (auto it = headers.begin(); it != headers.end(); ) {
        std::string key = http_lower_ascii(it->first);
        if (key == "authorization" || key == "proxy-authorization" || key == "cookie") {
            it = headers.erase(it);
        } else {
            ++it;
        }
    }
}

inline std::string percent_decode_url_path(const std::string& input) {
    std::string out;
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
                if (decoded != '\0') out.push_back(decoded);
                i += 2;
                continue;
            }
        }
        out.push_back(input[i]);
    }
    return out;
}

inline std::string resolve_redirect_url(const std::string& current_url, const std::string& location) {
    if (location.find("://") != std::string::npos) return location;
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
    for (const auto& [prefix, target] : mirrors) {
        if (prefix.empty() || prefix.back() != '/') continue;
        if (url.rfind(prefix, 0) == 0) {
            std::string rewritten = target + url.substr(prefix.size());
            crossed_host = (extract_host_port(url) != extract_host_port(rewritten)) ||
                           (extract_scheme_lower(url) != extract_scheme_lower(rewritten));
            return rewritten;
        }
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
    auto colon = line.find(':');
    if (colon != std::string::npos) {
        std::string key = line.substr(0, colon);
        for (char& ch : key) {
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        }
        std::string val = line.substr(colon + 1);
        while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) val.erase(val.begin());
        while (!val.empty() && (val.back() == '\r' || val.back() == '\n' || val.back() == ' ')) val.pop_back();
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
    const std::filesystem::path& meta_path,
    const std::filesystem::path& body_path,
    std::string& out_etag,
    std::string& out_last_modified,
    std::string& out_body
) {
    std::ifstream meta_stream(meta_path, std::ios::binary);
    if (!meta_stream) return false;
    std::getline(meta_stream, out_etag);
    std::getline(meta_stream, out_last_modified);
    if (!out_etag.empty() && out_etag.back() == '\r') out_etag.pop_back();
    if (!out_last_modified.empty() && out_last_modified.back() == '\r') out_last_modified.pop_back();
    std::ifstream body_stream(body_path, std::ios::binary);
    if (!body_stream) return false;
    std::ostringstream buffer;
    buffer << body_stream.rdbuf();
    out_body = buffer.str();
    return !out_etag.empty() || !out_last_modified.empty();
}

inline void ensure_curl_global_init() {
    static std::once_flag init_flag;
    std::call_once(init_flag, []() { ::curl_global_init(CURL_GLOBAL_DEFAULT); });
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
    std::string suffix = ".tmp." + std::to_string(pid) + "." + std::to_string(cache_seq.fetch_add(1, std::memory_order_relaxed));
    std::error_code ec;
    std::filesystem::create_directories(cache_root, ec);
    if (ec) return;
    std::filesystem::path meta_path = cache_root / (cache_key + ".meta");
    std::filesystem::path body_path = cache_root / (cache_key + ".body");
    std::filesystem::path meta_tmp = meta_path;
    meta_tmp += suffix;
    std::filesystem::path body_tmp = body_path;
    body_tmp += suffix;
    {
        std::ofstream body_out(body_tmp, std::ios::binary | std::ios::trunc);
        if (!body_out) return;
        body_out.write(body.data(), static_cast<std::streamsize>(body.size()));
        body_out.flush();
        if (!body_out) { std::filesystem::remove(body_tmp, ec); return; }
        body_out.close();
        if (body_out.fail()) { std::filesystem::remove(body_tmp, ec); return; }
    }
    std::filesystem::rename(body_tmp, body_path, ec);
    if (ec) {
        std::filesystem::remove(body_tmp, ec);
        return;
    }
    {
        std::ofstream meta_out(meta_tmp, std::ios::binary | std::ios::trunc);
        if (!meta_out) return;
        meta_out << etag << "\n" << last_modified << "\n";
        meta_out.flush();
        if (!meta_out) { std::filesystem::remove(meta_tmp, ec); return; }
        meta_out.close();
        if (meta_out.fail()) { std::filesystem::remove(meta_tmp, ec); return; }
    }
    std::filesystem::rename(meta_tmp, meta_path, ec);
    if (ec) {
        std::filesystem::remove(meta_tmp, ec);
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
    bool mirror_crossed = false;
    std::string current_url = rewrite_mirror_url(initial_url, mirrors, mirror_crossed);
    auto base_headers = initial_headers;
    if (mirror_crossed) {
        strip_sensitive_headers(base_headers);
    }

    if (extract_scheme_lower(current_url) == "file") {
        std::string local_path = current_url.substr(7);
        auto qpos = local_path.find_first_of("?#");
        if (qpos != std::string::npos) local_path = local_path.substr(0, qpos);
        local_path = percent_decode_url_path(local_path);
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
        uint64_t max_bytes = download_file_path.empty() ? (32ULL * 1024 * 1024) : (512ULL * 1024 * 1024);
        std::ifstream ifs(local_path, std::ios::binary);
        if (!ifs) {
            resp.status_code = 404;
            resp.error = "Local file not found: " + local_path;
            return resp;
        }
        resp.status_code = 200;
        if (!download_file_path.empty()) {
            std::ofstream ofs(download_file_path, std::ios::binary | std::ios::trunc);
            if (!ofs) {
                resp.status_code = 0;
                resp.error = "Cannot open destination file: " + download_file_path;
                return resp;
            }
            Sha256 hasher;
            std::array<uint8_t, 65536> buf{};
            while (ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size())) || ifs.gcount() > 0) {
                auto n = static_cast<size_t>(ifs.gcount());
                if (resp.bytes_written + n > max_bytes) {
                    resp.status_code = 0;
                    resp.error = "Response exceeded maximum allowed size";
                    return resp;
                }
                ofs.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(n));
                if (!ofs) {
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
                resp.status_code = 0;
                resp.error = "Local file transfer I/O error";
                return resp;
            }
            resp.file_sha256 = hasher.hex();
        } else {
            std::array<char, 65536> buf{};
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
    ensure_curl_global_init();
    int retries_allowed = std::clamp(max_retries, 0, 10);
    int base_delay = retry_base_delay_ms();

    for (int hop = 0; hop < 6; ++hop) {
        std::string current_scheme = extract_scheme_lower(current_url);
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
            cache_key = sha256_string(current_url);
            has_cache = read_http_cache_files(
                cache_root / (cache_key + ".meta"),
                cache_root / (cache_key + ".body"),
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
            Sha256 hasher;
            StreamCtx sctx;
            if (!download_file_path.empty()) {
                ofs.open(download_file_path, std::ios::binary | std::ios::trunc);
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

            struct curl_slist* hlist = nullptr;
            for (const auto& [k, v] : req_headers) {
                if (k.find_first_of("\r\n") != std::string::npos || v.find_first_of("\r\n") != std::string::npos) {
                    if (hlist) curl_slist_free_all(hlist);
                    curl_easy_cleanup(curl);
                    resp.error = "Security violation: CRLF forbidden in HTTP header";
                    return resp;
                }
                hlist = curl_slist_append(hlist, (k + ": " + v).c_str());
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
            curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_sec);
            if (!ca_bundle.empty()) curl_easy_setopt(curl, CURLOPT_CAINFO, ca_bundle.c_str());
            curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "gzip");
            curl_easy_setopt(curl, CURLOPT_USERAGENT, "gdpm/0.1.0");
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sctx);
            curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, curl_header_cb);
            curl_easy_setopt(curl, CURLOPT_HEADERDATA, &resp.headers);

            CURLcode rc = curl_easy_perform(curl);
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &resp.status_code);
            curl_slist_free_all(hlist);
            curl_easy_cleanup(curl);
            if (ofs.is_open()) ofs.close();

            if (sctx.limit_exceeded) {
                resp.error = "Response exceeded maximum allowed size";
                return resp;
            }

            if (rc != CURLE_OK) {
                resp.error = curl_easy_strerror(rc);
                if (attempt < retries_allowed && is_retryable_curl_code(rc)) {
                    int delay_ms = compute_backoff_ms(base_delay, attempt);
                    if (delay_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
                    continue;
                }
                return resp;
            }

            if (resp.status_code == 304 && has_cache) {
                resp.status_code = 200;
                resp.body = cached_body;
                resp.bytes_written = cached_body.size();
                resp.from_cache = true;
                return resp;
            }

            if (resp.status_code == 301 || resp.status_code == 302 || resp.status_code == 303 ||
                resp.status_code == 307 || resp.status_code == 308) {
                auto it = resp.headers.find("location");
                if (it == resp.headers.end() || it->second.empty()) {
                    resp.error = "Redirect without Location header";
                    return resp;
                }
                std::string next_url = resolve_redirect_url(current_url, it->second);
                std::string next_scheme = extract_scheme_lower(next_url);
                if (next_scheme != "http" && next_scheme != "https") {
                    resp.error = "Security violation: redirect to forbidden scheme";
                    return resp;
                }
                if (current_scheme == "https" && next_scheme == "http") {
                    resp.error = "Security violation: HTTPS to HTTP downgrade redirect forbidden";
                    return resp;
                }
                if (extract_host_port(next_url) != extract_host_port(current_url) || next_scheme != current_scheme) {
                    strip_sensitive_headers(base_headers);
                }
                next_redirect_url = next_url;
                follow_redirect = true;
                break;
            }

            if (is_retryable_http_status(resp.status_code) && attempt < retries_allowed) {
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
                resp.file_sha256 = hasher.hex();
            } else if (use_cache && resp.status_code == 200) {
                std::string etag;
                std::string last_mod;
                if (auto eit = resp.headers.find("etag"); eit != resp.headers.end()) etag = eit->second;
                if (auto lit = resp.headers.find("last-modified"); lit != resp.headers.end()) last_mod = lit->second;
                if (!etag.empty() || !last_mod.empty()) {
                    write_http_cache_files(std::filesystem::path(cache_dir), cache_key, etag, last_mod, resp.body);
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
