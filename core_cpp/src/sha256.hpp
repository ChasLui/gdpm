#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace gdpm {

class Sha256 {
    uint32_t state_[8];
    uint64_t bitlen_ = 0;
    uint8_t data_[64];
    size_t datalen_ = 0;

    static inline uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

    void transform() {
        static constexpr uint32_t k[64] = {
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
            0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
            0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
            0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
            0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
        };
        uint32_t m[64];
        for (int i = 0; i < 16; ++i) {
            m[i] = (uint32_t(data_[i*4]) << 24) | (uint32_t(data_[i*4+1]) << 16) |
                   (uint32_t(data_[i*4+2]) << 8) | uint32_t(data_[i*4+3]);
        }
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(m[i-15], 7) ^ rotr(m[i-15], 18) ^ (m[i-15] >> 3);
            uint32_t s1 = rotr(m[i-2], 17) ^ rotr(m[i-2], 19) ^ (m[i-2] >> 10);
            m[i] = m[i-16] + s0 + m[i-7] + s1;
        }
        uint32_t a=state_[0], b=state_[1], c=state_[2], d=state_[3];
        uint32_t e=state_[4], f=state_[5], g=state_[6], h=state_[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t temp1 = h + S1 + ch + k[i] + m[i];
            uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t temp2 = S0 + maj;
            h = g; g = f; f = e; e = d + temp1;
            d = c; c = b; b = a; a = temp1 + temp2;
        }
        state_[0]+=a; state_[1]+=b; state_[2]+=c; state_[3]+=d;
        state_[4]+=e; state_[5]+=f; state_[6]+=g; state_[7]+=h;
    }

public:
    Sha256() { reset(); }
    void reset() {
        state_[0]=0x6a09e667; state_[1]=0xbb67ae85; state_[2]=0x3c6ef372; state_[3]=0xa54ff53a;
        state_[4]=0x510e527f; state_[5]=0x9b05688c; state_[6]=0x1f83d9ab; state_[7]=0x5be0cd19;
        datalen_ = 0; bitlen_ = 0;
    }
    void update(const uint8_t* buf, size_t len) {
        for (size_t i = 0; i < len; ++i) {
            data_[datalen_++] = buf[i];
            if (datalen_ == 64) {
                transform();
                bitlen_ += 512;
                datalen_ = 0;
            }
        }
    }
    void update(const std::string& s) {
        update(reinterpret_cast<const uint8_t*>(s.data()), s.size());
    }
    std::array<uint8_t, 32> digest() {
        size_t i = datalen_;
        if (datalen_ < 56) {
            data_[i++] = 0x80;
            while (i < 56) data_[i++] = 0x00;
        } else {
            data_[i++] = 0x80;
            while (i < 64) data_[i++] = 0x00;
            transform();
            std::memset(data_, 0, 56);
        }
        bitlen_ += datalen_ * 8;
        for (int j = 0; j < 8; ++j) data_[63 - j] = static_cast<uint8_t>((bitlen_ >> (j * 8)) & 0xFF);
        transform();
        std::array<uint8_t, 32> hash{};
        for (int j = 0; j < 8; ++j) {
            hash[j*4+0] = static_cast<uint8_t>((state_[j] >> 24) & 0xFF);
            hash[j*4+1] = static_cast<uint8_t>((state_[j] >> 16) & 0xFF);
            hash[j*4+2] = static_cast<uint8_t>((state_[j] >> 8) & 0xFF);
            hash[j*4+3] = static_cast<uint8_t>(state_[j] & 0xFF);
        }
        return hash;
    }
    std::string hex() {
        static constexpr char digits[] = "0123456789abcdef";
        auto d = digest();
        std::string out;
        out.reserve(64);
        for (uint8_t b : d) {
            out.push_back(digits[b >> 4]);
            out.push_back(digits[b & 0x0F]);
        }
        return out;
    }
};

inline std::string sha256_bytes(const uint8_t* data, size_t len) {
    Sha256 h;
    h.update(data, len);
    return h.hex();
}

inline std::string sha256_string(const std::string& s) {
    return sha256_bytes(reinterpret_cast<const uint8_t*>(s.data()), s.size());
}

inline std::string sha256_file(const std::string& path, bool* ok = nullptr) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { if (ok) *ok = false; return ""; }
    Sha256 h;
    std::vector<uint8_t> buf(65536);
    while (f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size())) || f.gcount() > 0) {
        h.update(buf.data(), static_cast<size_t>(f.gcount()));
    }
    if (ok) *ok = true;
    return h.hex();
}

// Godot 4.x ResourceUID::id_to_text compatible deterministic UID synthesis
// Uses SHA-256("<pkg_id>/<rel_path>") first 8 bytes big-endian clamped to 63-bit positive int (>= 1)
// Encoded with Godot's base-34 alphabet (0-9, a-z excluding i,l,o,u -> 32? Godot uses 34 chars:
// "0123456789abcdefghjkmnpqrstuvwxy" / standard 34-char alphabet from Godot resource_uid.cpp)
inline std::string synthesize_godot_uid(const std::string& pkg_id, const std::string& rel_path) {
    Sha256 h;
    h.update(pkg_id + "/" + rel_path);
    auto d = h.digest();
    uint64_t id = 0;
    for (int i = 0; i < 8; ++i) id = (id << 8) | d[i];
    id &= 0x7FFFFFFFFFFFFFFFULL; // 63-bit positive integer
    if (id == 0) id = 1;
    // Godot 4.x resource_uid.cpp base-34 character set (uuid_characters)
    static constexpr char kGodotUidChars[] = "0123456789abcdefghjklmnpqrstuvwxyz"; // 34 chars (no 'i','o')
    constexpr uint64_t kBase = 34;
    std::string encoded;
    while (id > 0) {
        encoded.push_back(kGodotUidChars[id % kBase]);
        id /= kBase;
    }
    return "uid://" + encoded;
}

} // namespace gdpm
