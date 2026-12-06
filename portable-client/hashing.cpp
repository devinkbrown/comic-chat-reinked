// SPDX-License-Identifier: MIT
#include "hashing.h"

#include <array>
#include <cstdint>
#include <cstring>

namespace comic_hash {
namespace {

using u32 = std::uint32_t;
using u64 = std::uint64_t;

u32 rotl(u32 x, int n) { return (x << n) | (x >> (32 - n)); }
u32 rotr(u32 x, int n) { return (x >> n) | (x << (32 - n)); }
u64 rotr64(u64 x, int n) { return (x >> n) | (x << (64 - n)); }

// Pads the message as MD5 and SHA-1/2 do: 0x80, zeros, then the bit length
// (little-endian for MD5, big-endian for SHA) in the last 8 or 16 bytes.
std::string padded(std::string_view data, size_t block, size_t lengthBytes, bool bigEndian) {
    std::string m(data);
    const u64 bits = u64(data.size()) * 8;
    m.push_back(char(0x80));
    while ((m.size() + lengthBytes) % block) m.push_back('\0');
    for (size_t k = 0; k < lengthBytes - 8; ++k) m.push_back('\0');
    for (int k = 0; k < 8; ++k) {
        const int shift = bigEndian ? (7 - k) * 8 : k * 8;
        m.push_back(char((bits >> shift) & 0xff));
    }
    return m;
}

u32 be32(const unsigned char* p) { return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | u32(p[3]); }
u64 be64(const unsigned char* p) { return (u64(be32(p)) << 32) | be32(p + 4); }

void putBe32(std::string& out, u32 v) {
    for (int k = 3; k >= 0; --k) out.push_back(char((v >> (k * 8)) & 0xff));
}
void putBe64(std::string& out, u64 v) {
    for (int k = 7; k >= 0; --k) out.push_back(char((v >> (k * 8)) & 0xff));
}

} // namespace

std::string hex(std::string_view bytes) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (unsigned char c : bytes) {
        out.push_back(digits[c >> 4]);
        out.push_back(digits[c & 15]);
    }
    return out;
}

std::string md5Bytes(std::string_view data) {
    static const u32 K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static const int S[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                              5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                              4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                              6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
    const std::string m = padded(data, 64, 8, false);
    u32 h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    for (size_t block = 0; block < m.size(); block += 64) {
        u32 w[16];
        for (int k = 0; k < 16; ++k) {
            const unsigned char* p = reinterpret_cast<const unsigned char*>(m.data() + block + k * 4);
            w[k] = u32(p[0]) | (u32(p[1]) << 8) | (u32(p[2]) << 16) | (u32(p[3]) << 24);
        }
        u32 a = h[0], b = h[1], c = h[2], d = h[3];
        for (int i = 0; i < 64; ++i) {
            u32 f;
            int g;
            if (i < 16) { f = (b & c) | (~b & d); g = i; }
            else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) % 16; }
            else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) % 16; }
            else { f = c ^ (b | ~d); g = (7 * i) % 16; }
            const u32 next = d;
            d = c;
            c = b;
            b = b + rotl(a + f + K[i] + w[g], S[i]);
            a = next;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    }
    std::string out;
    for (u32 v : h)
        for (int k = 0; k < 4; ++k) out.push_back(char((v >> (k * 8)) & 0xff));
    return out;
}

