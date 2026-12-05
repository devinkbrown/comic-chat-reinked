// SPDX-License-Identifier: MIT
// A script running as its own process: Python, JavaScript, Java or Rust,
// talking to the client one line at a time over its standard input and
// output. Reading and writing happen on background threads; the client
// collects lines on its own thread with read().
#pragma once

#include <memory>
#include <string>
#include <vector>

namespace comic_script {

class ScriptProcess {
public:
    ScriptProcess();
    ~ScriptProcess();
    ScriptProcess(const ScriptProcess&) = delete;
    ScriptProcess& operator=(const ScriptProcess&) = delete;

    // Starts argv[0] (looked up on PATH) in the working folder. The process
    // and anything it starts end with stop() or when this object goes.
    bool start(const std::vector<std::string>& argv, const std::string& folder, std::string& error);
    // Queues one line for the process's standard input ("\n" is added).
    void write(const std::string& line);
    // Moves the lines printed since the last call into out (standard output)
    // and err (standard error).
    void read(std::vector<std::string>& out, std::vector<std::string>& err);
    bool running();
    // The exit code once the process has ended, else -1.
    int exitCode();
    void stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The full path of a program on PATH, or "" when there is none. On Windows,
// ".exe" is added and the Microsoft Store's placeholder python is skipped.
std::string findProgram(const std::string& name);

} // namespace comic_script
