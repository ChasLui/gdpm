#pragma once
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <zlib.h>
#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>
#else
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace gdpm {

struct ZipEntry {
    std::string name;
    uint16_t method = 0;
    uint32_t crc32 = 0;
    uint32_t comp_size = 0;
    uint32_t uncomp_size = 0;
    uint32_t ext_attr = 0;
    uint32_t local_header_offset = 0;
    bool is_dir = false;
    std::vector<uint8_t> data;
};

struct ZipSecurityLimits {
    size_t max_entries = 20000;
    uint64_t max_single_file_bytes = 256ULL * 1024 * 1024;
    uint64_t max_total_uncompressed_bytes = 1024ULL * 1024 * 1024;
    uint64_t max_compression_ratio = 100;
};

inline std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

inline bool is_windows_reserved_name(const std::string& segment) {
    std::string base = segment;
    while (!base.empty() && (base.back() == ' ' || base.back() == '.')) base.pop_back();
    auto dot = base.find('.');
    if (dot != std::string::npos) base = base.substr(0, dot);
    while (!base.empty() && base.back() == ' ') base.pop_back();
    base = to_lower_ascii(base);
    static const std::set<std::string> reserved = {
        "con","prn","aux","nul",
        "com1","com2","com3","com4","com5","com6","com7","com8","com9",
        "lpt1","lpt2","lpt3","lpt4","lpt5","lpt6","lpt7","lpt8","lpt9"
    };
    return reserved.count(base) > 0;
}

inline bool validate_safe_rel_path(const std::string& raw, std::string& err_out, bool allow_trailing_slash = true) {
    if (raw.empty()) { err_out = "Empty path"; return false; }
    if (raw.find('\0') != std::string::npos) { err_out = "NUL byte in path"; return false; }
    if (raw[0] == '/' || raw[0] == '\\') { err_out = "Absolute path forbidden: " + raw; return false; }
    if (raw.find('\\') != std::string::npos) { err_out = "Backslash forbidden in ZIP path: " + raw; return false; }
    if (!allow_trailing_slash && raw.back() == '/') {
        err_out = "Trailing slash forbidden in path: " + raw; return false;
    }
    for (unsigned char uch : raw) {
        if (uch < 0x20 || uch == ':' || uch == '<' || uch == '>' || uch == '"' || uch == '|' || uch == '?' || uch == '*') {
            err_out = "Forbidden character in path: " + raw;
            return false;
        }
    }
    size_t pos = 0;
    while (pos <= raw.size()) {
        auto slash = raw.find('/', pos);
        std::string seg = (slash == std::string::npos) ? raw.substr(pos) : raw.substr(pos, slash - pos);
        if (seg == "..") { err_out = "Path traversal '..' forbidden: " + raw; return false; }
        if (seg == ".") { err_out = "Dot path segment '.' forbidden: " + raw; return false; }
        if (seg.empty() && slash != std::string::npos) { err_out = "Duplicate slash '//' forbidden: " + raw; return false; }
        if (!seg.empty()) {
            if (seg.back() == '.' || seg.back() == ' ') {
                err_out = "Trailing dot or space forbidden in path segment: " + seg;
                return false;
            }
            if (is_windows_reserved_name(seg)) {
                err_out = "Windows reserved device name forbidden: " + seg;
                return false;
            }
        }
        if (slash == std::string::npos) break;
        pos = slash + 1;
    }
    return true;
}

inline uint16_t rd16(const uint8_t* p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
inline uint32_t rd32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
inline void wr16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(uint8_t(v & 0xFF)); b.push_back(uint8_t((v >> 8) & 0xFF));
}
inline void wr32(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(uint8_t(v & 0xFF)); b.push_back(uint8_t((v >> 8) & 0xFF));
    b.push_back(uint8_t((v >> 16) & 0xFF)); b.push_back(uint8_t((v >> 24) & 0xFF));
}

inline bool glob_match(const std::string& pattern, const std::string& text) {
    size_t p = 0, t = 0, star = std::string::npos, match = 0;
    while (t < text.size()) {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t])) {
            ++p; ++t;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++; match = t;
        } else if (star != std::string::npos) {
            p = star + 1; t = ++match;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') ++p;
    return p == pattern.size();
}

