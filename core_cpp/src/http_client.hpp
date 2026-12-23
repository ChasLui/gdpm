#pragma once
#include "sha256.hpp"
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>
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

inline std::string extract_host_port(const std::string& url) {
    auto scheme_end = url.find("://");
    if (scheme_end == std::string::npos) return "";
    size_t start = scheme_end + 3;
    size_t end = url.find('/', start);
    return end == std::string::npos ? url.substr(start) : url.substr(start, end - start);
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
            crossed_host = (extract_host_port(url) != extract_host_port(rewritten));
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

inline void write_http_cache_files(
    const std::filesystem::path& cache_root,
    const std::string& cache_key,
    const std::string& etag,
    const std::string& last_modified,
    const std::string& body
) {
    std::error_code ec;
    std::filesystem::create_directories(cache_root, ec);
    if (ec) return;
    std::filesystem::path meta_path = cache_root / (cache_key + ".meta");
    std::filesystem::path body_path = cache_root / (cache_key + ".body");
    std::filesystem::path meta_tmp = meta_path;
    meta_tmp += ".tmp";
    std::filesystem::path body_tmp = body_path;
    body_tmp += ".tmp";
    {
        std::ofstream body_out(body_tmp, std::ios::binary | std::ios::trunc);
        if (!body_out) return;
        body_out.write(body.data(), static_cast<std::streamsize>(body.size()));
        if (!body_out) return;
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
        if (!meta_out) return;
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
        base_headers.erase("Authorization");
        base_headers.erase("authorization");
        base_headers.erase("Cookie");
        base_headers.erase("cookie");
    }

    if (current_url.rfind("file://", 0) == 0) {
        std::string local_path = current_url.substr(7);
        auto qpos = local_path.find('?');
        if (qpos != std::string::npos) local_path = local_path.substr(0, qpos);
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
                resp.error = "Cannot open destination file: " + download_file_path;
                return resp;
            }
            Sha256 hasher;
            std::vector<uint8_t> buf(65536);
            while (ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size())) || ifs.gcount() > 0) {
                auto n = static_cast<size_t>(ifs.gcount());
                ofs.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(n));
                hasher.update(buf.data(), n);
                resp.bytes_written += n;
            }
            resp.file_sha256 = hasher.hex();
        } else {
            std::ostringstream ss;
            ss << ifs.rdbuf();
            resp.body = ss.str();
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
    int retries_allowed = std::max(0, max_retries);
    int base_delay = retry_base_delay_ms();

    for (int hop = 0; hop < 6; ++hop) {
        bool use_cache = download_file_path.empty() && !cache_dir.empty() &&
                         (current_url.rfind("http://", 0) == 0 || current_url.rfind("https://", 0) == 0);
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
                    int delay_ms = std::min(4000, base_delay << attempt);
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
                std::string next_url = it->second;
                if (next_url.rfind("//", 0) == 0) {
                    auto sc = current_url.find("://");
                    if (sc != std::string::npos) next_url = current_url.substr(0, sc + 1) + next_url;
                } else if (next_url.front() == '/') {
                    auto sc = current_url.find("://");
                    if (sc != std::string::npos) {
                        auto host_end = current_url.find('/', sc + 3);
                        std::string origin = (host_end == std::string::npos) ? current_url : current_url.substr(0, host_end);
                        next_url = origin + next_url;
                    }
                }
                bool is_http = (next_url.rfind("http://", 0) == 0);
                bool is_https = (next_url.rfind("https://", 0) == 0);
                if (!is_http && !is_https) {
                    resp.error = "Security violation: redirect to forbidden scheme";
                    return resp;
                }
                if (current_url.rfind("https://", 0) == 0 && is_http) {
                    resp.error = "Security violation: HTTPS to HTTP downgrade redirect forbidden";
                    return resp;
                }
                if (extract_host_port(next_url) != extract_host_port(current_url)) {
                    base_headers.erase("Authorization");
                    base_headers.erase("authorization");
                    base_headers.erase("Cookie");
                    base_headers.erase("cookie");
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
                    int delay_ms = std::min(4000, base_delay << attempt);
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
