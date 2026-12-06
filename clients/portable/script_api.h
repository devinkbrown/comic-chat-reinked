// SPDX-License-Identifier: MIT
// The script libraries for Python, JavaScript, Java and Rust, and starter scripts.
#pragma once

#include <string>

namespace comic_script {

extern const char* const pythonLibrary;      // comicchat.py
extern const char* const javascriptLibrary;  // comicchat.js
extern const char* const javaLibrary;        // ComicChat.java
extern const char* const rustLibrary;        // comicchat.rs

// A small working script for the language (mIRC, Python, JavaScript, Java or
// Rust); stem is the file name without its extension (Java's class name).
std::string starterScript(const std::string& language, const std::string& stem);

} // namespace comic_script
