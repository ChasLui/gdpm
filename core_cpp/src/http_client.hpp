#pragma once
#include "sha256.hpp"
#include <curl/curl.h>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace gdpm {

struct HttpResponse {
    long status_code = 0;
    std::string body;
    std::map<std::string, std::string> headers;
    std::string error;
    std::string file_sha256;
    uint64_t bytes_written = 0;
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
        std::string k = line.substr(0, colon);
        for (char& c : k) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        std::string val = line.substr(colon + 1);
        while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) val.erase(val.begin());
        while (!val.empty() && (val.back() == '\r' || val.back() == '\n' || val.back() == ' ')) val.pop_back();
        (*hdrs)[k] = val;
    }
    return n;
}

// Performs HTTP(S) GET with manual redirects (max 5) stripping Authorization/Cookie on cross-host jumps (SEC-05)
inline HttpResponse http_get(
    const std::string& initial_url,
    const std::map<std::string, std::string>& initial_headers,
    const std::string& download_file_path = "",
    const std::map<std::string, std::string>& mirrors = {},
    long timeout_sec = 30,
    const std::string& ca_bundle = ""
) {
    HttpResponse resp;
    bool mirror_crossed = false;
    std::string current_url = rewrite_mirror_url(initial_url, mirrors, mirror_crossed);
    auto headers = initial_headers;
    if (mirror_crossed) {
        headers.erase("Authorization");
        headers.erase("authorization");
        headers.erase("Cookie");
        headers.erase("cookie");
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

    for (int hop = 0; hop < 6; ++hop) {
        CURL* curl = curl_easy_init();
        if (!curl) { resp.error = "curl_easy_init failed"; return resp; }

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
            sctx.max_bytes = 512ULL * 1024 * 1024; // 512 MiB archive cap
        } else {
            sctx.body = &resp.body;
            sctx.max_bytes = 32ULL * 1024 * 1024;  // 32 MiB JSON metadata cap
        }

        struct curl_slist* hlist = nullptr;
        for (const auto& [k, v] : headers) {
            hlist = curl_slist_append(hlist, (k + ": " + v).c_str());
        }

        curl_easy_setopt(curl, CURLOPT_URL, current_url.c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hlist);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L); // SEC-05: manual redirect guard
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
            if (!next_url.empty() && next_url.rfind("//", 0) == 0) {
                auto sc = current_url.find("://");
                if (sc != std::string::npos) next_url = current_url.substr(0, sc + 1) + next_url;
            } else if (!next_url.empty() && next_url.front() == '/') {
                auto sc = current_url.find("://");
                if (sc != std::string::npos) {
                    auto host_end = current_url.find('/', sc + 3);
                    std::string origin = (host_end == std::string::npos) ? current_url : current_url.substr(0, host_end);
                    next_url = origin + next_url;
                }
            }
            // Block non-HTTP(S) redirect targets (e.g., file://, gopher://) and HTTPS -> HTTP downgrade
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
                headers.erase("Authorization");
                headers.erase("authorization");
                headers.erase("Cookie");
                headers.erase("cookie");
            }
            current_url = next_url;
            continue;
        }

        resp.bytes_written = sctx.total;
        if (!download_file_path.empty()) {
            resp.file_sha256 = hasher.hex();
        }
        return resp;
    }

    resp.error = "Too many redirects (>5)";
    return resp;
}

} // namespace gdpm
