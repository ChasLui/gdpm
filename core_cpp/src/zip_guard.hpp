#pragma once
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <algorithm>
#include <zlib.h>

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
    bool is_symlink = false;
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
    auto dot = base.find('.');
    if (dot != std::string::npos) base = base.substr(0, dot);
    base = to_lower_ascii(base);
    static const std::set<std::string> reserved = {
        "con","prn","aux","nul",
        "com1","com2","com3","com4","com5","com6","com7","com8","com9",
        "lpt1","lpt2","lpt3","lpt4","lpt5","lpt6","lpt7","lpt8","lpt9"
    };
    return reserved.count(base) > 0;
}

inline bool validate_safe_rel_path(const std::string& raw, std::string& err_out) {
    if (raw.empty()) { err_out = "Empty path"; return false; }
    if (raw.find('\0') != std::string::npos) { err_out = "NUL byte in path"; return false; }
    if (raw[0] == '/' || raw[0] == '\\') { err_out = "Absolute path forbidden: " + raw; return false; }
    if (raw.size() >= 2 && std::isalpha(static_cast<unsigned char>(raw[0])) && raw[1] == ':') {
        err_out = "Drive letter path forbidden: " + raw; return false;
    }
    if (raw.find('\\') != std::string::npos) { err_out = "Backslash forbidden in ZIP path: " + raw; return false; }
    size_t pos = 0;
    while (pos <= raw.size()) {
        auto slash = raw.find('/', pos);
        std::string seg = (slash == std::string::npos) ? raw.substr(pos) : raw.substr(pos, slash - pos);
        if (seg == "..") { err_out = "Path traversal '..' forbidden: " + raw; return false; }
        if (seg == ".") { err_out = "Dot path segment '.' forbidden: " + raw; return false; }
        if (seg.empty() && slash != std::string::npos) { err_out = "Duplicate slash '//' forbidden: " + raw; return false; }
        if (!seg.empty() && is_windows_reserved_name(seg)) {
            err_out = "Windows reserved device name forbidden: " + seg; return false;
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

    // Find End of Central Directory (EOCD)
    size_t eocd = std::string::npos;
    size_t min_off = buf.size() > 65557 ? buf.size() - 65557 : 0;
    for (size_t i = buf.size() - 22; ; --i) {
        if (rd32(buf.data() + i) == 0x06054b50) { eocd = i; break; }
        if (i == min_off) break;
    }
    if (eocd == std::string::npos) { err_out = "ZIP EOCD signature not found"; return false; }

    uint16_t total_entries = rd16(buf.data() + eocd + 10);
    uint32_t cd_size = rd32(buf.data() + eocd + 12);
    uint32_t cd_offset = rd32(buf.data() + eocd + 16);
    if (total_entries > limits.max_entries) {
        err_out = "ZIP Bomb: entry count exceeds limit"; return false;
    }
    if (uint64_t(cd_offset) + uint64_t(cd_size) > buf.size()) {
        err_out = "ZIP central directory out of bounds"; return false;
    }

    size_t pos = cd_offset;
    uint64_t total_uncomp = 0;
    std::set<std::string> seen_exact;
    std::set<std::string> seen_lower;

    for (uint16_t i = 0; i < total_entries; ++i) {
        if (pos + 46 > buf.size() || rd32(buf.data() + pos) != 0x02014b50) {
            err_out = "Corrupt ZIP central directory header"; return false;
        }
        ZipEntry e;
        e.method = rd16(buf.data() + pos + 10);
        e.crc32 = rd32(buf.data() + pos + 16);
        e.comp_size = rd32(buf.data() + pos + 20);
        e.uncomp_size = rd32(buf.data() + pos + 24);
        uint16_t name_len = rd16(buf.data() + pos + 28);
        uint16_t extra_len = rd16(buf.data() + pos + 30);
        uint16_t comment_len = rd16(buf.data() + pos + 32);
        e.ext_attr = rd32(buf.data() + pos + 38);
        e.local_header_offset = rd32(buf.data() + pos + 42);
        if (pos + 46 + name_len + extra_len + comment_len > buf.size()) {
            err_out = "ZIP entry metadata out of bounds"; return false;
        }
        e.name.assign(reinterpret_cast<const char*>(buf.data() + pos + 46), name_len);
        pos += 46 + name_len + extra_len + comment_len;

        // 1. Reject POSIX symlink-in-ZIP (S_IFLNK = 0120000)
        uint32_t unix_mode = (e.ext_attr >> 16) & 0170000;
        if (unix_mode == 0120000) {
            err_out = "Security violation: symlink entry forbidden in ZIP: " + e.name;
            return false;
        }

        // 2. Path traversal / reserved name guard
        std::string path_err;
        if (!validate_safe_rel_path(e.name, path_err)) {
            err_out = "Security violation: " + path_err;
            return false;
        }

        e.is_dir = (!e.name.empty() && e.name.back() == '/');
        if (e.is_dir) continue;

        // 3. Duplicate entry & case-collision guard
        if (!seen_exact.insert(e.name).second) {
            err_out = "Security violation: duplicate ZIP entry (shadowing): " + e.name;
            return false;
        }
        std::string low = to_lower_ascii(e.name);
        if (!seen_lower.insert(low).second) {
            err_out = "Security violation: case-insensitive path collision in ZIP: " + e.name;
            return false;
        }

        // 4. Zip Bomb size & decompression ratio guards
        if (e.uncomp_size > limits.max_single_file_bytes) {
            err_out = "ZIP Bomb: single file exceeds size limit: " + e.name;
            return false;
        }
        if (e.method == 8 && e.uncomp_size > 1024 * 1024 && (e.comp_size == 0 || uint64_t(e.uncomp_size) / uint64_t(e.comp_size) > limits.max_compression_ratio)) {
            err_out = "ZIP Bomb: decompression ratio exceeds limit: " + e.name;
            return false;
        }
        total_uncomp += e.uncomp_size;
        if (total_uncomp > limits.max_total_uncompressed_bytes) {
            err_out = "ZIP Bomb: total uncompressed size exceeds limit";
            return false;
        }

        // 5. Decompress from Local File Header (verify LFH filename == CD filename against parser differentials)
        size_t lh = e.local_header_offset;
        if (lh + 30 > buf.size() || rd32(buf.data() + lh) != 0x04034b50) {
            err_out = "Corrupt ZIP local file header"; return false;
        }
        uint16_t lh_name_len = rd16(buf.data() + lh + 26);
        uint16_t lh_extra_len = rd16(buf.data() + lh + 28);
        size_t data_off = lh + 30 + lh_name_len + lh_extra_len;
        if (data_off + e.comp_size > buf.size()) {
            err_out = "ZIP compressed payload out of bounds"; return false;
        }
        std::string lh_name(reinterpret_cast<const char*>(buf.data() + lh + 30), lh_name_len);
        if (lh_name != e.name) {
            err_out = "Security violation: ZIP local/central filename mismatch: " + e.name;
            return false;
        }

        if (e.method == 0) {
            if (e.comp_size != e.uncomp_size) {
                err_out = "ZIP STORE entry size mismatch: " + e.name; return false;
            }
            e.data.assign(buf.begin() + data_off, buf.begin() + data_off + e.comp_size);
        } else if (e.method == 8) {
            e.data.resize(e.uncomp_size);
            z_stream zs{};
            zs.next_in = buf.data() + data_off;
            zs.avail_in = e.comp_size;
            zs.next_out = e.data.data();
            zs.avail_out = e.uncomp_size;
            if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
                err_out = "zlib inflateInit2 failed"; return false;
            }
            int ret = inflate(&zs, Z_FINISH);
            inflateEnd(&zs);
            if (ret != Z_STREAM_END || zs.total_out != e.uncomp_size) {
                err_out = "ZIP inflate failed or size mismatch (possible Zip Bomb): " + e.name;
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
    return true;
}

inline bool write_zip_from_memory(
    const std::string& zip_path,
    const std::map<std::string, std::vector<uint8_t>>& files,
    std::string& err_out
) {
    std::vector<uint8_t> out;
    std::vector<uint8_t> cd;
    uint16_t count = 0;
    for (const auto& [name, content] : files) {
        uint32_t lh_offset = static_cast<uint32_t>(out.size());
        uint32_t crc = static_cast<uint32_t>(::crc32(0L, content.data(), static_cast<uInt>(content.size())));
        // Local File Header (STORE method=0 for deterministic reproducible archives)
        wr32(out, 0x04034b50);
        wr16(out, 20); wr16(out, 0); wr16(out, 0); wr16(out, 0); wr16(out, 0);
        wr32(out, crc);
        wr32(out, static_cast<uint32_t>(content.size()));
        wr32(out, static_cast<uint32_t>(content.size()));
        wr16(out, static_cast<uint16_t>(name.size()));
        wr16(out, 0);
        out.insert(out.end(), name.begin(), name.end());
        out.insert(out.end(), content.begin(), content.end());

        // Central Directory Header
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
    uint32_t cd_offset = static_cast<uint32_t>(out.size());
    out.insert(out.end(), cd.begin(), cd.end());
    // EOCD
    wr32(out, 0x06054b50);
    wr16(out, 0); wr16(out, 0);
    wr16(out, count); wr16(out, count);
    wr32(out, static_cast<uint32_t>(cd.size()));
    wr32(out, cd_offset);
    wr16(out, 0);

    std::ofstream f(zip_path, std::ios::binary);
    if (!f) { err_out = "Cannot write ZIP: " + zip_path; return false; }
    f.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    return bool(f);
}

} // namespace gdpm