inline bool read_and_audit_zip(
    const std::string& zip_path,
    std::vector<ZipEntry>& out_entries,
    std::string& err_out,
    const ZipSecurityLimits& limits = {}
) {
    std::ifstream f(zip_path, std::ios::binary | std::ios::ate);
    if (!f) { err_out = "Cannot open ZIP file: " + zip_path; return false; }
    std::streamsize fsize = f.tellg();
    if (fsize < 22) { err_out = "Truncated or invalid ZIP archive"; return false; }
    f.seekg(0, std::ios::beg);
    std::vector<uint8_t> buf(static_cast<size_t>(fsize));
    if (!f.read(reinterpret_cast<char*>(buf.data()), fsize)) { err_out = "Failed reading ZIP"; return false; }

    size_t eocd = std::string::npos;
    size_t min_off = buf.size() > 65557 ? buf.size() - 65557 : 0;
    size_t valid_eocd_count = 0;
    for (size_t i = buf.size() - 22; ; --i) {
        if (rd32(buf.data() + i) == 0x06054b50) {
            uint16_t eocd_comment_len = rd16(buf.data() + i + 20);
            uint16_t disk_num = rd16(buf.data() + i + 4);
            uint16_t cd_disk = rd16(buf.data() + i + 6);
            if (static_cast<uint64_t>(i) + 22ULL + static_cast<uint64_t>(eocd_comment_len) == static_cast<uint64_t>(buf.size()) &&
                disk_num == 0 && cd_disk == 0) {
                ++valid_eocd_count;
                if (eocd == std::string::npos) eocd = i;
            }
        }
        if (i == min_off) break;
    }
    if (eocd == std::string::npos) { err_out = "ZIP EOCD signature not found"; return false; }
    if (valid_eocd_count > 1) {
        err_out = "Security violation: ambiguous multiple ZIP EOCD signatures";
        return false;
    }
    if (eocd >= 20 && rd32(buf.data() + eocd - 20) == 0x07064b50) {
        err_out = "ZIP64 archives are not supported";
        return false;
    }

    uint16_t entries_on_disk = rd16(buf.data() + eocd + 8);
    uint16_t total_entries = rd16(buf.data() + eocd + 10);
    uint32_t cd_size = rd32(buf.data() + eocd + 12);
    uint32_t cd_offset = rd32(buf.data() + eocd + 16);
    if (total_entries == 0xFFFFU || entries_on_disk == 0xFFFFU ||
        cd_size == 0xFFFFFFFFU || cd_offset == 0xFFFFFFFFU) {
        err_out = "ZIP64 archives are not supported";
        return false;
    }
    if (entries_on_disk != total_entries) {
        err_out = "Corrupt ZIP EOCD: entry count mismatch";
        return false;
    }
    if (total_entries > limits.max_entries) {
        err_out = "ZIP Bomb: entry count exceeds limit"; return false;
    }
    uint64_t buf_size = static_cast<uint64_t>(buf.size());
    uint64_t cd_end = uint64_t(cd_offset) + uint64_t(cd_size);
    if (cd_end > buf_size || cd_end > uint64_t(eocd)) {
        err_out = "ZIP central directory out of bounds"; return false;
    }

    uint64_t pos = uint64_t(cd_offset);
    uint64_t total_uncomp = 0;
    uint64_t total_deflated_uncomp = 0;
    uint64_t total_deflated_comp = 0;
    std::set<std::string> seen_exact;
    std::set<std::string> seen_lower;
    std::map<std::string, std::string> lower_dir_to_exact;
    std::set<std::string> seen_dir_lower;
    std::vector<std::pair<uint64_t, uint64_t>> used_ranges;

    auto register_parent_dirs = [&](const std::string& path, bool include_leaf_as_dir) -> bool {
        size_t start = 0;
        while (start < path.size()) {
            size_t slash = path.find('/', start);
            if (slash == std::string::npos) {
                if (!include_leaf_as_dir) break;
                slash = path.size();
            }
            if (slash == 0) break;
            std::string dir_exact = path.substr(0, slash);
            std::string dir_low = to_lower_ascii(dir_exact);
            auto it = lower_dir_to_exact.find(dir_low);
            if (it != lower_dir_to_exact.end() && it->second != dir_exact) {
                err_out = "Security violation: case-insensitive directory collision in ZIP: " + path;
                return false;
            }
            if (seen_lower.count(dir_low)) {
                err_out = "Security violation: file/directory path collision in ZIP: " + path;
                return false;
            }
            lower_dir_to_exact[dir_low] = dir_exact;
            seen_dir_lower.insert(dir_low);
            if (slash >= path.size()) break;
            start = slash + 1;
        }
        return true;
    };

    for (uint16_t i = 0; i < total_entries; ++i) {
        if (pos + 46ULL > cd_end || rd32(buf.data() + static_cast<size_t>(pos)) != 0x02014b50) {
            err_out = "Corrupt ZIP central directory header"; return false;
        }
        size_t spos = static_cast<size_t>(pos);
        ZipEntry e;
        uint16_t cd_flags = rd16(buf.data() + spos + 8);
        e.method = rd16(buf.data() + spos + 10);
        e.crc32 = rd32(buf.data() + spos + 16);
        e.comp_size = rd32(buf.data() + spos + 20);
        e.uncomp_size = rd32(buf.data() + spos + 24);
        uint16_t name_len = rd16(buf.data() + spos + 28);
        uint16_t extra_len = rd16(buf.data() + spos + 30);
        uint16_t comment_len = rd16(buf.data() + spos + 32);
        e.ext_attr = rd32(buf.data() + spos + 38);
        e.local_header_offset = rd32(buf.data() + spos + 42);
        uint64_t meta_end = pos + 46ULL + uint64_t(name_len) + uint64_t(extra_len) + uint64_t(comment_len);
        if (meta_end > cd_end) {
            err_out = "ZIP entry metadata out of bounds"; return false;
        }
        if (e.comp_size == 0xFFFFFFFFU || e.uncomp_size == 0xFFFFFFFFU || e.local_header_offset == 0xFFFFFFFFU) {
            err_out = "ZIP64 archives are not supported";
            return false;
        }
        if ((cd_flags & 0x0001U) != 0) {
            err_out = "Security violation: encrypted ZIP entries are forbidden";
            return false;
        }
        e.name.assign(reinterpret_cast<const char*>(buf.data() + spos + 46), name_len);
        pos = meta_end;

        uint32_t unix_mode = (e.ext_attr >> 16) & 0170000;
        if (unix_mode == 0120000) {
            err_out = "Security violation: symlink entry forbidden in ZIP: " + e.name;
            return false;
        }
        if (unix_mode != 0 && unix_mode != 0100000 && unix_mode != 0040000) {
            err_out = "Security violation: special file entry forbidden in ZIP: " + e.name;
            return false;
        }
        if ((e.ext_attr & 0x0400U) != 0) {
            err_out = "Security violation: Windows reparse point forbidden in ZIP: " + e.name;
            return false;
        }

        std::string path_err;
        if (!validate_safe_rel_path(e.name, path_err, true)) {
            err_out = "Security violation: " + path_err;
            return false;
        }

        e.is_dir = (!e.name.empty() && e.name.back() == '/');
        if (e.is_dir) {
            if (e.comp_size > 0 || e.uncomp_size > 0) {
                err_out = "Security violation: directory entry carries payload: " + e.name;
                return false;
            }
            if (!register_parent_dirs(e.name.substr(0, e.name.size() - 1), true)) return false;
            continue;
        }
        if (!register_parent_dirs(e.name, false)) return false;

        if (!seen_exact.insert(e.name).second) {
            err_out = "Security violation: duplicate ZIP entry (shadowing): " + e.name;
            return false;
        }
        std::string low = to_lower_ascii(e.name);
        if (seen_dir_lower.count(low)) {
            err_out = "Security violation: file/directory path collision in ZIP: " + e.name;
            return false;
        }
        if (!seen_lower.insert(low).second) {
            err_out = "Security violation: case-insensitive path collision in ZIP: " + e.name;
            return false;
        }

        if (e.uncomp_size > limits.max_single_file_bytes) {
            err_out = "ZIP Bomb: single file exceeds size limit: " + e.name;
            return false;
        }
        if (e.method == 8 && e.uncomp_size >= 65536U &&
            (e.comp_size == 0 || uint64_t(e.uncomp_size) / uint64_t(e.comp_size) > limits.max_compression_ratio)) {
            err_out = "ZIP Bomb: decompression ratio exceeds limit: " + e.name;
            return false;
        }
        total_uncomp += e.uncomp_size;
        if (total_uncomp > limits.max_total_uncompressed_bytes) {
            err_out = "ZIP Bomb: total uncompressed size exceeds limit";
            return false;
        }
        if (e.method == 8) {
            total_deflated_uncomp += e.uncomp_size;
            total_deflated_comp += e.comp_size;
            if (total_deflated_uncomp >= 65536ULL &&
                (total_deflated_comp == 0 || total_deflated_uncomp / total_deflated_comp > limits.max_compression_ratio)) {
                err_out = "ZIP Bomb: aggregate decompression ratio exceeds limit";
                return false;
            }
        }

        uint64_t lh = uint64_t(e.local_header_offset);
        if (lh + 30ULL > uint64_t(cd_offset) || rd32(buf.data() + static_cast<size_t>(lh)) != 0x04034b50) {
            err_out = "Corrupt ZIP local file header"; return false;
        }
        size_t slh = static_cast<size_t>(lh);
        uint16_t lh_flags = rd16(buf.data() + slh + 6);
        uint16_t lh_method = rd16(buf.data() + slh + 8);
        uint32_t lh_crc = rd32(buf.data() + slh + 14);
        uint32_t lh_comp = rd32(buf.data() + slh + 18);
        uint32_t lh_uncomp = rd32(buf.data() + slh + 22);
        uint16_t lh_name_len = rd16(buf.data() + slh + 26);
        uint16_t lh_extra_len = rd16(buf.data() + slh + 28);
        if ((lh_flags & 0x0001U) != 0) {
            err_out = "Security violation: encrypted ZIP local entry forbidden: " + e.name;
            return false;
        }
        if (lh_method != e.method) {
            err_out = "Security violation: ZIP local/central method mismatch: " + e.name;
            return false;
        }
        if ((lh_flags & 0x0008U) == 0) {
            if (lh_crc != e.crc32 || lh_comp != e.comp_size || lh_uncomp != e.uncomp_size) {
                err_out = "Security violation: ZIP local/central header mismatch: " + e.name;
                return false;
            }
        }
        uint64_t data_off = lh + 30ULL + uint64_t(lh_name_len) + uint64_t(lh_extra_len);
        uint64_t data_end = data_off + uint64_t(e.comp_size);
        if (data_end > uint64_t(cd_offset)) {
            err_out = "ZIP compressed payload out of bounds"; return false;
        }
        std::string lh_name(reinterpret_cast<const char*>(buf.data() + slh + 30), lh_name_len);
        if (lh_name != e.name) {
            err_out = "Security violation: ZIP local/central filename mismatch: " + e.name;
            return false;
        }
        used_ranges.push_back({lh, data_end});

        size_t sdata_off = static_cast<size_t>(data_off);
        if (e.method == 0) {
            if (e.comp_size != e.uncomp_size) {
                err_out = "ZIP STORE entry size mismatch: " + e.name; return false;
            }
            e.data.assign(buf.begin() + static_cast<std::ptrdiff_t>(sdata_off),
                          buf.begin() + static_cast<std::ptrdiff_t>(sdata_off + e.comp_size));
        } else if (e.method == 8) {
            z_stream zs{};
            zs.next_in = buf.data() + sdata_off;
            zs.avail_in = e.comp_size;
            if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
                err_out = "zlib inflateInit2 failed"; return false;
            }
            std::vector<uint8_t> chunk(65536);
            int ret = Z_OK;
            uint64_t max_allowed = std::min<uint64_t>(e.uncomp_size, limits.max_single_file_bytes);
            e.data.clear();
            while (true) {
                zs.next_out = chunk.data();
                zs.avail_out = static_cast<uInt>(chunk.size());
                ret = inflate(&zs, Z_NO_FLUSH);
                size_t produced = chunk.size() - zs.avail_out;
                if (static_cast<uint64_t>(e.data.size()) + static_cast<uint64_t>(produced) > max_allowed) {
                    inflateEnd(&zs);
                    err_out = "ZIP inflate exceeded declared or maximum size (possible Zip Bomb): " + e.name;
                    return false;
                }
                if (produced > 0) {
                    e.data.insert(e.data.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(produced));
                }
                if (ret == Z_STREAM_END) break;
                if (ret != Z_OK) {
                    inflateEnd(&zs);
                    err_out = "ZIP inflate failed or corrupt stream: " + e.name;
                    return false;
                }
            }
            inflateEnd(&zs);
            if (zs.avail_in != 0) {
                err_out = "Security violation: trailing unconsumed bytes in deflate stream: " + e.name;
                return false;
            }
            if (static_cast<uint64_t>(e.data.size()) != uint64_t(e.uncomp_size)) {
                err_out = "ZIP inflate size mismatch (possible Zip Bomb): " + e.name;
                return false;
            }
        } else {
            err_out = "Unsupported ZIP compression method: " + std::to_string(e.method);
            return false;
        }
        uint32_t actual_crc = static_cast<uint32_t>(::crc32(0L, e.data.data(), static_cast<uInt>(e.data.size())));
        if (actual_crc != e.crc32) {
            err_out = "ZIP CRC-32 mismatch (corrupt or tampered entry): " + e.name;
            return false;
        }
        out_entries.push_back(std::move(e));
    }
    if (pos != cd_end) {
        err_out = "Corrupt ZIP central directory: trailing bytes inside CD";
        return false;
    }
    std::sort(used_ranges.begin(), used_ranges.end());
    for (size_t i = 1; i < used_ranges.size(); ++i) {
        if (used_ranges[i].first < used_ranges[i - 1].second) {
            err_out = "Security violation: overlapping ZIP entry payloads";
            return false;
        }
    }
    return true;
}