std::string sha1Bytes(std::string_view data) {
    const std::string m = padded(data, 64, 8, true);
    u32 h[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
    for (size_t block = 0; block < m.size(); block += 64) {
        u32 w[80];
        for (int k = 0; k < 16; ++k) w[k] = be32(reinterpret_cast<const unsigned char*>(m.data() + block + k * 4));
        for (int k = 16; k < 80; ++k) w[k] = rotl(w[k - 3] ^ w[k - 8] ^ w[k - 14] ^ w[k - 16], 1);
        u32 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            u32 f, k;
            if (i < 20) { f = (b & c) | (~b & d); k = 0x5a827999; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ed9eba1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdc; }
            else { f = b ^ c ^ d; k = 0xca62c1d6; }
            const u32 t = rotl(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rotl(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    std::string out;
    for (u32 v : h) putBe32(out, v);
    return out;
}

std::string sha256Bytes(std::string_view data) {
    static const u32 K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    const std::string m = padded(data, 64, 8, true);
    u32 h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    for (size_t block = 0; block < m.size(); block += 64) {
        u32 w[64];
        for (int k = 0; k < 16; ++k) w[k] = be32(reinterpret_cast<const unsigned char*>(m.data() + block + k * 4));
        for (int k = 16; k < 64; ++k) {
            const u32 s0 = rotr(w[k - 15], 7) ^ rotr(w[k - 15], 18) ^ (w[k - 15] >> 3);
            const u32 s1 = rotr(w[k - 2], 17) ^ rotr(w[k - 2], 19) ^ (w[k - 2] >> 10);
            w[k] = w[k - 16] + s0 + w[k - 7] + s1;
        }
        u32 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const u32 t1 = hh + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
            const u32 t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    std::string out;
    for (u32 v : h) putBe32(out, v);
    return out;
}

namespace {
std::string sha512Family(std::string_view data, const u64 (&start)[8], size_t outWords) {
    static const u64 K[80] = {
        0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL, 0x3956c25bf348b538ULL,
        0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL, 0xd807aa98a3030242ULL, 0x12835b0145706fbeULL,
        0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL, 0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL,
        0xc19bf174cf692694ULL, 0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
        0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL, 0x983e5152ee66dfabULL,
        0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL, 0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
        0x06ca6351e003826fULL, 0x142929670a0e6e70ULL, 0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL,
        0x53380d139d95b3dfULL, 0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
        0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL, 0xd192e819d6ef5218ULL,
        0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL, 0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL,
        0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL, 0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL,
        0x682e6ff3d6b2b8a3ULL, 0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
        0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL, 0xca273eceea26619cULL,
        0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL, 0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL,
        0x113f9804bef90daeULL, 0x1b710b35131c471bULL, 0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL,
        0x431d67c49c100d4cULL, 0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL};
    const std::string m = padded(data, 128, 16, true);
    u64 h[8];
    std::memcpy(h, start, sizeof(h));
    for (size_t block = 0; block < m.size(); block += 128) {
        u64 w[80];
        for (int k = 0; k < 16; ++k) w[k] = be64(reinterpret_cast<const unsigned char*>(m.data() + block + k * 8));
        for (int k = 16; k < 80; ++k) {
            const u64 s0 = rotr64(w[k - 15], 1) ^ rotr64(w[k - 15], 8) ^ (w[k - 15] >> 7);
            const u64 s1 = rotr64(w[k - 2], 19) ^ rotr64(w[k - 2], 61) ^ (w[k - 2] >> 6);
            w[k] = w[k - 16] + s0 + w[k - 7] + s1;
        }
        u64 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 80; ++i) {
            const u64 t1 = hh + (rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
            const u64 t2 = (rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    std::string out;
    for (size_t k = 0; k < outWords; ++k) putBe64(out, h[k]);
    return out;
}
} // namespace

std::string sha512Bytes(std::string_view data) {
    static const u64 start[8] = {0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
                                 0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL};
    return sha512Family(data, start, 8);
}

std::string sha384Bytes(std::string_view data) {
    static const u64 start[8] = {0xcbbb9d5dc1059ed8ULL, 0x629a292a367cd507ULL, 0x9159015a3070dd17ULL, 0x152fecd8f70e5939ULL,
                                 0x67332667ffc00b31ULL, 0x8eb44a8768581511ULL, 0xdb0c2e0d64f98fa7ULL, 0x47b5481dbefa4fa4ULL};
    return sha512Family(data, start, 6);
}

std::string md5(std::string_view data) { return hex(md5Bytes(data)); }
std::string sha1(std::string_view data) { return hex(sha1Bytes(data)); }
std::string sha256(std::string_view data) { return hex(sha256Bytes(data)); }
std::string sha384(std::string_view data) { return hex(sha384Bytes(data)); }
std::string sha512(std::string_view data) { return hex(sha512Bytes(data)); }

std::string crc32(std::string_view data) {
    static const auto table = [] {
        std::array<u32, 256> t{};
        for (u32 n = 0; n < 256; ++n) {
            u32 c = n;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
            t[n] = c;
        }
        return t;
    }();
    u32 c = 0xffffffffu;
    for (unsigned char b : data) c = table[(c ^ b) & 0xff] ^ (c >> 8);
    c ^= 0xffffffffu;
    static const char digits[] = "0123456789ABCDEF";
    std::string out(8, '0');
    for (int k = 7; k >= 0; --k, c >>= 4) out[size_t(k)] = digits[c & 15];
    return out;
}

std::string hmac(std::string_view algorithm, std::string_view key, std::string_view data) {
    std::string (*digest)(std::string_view) = nullptr;
    size_t block = 64;
    if (algorithm == "md5") digest = md5Bytes;
    else if (algorithm == "sha1") digest = sha1Bytes;
    else if (algorithm == "sha256") digest = sha256Bytes;
    else if (algorithm == "sha384") { digest = sha384Bytes; block = 128; }
    else if (algorithm == "sha512") { digest = sha512Bytes; block = 128; }
    else return {};
    std::string k(key);
    if (k.size() > block) k = digest(k);
    k.resize(block, '\0');
    std::string inner(block, '\0'), outer(block, '\0');
    for (size_t i = 0; i < block; ++i) {
        inner[i] = char(k[i] ^ 0x36);
        outer[i] = char(k[i] ^ 0x5c);
    }
    return hex(digest(outer + digest(inner + std::string(data))));
}

} // namespace comic_hash
