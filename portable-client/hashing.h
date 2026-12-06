// SPDX-License-Identifier: MIT
// Message digests for mIRC's $md5, $sha1, $sha256, $sha384, $sha512, $crc and
// $hmac. Each takes bytes and returns lower-case hex (CRC-32: 8 upper-case hex
// digits, as mIRC gives it).
#pragma once

#include <string>
#include <string_view>

namespace comic_hash {

std::string md5(std::string_view data);
std::string sha1(std::string_view data);
std::string sha256(std::string_view data);
std::string sha384(std::string_view data);
std::string sha512(std::string_view data);
std::string crc32(std::string_view data);

// The raw digest bytes, for HMAC.
std::string md5Bytes(std::string_view data);
std::string sha1Bytes(std::string_view data);
std::string sha256Bytes(std::string_view data);
std::string sha384Bytes(std::string_view data);
std::string sha512Bytes(std::string_view data);

// HMAC with "md5", "sha1", "sha256", "sha384" or "sha512". Empty for any other name.
std::string hmac(std::string_view algorithm, std::string_view key, std::string_view data);

std::string hex(std::string_view bytes);

} // namespace comic_hash