inline bool write_zip_from_memory(
    const std::string& zip_path,
    const std::map<std::string, std::vector<uint8_t>>& files,
    std::string& err_out
) {
    if (files.size() > std::numeric_limits<uint16_t>::max()) {
        err_out = "ZIP entry count exceeds uint16_t format limit";
        return false;
    }
    std::vector<uint8_t> out;
    std::vector<uint8_t> cd;
    uint16_t count = 0;
    constexpr uint64_t kMaxU32 = std::numeric_limits<uint32_t>::max();
    for (const auto& [name, content] : files) {
        std::string path_err;
        if (!validate_safe_rel_path(name, path_err, false)) {
            err_out = "Unsafe ZIP entry name: " + path_err;
            return false;
        }
        if (name.size() > std::numeric_limits<uint16_t>::max()) {
            err_out = "ZIP filename exceeds uint16_t length limit: " + name;
            return false;
        }
        if (static_cast<uint64_t>(content.size()) > kMaxU32 ||
            static_cast<uint64_t>(out.size()) > kMaxU32) {
            err_out = "ZIP entry or archive exceeds uint32_t offset/size limit";
            return false;
        }
        uint32_t lh_offset = static_cast<uint32_t>(out.size());
        uint32_t crc = static_cast<uint32_t>(::crc32(0L, content.data(), static_cast<uInt>(content.size())));
        wr32(out, 0x04034b50);
        wr16(out, 20); wr16(out, 0); wr16(out, 0); wr16(out, 0); wr16(out, 0);
        wr32(out, crc);
        wr32(out, static_cast<uint32_t>(content.size()));
        wr32(out, static_cast<uint32_t>(content.size()));
        wr16(out, static_cast<uint16_t>(name.size()));
        wr16(out, 0);
        out.insert(out.end(), name.begin(), name.end());
        out.insert(out.end(), content.begin(), content.end());

        wr32(cd, 0x02014b50);
        wr16(cd, 20); wr16(cd, 20); wr16(cd, 0); wr16(cd, 0); wr16(cd, 0); wr16(cd, 0);
        wr32(cd, crc);
        wr32(cd, static_cast<uint32_t>(content.size()));
        wr32(cd, static_cast<uint32_t>(content.size()));
        wr16(cd, static_cast<uint16_t>(name.size()));
        wr16(cd, 0); wr16(cd, 0); wr16(cd, 0); wr16(cd, 0);
        wr32(cd, 0100644U << 16);
        wr32(cd, lh_offset);
        cd.insert(cd.end(), name.begin(), name.end());
        ++count;
    }
    if (static_cast<uint64_t>(out.size()) > kMaxU32 || static_cast<uint64_t>(cd.size()) > kMaxU32) {
        err_out = "ZIP central directory exceeds uint32_t limit";
        return false;
    }
    uint32_t cd_offset = static_cast<uint32_t>(out.size());
    out.insert(out.end(), cd.begin(), cd.end());
    wr32(out, 0x06054b50);
    wr16(out, 0); wr16(out, 0);
    wr16(out, count); wr16(out, count);
    wr32(out, static_cast<uint32_t>(cd.size()));
    wr32(out, cd_offset);
    wr16(out, 0);

    static std::atomic<uint64_t> zip_tmp_seq{0};
    unsigned long pid =
#if !defined(_WIN32)
        static_cast<unsigned long>(::getpid());
#else
        static_cast<unsigned long>(::GetCurrentProcessId());
#endif
    std::filesystem::path target_path(zip_path);
    std::error_code ec;
    if (!target_path.parent_path().empty()) {
        std::filesystem::create_directories(target_path.parent_path(), ec);
    }
    std::filesystem::path tmp_path = target_path;
    tmp_path += ".tmp." + std::to_string(pid) + "." + std::to_string(zip_tmp_seq.fetch_add(1, std::memory_order_relaxed));
#if !defined(_WIN32)
    int fd = ::open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0) {
        err_out = "Cannot create exclusive temp ZIP: " + tmp_path.string();
        return false;
    }
    size_t written = 0;
    while (written < out.size()) {
        ssize_t n = ::write(fd, out.data() + written, out.size() - written);
        if (n < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            std::filesystem::remove(tmp_path, ec);
            err_out = "Failed writing temp ZIP: " + tmp_path.string();
            return false;
        }
        written += static_cast<size_t>(n);
    }
    if (::fsync(fd) != 0 || ::close(fd) != 0) {
        std::filesystem::remove(tmp_path, ec);
        err_out = "Failed syncing/closing temp ZIP: " + tmp_path.string();
        return false;
    }
#else
    {
        std::ofstream f(tmp_path, std::ios::binary | std::ios::trunc);
        if (!f) { err_out = "Cannot write temp ZIP: " + tmp_path.string(); return false; }
        f.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
        f.flush();
        if (!f) {
            std::error_code rm_ec;
            std::filesystem::remove(tmp_path, rm_ec);
            err_out = "Failed writing temp ZIP: " + tmp_path.string();
            return false;
        }
        f.close();
        if (f.fail()) {
            std::error_code rm_ec;
            std::filesystem::remove(tmp_path, rm_ec);
            err_out = "Failed closing temp ZIP: " + tmp_path.string();
            return false;
        }
    }
#endif
    std::filesystem::rename(tmp_path, target_path, ec);
    if (ec) {
        std::error_code rm_ec;
        std::filesystem::remove(tmp_path, rm_ec);
        err_out = "Atomic ZIP rename failed: " + zip_path;
        return false;
    }
    return true;
}

}
