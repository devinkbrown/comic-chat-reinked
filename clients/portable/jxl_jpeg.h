// Comic art paintings are JPEGs recompressed losslessly as JPEG XL ("CCHAT-X3"
// planes). This rebuilds the original JPEG file, byte for byte, so every
// client keeps decoding the exact JPEG it always did.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace comic_art {

// True if data starts like a JPEG XL codestream or container.
bool isJxl(const std::uint8_t* data, std::size_t size);

// The picture's width and height from the JPEG XL header alone.
bool jxlSize(const std::uint8_t* data, std::size_t size, std::uint32_t& width, std::uint32_t& height);

// The JPEG that data was recompressed from, or false if data is not a JPEG XL
// file holding JPEG reconstruction data, is damaged, or the JPEG would exceed
// maxJpegBytes.
bool jpegFromJxl(const std::uint8_t* data, std::size_t size, std::size_t maxJpegBytes,
                 std::vector<std::uint8_t>& jpeg);

}  // namespace comic_art
