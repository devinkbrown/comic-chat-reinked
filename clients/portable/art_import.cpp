// A port of scripts/inventory-comic-art.py (tags and pose tables),
// scripts/extract-comic-art.py (zlib resources, palettes, registered detail
// planes) and clients/portable/scripts/build_art_resources.py (split masks and
// the catalog entry). Those scripts are the format's specification: keep this
// file byte-for-byte in step with them. Where they would raise or crash on a
// malformed file, the file is refused here.
#include "art_import.h"
#include "jxl_jpeg.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <array>
#include <cstring>
#include <limits>
#include <map>
#include <vector>

// zlib's uncompress(), from ArmorTLS (armortls/inflate.zig): memory-safe,
// checks the Adler-32 and never writes past *dest_len. 0 is Z_OK, -5
// Z_BUF_ERROR (the data does not fit), -3 Z_DATA_ERROR, -4 Z_MEM_ERROR.
extern "C" int cc_zlib_uncompress(unsigned char* dest, unsigned long* dest_len, const unsigned char* source,
                                  unsigned long source_len);

namespace art_import {
namespace {

struct Failure { QString what; };
[[noreturn]] void fail(const QString& what) { throw Failure{what}; }

// A zlib resource's plane, and the registered detail planes after a BMP.
constexpr qint64 maxPlaneBytes = 64 * 1024 * 1024;
constexpr qint64 maxDetailBytes = 64 * 1024 * 1024;  // 8x (4K) remastered planes reach ~46 MB

class Reader {
public:
    explicit Reader(const QByteArray& data) : data_(data) {}
    qint64 size() const { return data_.size(); }
    // checked() / need(): a byte range that lies inside the file.
    const uchar* need(qint64 offset, qint64 count, const char* what) const {
        if (offset < 0 || count < 0 || offset > size() || count > size() - offset)
            fail(QStringLiteral("truncated %1 at 0x%2").arg(QLatin1StringView(what)).arg(offset, 0, 16));
        return reinterpret_cast<const uchar*>(data_.constData()) + offset;
    }
    QByteArray bytes(qint64 offset, qint64 count, const char* what) const {
        need(offset, count, what);
        return data_.mid(offset, count);
    }
    quint8 u8(qint64 at, const char* what) const { return *need(at, 1, what); }
    quint16 u16(qint64 at, const char* what) const { const uchar* p = need(at, 2, what); return quint16(p[0] | p[1] << 8); }
    qint16 i16(qint64 at, const char* what) const { return qint16(u16(at, what)); }
    quint32 u32(qint64 at, const char* what) const {
        const uchar* p = need(at, 4, what);
        return quint32(p[0]) | quint32(p[1]) << 8 | quint32(p[2]) << 16 | quint32(p[3]) << 24;
    }
    qint32 i32(qint64 at, const char* what) const { return qint32(u32(at, what)); }
    const QByteArray& data() const { return data_; }
private:
    const QByteArray& data_;
};

quint32 le32(const QByteArray& b, qsizetype at) {
    const auto* p = reinterpret_cast<const uchar*>(b.constData()) + at;
    return quint32(p[0]) | quint32(p[1]) << 8 | quint32(p[2]) << 16 | quint32(p[3]) << 24;
}
quint16 le16(const QByteArray& b, qsizetype at) {
    const auto* p = reinterpret_cast<const uchar*>(b.constData()) + at;
    return quint16(p[0] | p[1] << 8);
}
void put32(QByteArray& b, qsizetype at, quint32 v) {
    for (int i = 0; i < 4; ++i) b[at + i] = char((v >> (8 * i)) & 0xff);
}
void put16(QByteArray& b, qsizetype at, quint16 v) { b[at] = char(v & 0xff); b[at + 1] = char(v >> 8); }
void append32(QByteArray& b, quint32 v) { for (int i = 0; i < 4; ++i) b.append(char((v >> (8 * i)) & 0xff)); }
void append16(QByteArray& b, quint16 v) { b.append(char(v & 0xff)); b.append(char(v >> 8)); }

// BITMAPINFOHEADER ("<IiiHHIIiiII").
struct Info {
    quint32 size; qint32 width, height; quint16 planes, bpp; quint32 compression, imageSize;
    qint32 xppm, yppm; quint32 clrUsed, important;
};
Info info(const QByteArray& h) {
    if (h.size() < 40) fail(QStringLiteral("short DIB header"));
    return {le32(h, 0), qint32(le32(h, 4)), qint32(le32(h, 8)), le16(h, 12), le16(h, 14), le32(h, 16), le32(h, 20),
            qint32(le32(h, 24)), qint32(le32(h, 28)), le32(h, 32), le32(h, 36)};
}
qint64 strideOf(qint64 width, qint64 bpp) { return (width * bpp + 31) / 32 * 4; }

using Rgb = std::array<uchar, 3>;
using Palette = std::vector<Rgb>;
const Palette maskPalette{{255, 255, 255}, {0, 0, 0}, {128, 0, 0}, {0, 0, 128}};

QByteArray rgbquads(const Palette& colors) {
    QByteArray out;
    out.reserve(qsizetype(colors.size()) * 4);
    for (const auto& c : colors) { out.append(char(c[2])); out.append(char(c[1])); out.append(char(c[0])); out.append('\0'); }
    return out;
}

// zlib.decompressobj().decompress(input, cap): at most cap bytes, and
// whether the stream ended. Raises on corrupt data, like zlib.error. A stream
// that inflates to more than cap bytes is refused here; callers pass one byte
// more than they expect, so a stream one byte too long still comes back and
// fails their size check.
QByteArray inflateCapped(const uchar* input, qint64 length, qint64 cap, bool& ended) {
    if (length < 0 || cap < 0 || quint64(length) > quint64(std::numeric_limits<unsigned long>::max())
        || quint64(cap) > quint64(std::numeric_limits<unsigned long>::max()))
        fail(QStringLiteral("compressed data is too large"));
    QByteArray out(cap, Qt::Uninitialized);
    unsigned long produced = static_cast<unsigned long>(cap);
    const int status = cc_zlib_uncompress(reinterpret_cast<unsigned char*>(out.data()), &produced, input,
                                          static_cast<unsigned long>(length));
    if (status == -5) fail(QStringLiteral("compressed data exceeds its declared size"));
    if (status != 0) fail(QStringLiteral("zlib decompression failed"));
    ended = true;
    out.truncate(qint64(produced));
    return out;
}

// _to_4bpp
QByteArray to4bpp(const QByteArray& bits, qint64 width, qint64 height) {
    const qint64 rows = std::abs(height);
    const qint64 src = strideOf(width, 2), dst = strideOf(width, 4);
    if (bits.size() != src * rows) fail(QStringLiteral("2bpp pixel plane size does not match dimensions"));
    if (dst * rows > 2 * maxPlaneBytes) fail(QStringLiteral("plane too large"));
    QByteArray out(dst * rows, '\0');
    const auto* in = reinterpret_cast<const uchar*>(bits.constData());
    auto* to = reinterpret_cast<uchar*>(out.data());
    for (qint64 y = 0; y < rows; ++y)
        for (qint64 x = 0; x < width; ++x) {
            const uchar pixel = (in[y * src + x * 2 / 8] >> (6 - (x % 4) * 2)) & 3;
            to[y * dst + x / 2] |= x % 2 ? pixel : uchar(pixel << 4);
        }
    return out;
}

// make_bmp(dib, palette_type, palette_bytes) with palette_bytes given.
QByteArray makeBmp(const QByteArray& dib, const QByteArray& palette) {
    if (dib.size() < 40) fail(QStringLiteral("short DIB"));
    const quint32 headerSize = le32(dib, 0);
    if (headerSize < 40 || headerSize > quint32(dib.size())) fail(QStringLiteral("unsupported DIB header"));
    QByteArray hdr = dib.left(headerSize);
    const Info h = info(hdr);
    if (h.compression != 0 || h.planes != 1) fail(QStringLiteral("BMP preview supports BI_RGB only"));
    qint64 bpp = h.bpp;
    qint64 colors = h.clrUsed ? qint64(h.clrUsed) : bpp <= 8 ? (qint64(1) << bpp) : 0;
    QByteArray pixels = dib.mid(qsizetype(headerSize) + palette.size());
    if (bpp == 2) {
        pixels = to4bpp(pixels, h.width, h.height);
        bpp = 4;
        put16(hdr, 14, 4);
        put32(hdr, 20, quint32(pixels.size()));
        colors = 4;
        put32(hdr, 32, 4);
    }
    if (h.width < 0) fail(QStringLiteral("negative BMP width"));
    const qint64 expected = strideOf(h.width, bpp) * std::abs(qint64(h.height));
    if (pixels.size() != expected) fail(QStringLiteral("pixel data length does not match BMP preview layout"));
    if (bpp <= 8 && palette.size() != colors * 4) fail(QStringLiteral("palette is incomplete for BMP preview"));
    const qint64 payload = hdr.size() + palette.size() + pixels.size();
    QByteArray out;
    out.reserve(14 + payload);
    out.append("BM", 2);
    append32(out, quint32(14 + payload));
    append16(out, 0);
    append16(out, 0);
    append32(out, quint32(14 + hdr.size() + palette.size()));
    out += hdr;
    out += palette;
    out += pixels;
    return out;
}

// bitmap(width, height, depth, pixels, palette)
QByteArray bitmap(qint32 width, qint32 height, quint16 depth, const QByteArray& pixels, const QByteArray& palette) {
    QByteArray dib;
    dib.reserve(40 + palette.size() + pixels.size());
    append32(dib, 40);
    append32(dib, quint32(width));
    append32(dib, quint32(height));
    append16(dib, 1);
    append16(dib, depth);
    append32(dib, 0);
    append32(dib, quint32(pixels.size()));
    append32(dib, 0);
    append32(dib, 0);
    append32(dib, quint32(palette.size() / 4));
    append32(dib, 0);
    dib += palette;
    dib += pixels;
    return makeBmp(dib, palette);
}

const QByteArray whiteBlack = QByteArray::fromHex("ffffff0000000000");
const QByteArray blackWhite = QByteArray::fromHex("00000000ffffff00");

// split_mask: one bit of each two-bit pixel as a 1bpp plane.
template <class Bit>
QByteArray splitMask(const QByteArray& dib, const QByteArray& palette, Bit bit) {
    const Info h = info(dib);
    if (h.bpp != 2 || h.height <= 0 || h.width <= 0) fail(QStringLiteral("expected bottom-up 2bpp masked plane"));
    const qint64 width = h.width, height = h.height;
    const qint64 stride = strideOf(width, 2), dstStride = strideOf(width, 1);
    const qint64 start = qint64(h.size) + palette.size();
    if (start > dib.size() || dib.size() - start < stride * height) fail(QStringLiteral("truncated masked plane"));
    std::array<uchar, 256> table{};
    for (int v = 0; v < 256; ++v) {
        int sum = 0;
        for (int i = 0; i < 4; ++i) sum += (bit((v >> (6 - i * 2)) & 3) ? 1 : 0) << (3 - i);
        table[v] = uchar(sum);
    }
    const auto* data = reinterpret_cast<const uchar*>(dib.constData()) + start;
    QByteArray pixels(dstStride * height, '\0');
    auto* out = reinterpret_cast<uchar*>(pixels.data());
    for (qint64 row = 0; row < height; ++row) {
        const uchar* line = data + row * stride;
        for (qint64 i = 0; i < (width + 7) / 8; ++i)
            out[row * dstStride + i] = uchar(table[line[2 * i]] << 4 | table[line[2 * i + 1]]);
    }
    return bitmap(h.width, h.height, 1, pixels, whiteBlack);
}

struct Dib { QByteArray dib, palette; };

// decode_zlib_resource
Dib decodeZlibResource(const Reader& r, qint64 offset, int paletteType, const std::optional<Palette>& global) {
    qint64 pos = offset;
    Palette colors;
    if (paletteType == 2) {
        const qint16 tag = r.i16(pos, "local palette tag"), length = r.i16(pos + 2, "local palette tag");
        pos += 4;
        if (tag != 257 || length < 2) fail(QStringLiteral("local palette record (tag 257) missing"));
        const qint64 end = pos + length;
        const qint16 count = r.i16(pos, "palette count");
        pos += 2;
        if (count < 0 || count > 256 || pos + count * 3 > end) fail(QStringLiteral("invalid local palette"));
        const uchar* p = r.need(pos, qint64(count) * 3, "palette entry");
        for (int i = 0; i < count; ++i) colors.push_back({p[i * 3], p[i * 3 + 1], p[i * 3 + 2]});
        pos = end;
    } else if (paletteType == 1) {
        if (!global) fail(QStringLiteral("global palette parsing is not available for this file"));
        colors = *global;
    } else if (paletteType == 3) {
        colors = {{255, 255, 255}, {0, 0, 0}};
    } else if (paletteType == 4 || paletteType == 5) {
        colors = maskPalette;
    } else if (paletteType != 0) {
        fail(QStringLiteral("unknown palette type %1").arg(paletteType));
    }
    const qint32 headerSize = r.i32(pos, "DIB header size");
    if (headerSize < 40 || headerSize > 240) fail(QStringLiteral("unsupported DIB header size %1").arg(headerSize));
    const QByteArray header = r.bytes(pos, headerSize, "DIB header");
    pos += headerSize;
    const Info h = info(header);
    if (h.width <= 0 || h.height == 0 || h.planes != 1 || h.compression != 0)
        fail(QStringLiteral("only positive-width, BI_RGB, single-plane DIBs are supported"));
    if (h.bpp != 1 && h.bpp != 2 && h.bpp != 4 && h.bpp != 8 && h.bpp != 16 && h.bpp != 24 && h.bpp != 32)
        fail(QStringLiteral("unsupported DIB depth %1").arg(h.bpp));
    const quint32 usize = r.u32(pos, "compressed data sizes"), csize = r.u32(pos + 4, "compressed data sizes");
    pos += 8;
    if (csize == 0 || usize > maxPlaneBytes) fail(QStringLiteral("invalid or excessive compressed image size"));
    const uchar* compressed = r.need(pos, csize, "compressed pixel data");
    // Before inflating: a plane whose declared size cannot match its
    // dimensions is refused below anyway.
    const qint64 stride = strideOf(h.width, h.bpp);
    if (std::abs(qint64(h.height)) > maxPlaneBytes || stride * std::abs(qint64(h.height)) != usize)
        fail(QStringLiteral("decompressed pixel size does not match DIB dimensions"));
    bool ended = false;
    const QByteArray pixels = inflateCapped(compressed, csize, qint64(usize) + 1, ended);
    if (pixels.size() > qint64(usize) || !ended)
        fail(QStringLiteral("compressed data exceeds its declared size or is incomplete"));
    if (pixels.size() != qint64(usize)) fail(QStringLiteral("decompressed pixel byte count differs from declared size"));
    if (h.imageSize != 0 && h.imageSize != usize) fail(QStringLiteral("DIB image size does not match decompressed bytes"));
    if (h.bpp <= 8 && colors.empty()) {
        const qint64 count = h.clrUsed ? qint64(h.clrUsed) : (qint64(1) << h.bpp);
        if (paletteType == 0) fail(QStringLiteral("indexed DIB lacks a documented palette"));
        colors.assign(maskPalette.begin(), maskPalette.begin() + std::min<qint64>(count, qint64(maskPalette.size())));
    }
    const QByteArray quads = rgbquads(colors);
    return {header + quads + pixels, quads};
}

// decode_registered_detail: the optional dense plane after a native BMP.
// A "CCHAT-J3" plane is an 8x painting stored as JPEG: it comes back as the JPEG
// itself (jpeg set), which the art bundle and the renderer take as it is. A
// "CCHAT-X3" plane is that JPEG losslessly recompressed as JPEG XL: it comes back
// as the JPEG XL (jpeg set, as for the bundle's), which the renderer rebuilds
// into the original JPEG when it draws it.
struct Detail { qint32 width, height; quint16 depth; QByteArray pixels; bool jpeg = false; };
std::optional<Detail> decodeRegisteredDetail(const Reader& r, qint64 offset, qint64 end) {
    if (end < 0 || end > r.size() || r.size() - end < 8) return std::nullopt;
    const QByteArray marker = r.data().mid(end, 8);
    const bool hd = marker == "CCHAT-HD", m1 = marker == "CCHAT-M1", z3 = marker == "CCHAT-Z3", z1 = marker == "CCHAT-Z1",
               j3 = marker == "CCHAT-J3", x3 = marker == "CCHAT-X3";
    if (!hd && !m1 && !z3 && !z1 && !j3 && !x3) return std::nullopt;
    try {
        const quint32 scale = r.u32(end + 8, "detail"), size = r.u32(end + 12, "detail");
        qint64 width = r.i32(offset + 18, "detail"), height = r.i32(offset + 22, "detail");
        if ((scale != 2 && scale != 4 && scale != 8) || !(0 < width && width <= 8192 && 0 < height && height <= 8192)) return std::nullopt;
        width *= scale;
        height *= scale;
        const quint16 depth = m1 || z1 ? 1 : 24;
        if (size != strideOf(width, depth) * height || size > maxDetailBytes) return std::nullopt;
        QByteArray pixels;
        if (j3) {
            const quint32 stored = r.u32(end + 16, "detail");
            if (!(0 < stored && stored <= maxDetailBytes)) return std::nullopt;
            pixels = r.bytes(end + 20, stored, "JPEG detail");
            if (!pixels.startsWith("\xff\xd8\xff")) return std::nullopt;
            return Detail{qint32(width), qint32(height), depth, pixels, true};
        }
        if (x3) {
            const quint32 stored = r.u32(end + 16, "detail");
            if (!(0 < stored && stored <= maxDetailBytes)) return std::nullopt;
            const uchar* jxl = r.need(end + 20, stored, "JPEG XL detail");
            std::uint32_t jxlWidth = 0, jxlHeight = 0;
            if (!comic_art::jxlSize(jxl, stored, jxlWidth, jxlHeight) || qint64(jxlWidth) != width || qint64(jxlHeight) != height)
                return std::nullopt;
            return Detail{qint32(width), qint32(height), depth, r.bytes(end + 20, stored, "JPEG XL detail"), true};
        }
        if (hd || m1) {
            pixels = r.bytes(end + 16, size, "registered detail");
        } else {
            const quint32 stored = r.u32(end + 16, "detail");
            if (!(0 < stored && stored <= maxDetailBytes)) return std::nullopt;
            const uchar* packed = r.need(end + 20, stored, "compressed detail");
            bool ended = false;
            pixels = inflateCapped(packed, stored, qint64(size) + 1, ended);
            if (pixels.size() != qint64(size) || !ended) return std::nullopt;
        }
        return Detail{qint32(width), qint32(height), depth, pixels};
    } catch (const Failure&) {
        return std::nullopt;
    }
}

struct Images { qint64 offsets[3]{}; int formats[3]{}; int palettes[3]{}; };

// read_planes
std::map<QString, QByteArray> readPlanes(const Reader& r, const Images& record, const std::optional<Palette>& global) {
    std::map<QString, QByteArray> result;
    static const char* const keys[] = {"drawing", "mask", "aura"};
    for (int slot = 0; slot < 3; ++slot) {
        const qint64 offset = record.offsets[slot];
        if (!offset) continue;
        const QString key = QLatin1StringView(keys[slot]);
        const int fmt = record.formats[slot], kind = record.palettes[slot];
        if (fmt == 1) {
            const Dib d = decodeZlibResource(r, offset, kind, global);
            if (kind == 4) {
                result["drawing"] = splitMask(d.dib, d.palette, [](int x) { return x == 3; });
                result["mask"] = splitMask(d.dib, d.palette, [](int x) { return x >> 1; });
                result["aura"] = splitMask(d.dib, d.palette, [](int x) { return x != 0; });
            } else if (kind == 5) {
                result["mask"] = splitMask(d.dib, d.palette, [](int x) { return x & 1; });
                result["aura"] = splitMask(d.dib, d.palette, [](int x) { return x >> 1; });
            } else {
                result[key] = makeBmp(d.dib, d.palette);
            }
        } else if (fmt == 0) {
            if (std::memcmp(r.need(offset, 2, "legacy BMP"), "BM", 2) != 0) fail(QStringLiteral("missing legacy BMP"));
            const quint32 size = r.u32(offset + 2, "native bitmap size");
            if (size > maxPlaneBytes) fail(QStringLiteral("native bitmap too large"));
            result[key] = r.bytes(offset, size, "native bitmap");
            if (const auto detail = decodeRegisteredDetail(r, offset, offset + size))
                result[key + "HD"] = detail->jpeg ? detail->pixels : bitmap(detail->width, detail->height, detail->depth, detail->pixels,
                                            detail->depth == 1 ? blackWhite : QByteArray());
        } else {
            fail(QStringLiteral("unsupported art resource format %1").arg(fmt));
        }
    }
    return result;
}

struct PoseRecord {
    QString table;
    bool pose = false;  // emotion, intensity and anchors (not a backdrop)
    int emotion = 0, intensity = 0;
    QJsonArray anchors;
    Images images;
};
struct Inventory {
    QString kind;
    int flags = 0;
    std::optional<Images> icon;
    std::optional<Palette> palette;
    std::vector<PoseRecord> records;
};

// inventory-comic-art.py parse_file
Inventory parseFile(const Reader& r) {
    if (r.size() < 6) fail(QStringLiteral("file is shorter than the 6-byte AVB header"));
    const quint16 magic = r.u16(0, "header"), kind = r.u16(2, "header");
    if (magic != 0x0081 && magic != 0x8181) fail(QStringLiteral("bad AVB magic 0x%1").arg(magic, 4, 16, QChar('0')));
    if (kind < 1 || kind > 3) fail(QStringLiteral("unknown AVB type %1").arg(kind));
    Inventory out;
    out.kind = kind == 1 ? QStringLiteral("simple-avatar") : kind == 2 ? QStringLiteral("complex-avatar") : QStringLiteral("backdrop");
    std::vector<qint64> resources;
    qint64 pos = 6, base = 0, adj = 0;
    bool ended = false;
    while (pos < r.size()) {
        const qint64 tagAt = pos;
        const qint16 tag = r.i16(pos, "tag");
        pos += 2;
        qint64 size = 0, payloadEnd = -1;
        if (tag >= 256) {
            size = r.i16(pos, "tag size");
            pos += 2;
            if (size < 0) fail(QStringLiteral("negative size for tag %1").arg(tag));
            payloadEnd = pos + size;
            r.need(pos, size, "tag payload");
        }
        if (tag == 6) {
            base = pos;
            ended = true;
            break;
        }
        if (tag == 1 || tag == 260 || tag == 261 || tag == 259) {
            const qint64 limit = payloadEnd >= 0 ? payloadEnd : r.size();
            const qsizetype end = r.data().indexOf('\0', pos);
            if (end < 0 || end >= limit) fail(QStringLiteral("unterminated string at 0x%1").arg(pos, 0, 16));
            pos = end + 1;
        } else if (tag == 2 || tag == 8 || tag == 262) {
            const int width = tag == 262 ? 1 : 2;
            const int value = width == 1 ? r.u8(pos, "field") : r.i16(pos, "field");
            if (tag == 2) out.flags = value;
            pos += width;
        } else if (tag == 4 || tag == 5 || tag == 9 || tag == 10 || tag == 11 || tag == 12) {
            static const char* const names[] = {nullptr, nullptr, nullptr, nullptr, "faces", "torsos", nullptr, nullptr,
                                                nullptr, "bodies", "faces2", "torsos2", "bodies2"};
            const QString name = QLatin1StringView(names[tag]);
            const qint16 count = r.i16(pos, "table count");
            pos += 2;
            const int baseTag = tag == 10 ? 4 : tag == 11 ? 5 : tag == 12 ? 9 : tag;
            const bool legacy = tag == baseTag;
            const qint64 recordSize = baseTag == 4 ? (legacy ? 43 : 33) : (legacy ? 35 : 25);
            if (count < 0 || count > 4096) fail(QStringLiteral("implausible %1 count %2").arg(name).arg(count));
            const uchar* table = r.need(pos, count * recordSize, "table records");
            for (int i = 0; i < count; ++i) {
                const uchar* rec = table + i * recordSize;
                auto i32at = [&](int at) { return qint32(quint32(rec[at]) | quint32(rec[at + 1]) << 8 | quint32(rec[at + 2]) << 16 | quint32(rec[at + 3]) << 24); };
                auto i16at = [&](int at) { return int(qint16(quint16(rec[at] | rec[at + 1] << 8))); };
                PoseRecord record;
                record.table = name;
                record.pose = true;
                record.emotion = quint16(rec[12] | rec[13] << 8);
                record.intensity = rec[14];
                for (int a = 0; a < (baseTag == 4 ? 6 : 2); ++a) record.anchors.append(i16at(15 + a * 2));
                for (int slot = 0; slot < 3; ++slot) {
                    const qint32 v = i32at(slot * 4);
                    record.images.offsets[slot] = v ? v + adj : 0;
                    if (v) resources.push_back(v + adj);
                    record.images.formats[slot] = legacy ? 0 : rec[recordSize - 6 + slot];
                    record.images.palettes[slot] = legacy ? 0 : rec[recordSize - 3 + slot];
                }
                out.records.push_back(std::move(record));
            }
            pos += count * recordSize;
        } else if (tag == 3 || tag == 256) {
            if (tag == 256 && size < 6) fail(QStringLiteral("truncated icon record"));
            const qint64 off = r.i32(pos, "icon offset") + adj;
            pos += 4;
            const int fmt = tag == 3 ? 0 : r.u8(pos, "icon format"), pal = tag == 3 ? 0 : r.u8(pos + 1, "icon palette");
            if (off) {
                resources.push_back(off);
                Images icon;
                icon.offsets[0] = off;
                icon.formats[0] = fmt;
                icon.palettes[0] = pal;
                out.icon = icon;
            }
        } else if (tag == 257) {
            const uchar* raw = r.need(pos, size, "global palette");
            if (size >= 2) {
                const int count = qint16(quint16(raw[0] | raw[1] << 8));
                if (count < 0 || 2 + count * 3 > size) fail(QStringLiteral("invalid global palette"));
                Palette colors;
                for (int i = 0; i < count; ++i) colors.push_back({raw[2 + i * 3], raw[3 + i * 3], raw[4 + i * 3]});
                out.palette = std::move(colors);
            }
        } else if (tag == 258) {
            if (size != 6) fail(QStringLiteral("invalid backdrop record size"));
            const qint64 off = qint64(r.u32(pos, "backdrop")) + adj;
            resources.push_back(off);
            PoseRecord record;
            record.table = QStringLiteral("backdrop");
            record.images.offsets[0] = off;
            record.images.formats[0] = r.u8(pos + 4, "backdrop");
            record.images.palettes[0] = r.u8(pos + 5, "backdrop");
            out.records.push_back(std::move(record));
        } else if (tag == 263) {
            adj += r.i32(pos, "offset adjustment");
        }
        if (payloadEnd >= 0) {
            if (pos > payloadEnd) fail(QStringLiteral("tag %1 consumed beyond its declared size").arg(tag));
            pos = payloadEnd;
        } else if (pos == tagAt + 2) {
            fail(QStringLiteral("cannot determine length of legacy tag %1").arg(tag));
        }
    }
    if (!ended) fail(QStringLiteral("missing start-data marker"));
    for (const qint64 off : resources)
        if (off < base || off >= r.size()) fail(QStringLiteral("resource offset 0x%1 outside resource area/file").arg(off, 0, 16));
    return out;
}

QString blobName(const QByteArray& blob) {
    return QString::fromLatin1(QCryptographicHash::hash(blob, QCryptographicHash::Sha256).toHex()) + ".bmp";
}

} // namespace

std::optional<Decoded> decode(const QByteArray& file, const QString& wireName, QString* error) {
    try {
        if (file.size() > maxFileBytes) fail(QStringLiteral("the file is too large"));
        const Reader r(file);
        const Inventory inventory = parseFile(r);
        Decoded out;
        QJsonObject entry{{"kind", inventory.kind}, {"flags", inventory.flags}, {"wireName", wireName}};
        auto add = [&](const QByteArray& blob) {
            const QString name = blobName(blob);
            out.blobs.insert(name, blob);
            return name;
        };
        if (inventory.icon) {
            const auto planes = readPlanes(r, *inventory.icon, inventory.palette);
            const auto drawing = planes.find("drawing");
            if (drawing == planes.end()) fail(QStringLiteral("the icon has no drawing"));
            const auto detail = planes.find("drawingHD");
            entry["icon"] = add(detail != planes.end() ? detail->second : drawing->second);
        }
        QJsonArray records;
        for (const auto& record : inventory.records) {
            const auto planes = readPlanes(r, record.images, inventory.palette);
            QJsonObject item;
            if (record.pose) {
                item["emotion"] = record.emotion;
                item["intensity"] = record.intensity;
                item["anchors"] = record.anchors;
            }
            item["table"] = record.table;
            // A 4x painting replaces its 1x drawing, which only gives the size.
            const bool painted = planes.count("drawingHD") != 0;
            for (const auto& [key, blob] : planes) {
                if (key == "drawing") {
                    if (blob.size() < 26) fail(QStringLiteral("truncated drawing"));
                    item["size"] = QJsonArray{qint32(le32(blob, 18)), qint32(le32(blob, 22))};
                    if (painted) continue;
                }
                item[key] = add(blob);
            }
            records.append(item);
        }
        entry["records"] = records;
        out.entry = entry;
        return out;
    } catch (const Failure& failure) {
        if (error) *error = failure.what;
    } catch (const std::bad_alloc&) {
        if (error) *error = QStringLiteral("not enough memory to read the file");
    }
    return std::nullopt;
}

} // namespace art_import
