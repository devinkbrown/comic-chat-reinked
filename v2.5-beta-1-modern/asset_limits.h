// SPDX-License-Identifier: AGPL-3.0-or-later
// Bounds shared by every original bitmap and artwork decoder. They are checked
// before any allocation, stream read of pixel data, or GDI call.
#pragma once
#include <windows.h>
#include <cstdint>

namespace classic_asset {
inline constexpr long maxSide = 16384;
inline constexpr std::uint64_t maxPixelBytes = 64ull * 1024 * 1024;

// Validates a Windows header, or an OS/2 header already converted into one.
// Normalizes an oversized palette count the way NumDIBColorEntries reads it,
// so a later GDI call never reads past the stored color table. Gives the
// number of color table entries and the decoded size of the bottom-up bits.
inline bool dibLayout(BITMAPINFOHEADER &h, int &colors, std::uint64_t &decoded) {
    if (h.biSize < sizeof(BITMAPINFOHEADER) || h.biPlanes != 1) return false;
    const unsigned bits = h.biBitCount;
    // AVB planes also use the original two-bit, four-color format.
    if (bits != 1 && bits != 2 && bits != 4 && bits != 8 && bits != 16 && bits != 24 && bits != 32) return false;
    const long long width = h.biWidth, height = h.biHeight;
    if (width <= 0 || width > maxSide || height == 0 || height < -maxSide || height > maxSide) return false;
    const unsigned maxColors = bits <= 8 ? 1u << bits : 256u;
    if (bits <= 8 && h.biClrUsed > maxColors) h.biClrUsed = maxColors;
    if (h.biClrUsed > maxColors) return false;
    colors = h.biClrUsed ? int(h.biClrUsed) : bits <= 8 ? int(maxColors) : 0;
    switch (h.biCompression) {
    case BI_RGB: break;
    case BI_RLE8: if (bits != 8 || height < 0) return false; break;
    case BI_RLE4: if (bits != 4 || height < 0) return false; break;
    default: return false;
    }
    const std::uint64_t stride = ((std::uint64_t(width) * bits + 31) / 32) * 4;
    decoded = stride * std::uint64_t(height < 0 ? -height : height);
    return decoded <= maxPixelBytes;
}

// Validates a bitmap file's offsets against its header. All offsets are
// relative to the BITMAPFILEHEADER. Gives the number of stored bit bytes.
inline bool fileBits(const BITMAPFILEHEADER &file, BITMAPINFOHEADER &h, bool core, int &colors, DWORD &stored) {
    std::uint64_t decoded = 0;
    if (!dibLayout(h, colors, decoded)) return false;
    const std::uint64_t header = sizeof(BITMAPFILEHEADER) +
        (core ? sizeof(BITMAPCOREHEADER) + std::uint64_t(colors) * sizeof(RGBTRIPLE)
              : sizeof(BITMAPINFOHEADER) + std::uint64_t(colors) * sizeof(RGBQUAD));
    if (file.bfOffBits < header || file.bfSize <= file.bfOffBits) return false;
    const std::uint64_t bytes = std::uint64_t(file.bfSize) - file.bfOffBits;
    if (bytes > maxPixelBytes || (h.biCompression == BI_RGB && bytes < decoded)) return false;
    stored = DWORD(bytes);
    return true;
}

// Decodes BI_RLE8 or BI_RLE4 data into a zeroed bottom-up BI_RGB buffer of
// `rows` rows of `stride` bytes. Every read and write is bounds checked; a
// malformed stream stops decoding and leaves the remaining pixels zero.
inline void decodeRle(const BYTE *source, std::size_t size, bool nibbles, long width, long rows,
                      std::size_t stride, BYTE *out) {
    long x = 0, y = 0;
    std::size_t at = 0;
    const auto put = [&](BYTE value) {
        if (x >= width || y >= rows) return;
        BYTE &target = out[std::size_t(y) * stride + (nibbles ? std::size_t(x) / 2 : std::size_t(x))];
        if (!nibbles) target = value;
        else if (x & 1) target = BYTE((target & 0xf0) | (value & 0x0f));
        else target = BYTE((target & 0x0f) | (value << 4));
        ++x;
    };
    while (at + 1 < size && y < rows) {
        const BYTE count = source[at++];
        const BYTE code = source[at++];
        if (count) {
            for (unsigned i = 0; i < count; ++i)
                put(nibbles ? BYTE(i & 1 ? code & 0x0f : code >> 4) : code);
        } else if (code == 0) {
            x = 0;
            ++y;
        } else if (code == 1) {
            return;
        } else if (code == 2) {
            // The original decoder fills a delta's skipped pixels with the last palette index.
            if (at + 1 >= size) return;
            const long targetX = x + source[at], targetY = y + source[at + 1];
            at += 2;
            while (y < rows && (y < targetY || (y == targetY && x < targetX))) {
                if (x >= width) { x = 0; ++y; continue; }
                put(nibbles ? 0x0f : 0xff);
            }
            x = targetX;
        } else {
            const std::size_t bytes = nibbles ? (code + 1u) / 2 : code;
            if (bytes > size - at) return;
            for (unsigned i = 0; i < code; ++i)
                put(nibbles ? BYTE(i & 1 ? source[at + i / 2] & 0x0f : source[at + i / 2] >> 4) : source[at + i]);
            at += (bytes + 1) & ~std::size_t(1);
        }
    }
}
} // namespace classic_asset
