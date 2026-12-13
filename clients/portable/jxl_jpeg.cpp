#include "jxl_jpeg.h"

#include <jxl/decode.h>

#include <algorithm>
#include <cstring>

namespace comic_art {

bool isJxl(const std::uint8_t* data, std::size_t size) {
    static const std::uint8_t container[] = {0, 0, 0, 0x0c, 'J', 'X', 'L', ' ', 0x0d, 0x0a, 0x87, 0x0a};
    return (size >= 2 && data[0] == 0xff && data[1] == 0x0a) ||
           (size >= sizeof(container) && std::memcmp(data, container, sizeof(container)) == 0);
}

bool jxlSize(const std::uint8_t* data, std::size_t size, std::uint32_t& width, std::uint32_t& height) {
    if (!isJxl(data, size)) return false;
    JxlDecoder* dec = JxlDecoderCreate(nullptr);
    if (!dec) return false;
    struct Release { JxlDecoder* d; ~Release() { JxlDecoderDestroy(d); } } release{dec};
    JxlBasicInfo info;
    if (JxlDecoderSubscribeEvents(dec, JXL_DEC_BASIC_INFO) != JXL_DEC_SUCCESS ||
        JxlDecoderSetInput(dec, data, size) != JXL_DEC_SUCCESS)
        return false;
    JxlDecoderCloseInput(dec);
    if (JxlDecoderProcessInput(dec) != JXL_DEC_BASIC_INFO || JxlDecoderGetBasicInfo(dec, &info) != JXL_DEC_SUCCESS)
        return false;
    width = info.xsize;
    height = info.ysize;
    return width > 0 && height > 0;
}

bool jpegFromJxl(const std::uint8_t* data, std::size_t size, std::size_t maxJpegBytes,
                 std::vector<std::uint8_t>& jpeg) {
    jpeg.clear();
    if (!isJxl(data, size)) return false;
    JxlDecoder* dec = JxlDecoderCreate(nullptr);
    if (!dec) return false;
    struct Release { JxlDecoder* d; ~Release() { JxlDecoderDestroy(d); } } release{dec};
    if (JxlDecoderSubscribeEvents(dec, JXL_DEC_JPEG_RECONSTRUCTION | JXL_DEC_FULL_IMAGE) != JXL_DEC_SUCCESS ||
        JxlDecoderSetInput(dec, data, size) != JXL_DEC_SUCCESS)
        return false;
    JxlDecoderCloseInput(dec);

    // Start near the JPEG's likely size and grow when the decoder asks.
    std::size_t used = 0;
    bool reconstructing = false;
    for (;;) {
        switch (JxlDecoderProcessInput(dec)) {
        case JXL_DEC_JPEG_RECONSTRUCTION:
            reconstructing = true;
            jpeg.resize(std::min(maxJpegBytes, size + size / 2 + 4096));
            if (JxlDecoderSetJPEGBuffer(dec, jpeg.data(), jpeg.size()) != JXL_DEC_SUCCESS) return false;
            break;
        case JXL_DEC_JPEG_NEED_MORE_OUTPUT: {
            used = jpeg.size() - JxlDecoderReleaseJPEGBuffer(dec);
            if (jpeg.size() >= maxJpegBytes) return false;
            jpeg.resize(std::min(maxJpegBytes, jpeg.size() * 2));
            if (JxlDecoderSetJPEGBuffer(dec, jpeg.data() + used, jpeg.size() - used) != JXL_DEC_SUCCESS) return false;
            break;
        }
        case JXL_DEC_FULL_IMAGE:
            // Without reconstruction data the decoder would want pixels instead.
            if (!reconstructing) return false;
            break;
        case JXL_DEC_SUCCESS:
            if (!reconstructing) return false;
            jpeg.resize(jpeg.size() - JxlDecoderReleaseJPEGBuffer(dec));
            return jpeg.size() >= 3 && jpeg[0] == 0xff && jpeg[1] == 0xd8 && jpeg[2] == 0xff;
        default:  // an error, more input wanted from complete data, or a pixel buffer request
            jpeg.clear();
            return false;
        }
    }
}

}  // namespace comic_art
