// SPDX-License-Identifier: MIT
// Cross-platform native plugin loader ($dll / /dll) and detached /run helper.
// Both are gated by ScriptPermissions (disabled by default).
#pragma once

#include <memory>
#include <string>

namespace comic_script {

struct DllResult {
    int code = 0;        // 0 halt, 1 continue, 2 execute data, 3 return data
    std::string data;    // updated data buffer (trimmed at first NUL)
};

class ScriptNative {
public:
    explicit ScriptNative(std::string scriptsFolder);
    ~ScriptNative();
    ScriptNative(const ScriptNative&) = delete;
    ScriptNative& operator=(const ScriptNative&) = delete;

    // Loads (if needed) and calls proc inside a library under scriptsFolder.
    bool call(const std::string& library, const std::string& proc,
              const std::string& data, const std::string& parms,
              DllResult& out, std::string& error);
    void unload(const std::string& library);
    void unloadAll();

    // Launches an external program detached (does not block the UI thread).
    static bool runProgram(const std::string& commandLine, const std::string& workDir, std::string& error);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace comic_script
