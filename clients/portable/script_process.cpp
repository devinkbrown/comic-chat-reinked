// SPDX-License-Identifier: MIT
#include "script_process.h"

#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace comic_script {

namespace {

// Splits what a pipe delivers into lines, holding any partial line back.
struct LineBuffer {
    std::string partial;
    std::deque<std::string> lines;
    void add(const char* data, size_t size) {
        partial.append(data, size);
        size_t start = 0;
        for (size_t at = partial.find('\n'); at != std::string::npos; at = partial.find('\n', start)) {
            std::string line = partial.substr(start, at - start);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (lines.size() < 10000) lines.push_back(std::move(line));  // a runaway script cannot fill memory
            start = at + 1;
        }
        partial.erase(0, start);
        if (partial.size() > 1 << 20) partial.clear();
    }
    void finish() {
        if (!partial.empty() && lines.size() < 10000) lines.push_back(partial);
        partial.clear();
    }
};

#ifdef _WIN32
std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
    std::wstring wide(size_t(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), &wide[0], size);
    return wide;
}

std::string narrow(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
    std::string utf8(size_t(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), &utf8[0], size, nullptr, nullptr);
    return utf8;
}

// Windows command-line quoting, the rules CommandLineToArgvW reverses.
std::wstring quote(const std::wstring& argument) {
    if (!argument.empty() && argument.find_first_of(L" \t\"") == std::wstring::npos) return argument;
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (wchar_t c : argument) {
        if (c == L'\\') { ++slashes; continue; }
        if (c == L'"') out.append(slashes * 2 + 1, L'\\');
        else out.append(slashes, L'\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, L'\\');
    out += L'"';
    return out;
}
#endif

} // namespace

std::string findProgram(const std::string& name) {
    if (name.empty()) return {};
#ifdef _WIN32
    if (name.find_first_of("\\/") != std::string::npos) return name;
    const char* path = std::getenv("PATH");
    if (!path) return {};
    const std::string dirs(path);
    const bool hasExtension = name.find('.') != std::string::npos;
    size_t from = 0;
    while (from <= dirs.size()) {
        size_t semi = dirs.find(';', from);
        if (semi == std::string::npos) semi = dirs.size();
        std::string dir = dirs.substr(from, semi - from);
        from = semi + 1;
        if (dir.empty()) continue;
        if (dir.size() >= 2 && dir.front() == '"' && dir.back() == '"') dir = dir.substr(1, dir.size() - 2);
        // The Store's python.exe placeholder only offers to install Python.
        if (dir.find("WindowsApps") != std::string::npos && name.rfind("python", 0) == 0) continue;
        const std::string candidate = dir + "\\" + name + (hasExtension ? "" : ".exe");
        const DWORD attributes = GetFileAttributesW(widen(candidate).c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY)) return candidate;
    }
    return {};
#else
    if (name.find('/') != std::string::npos) return access(name.c_str(), X_OK) == 0 ? name : std::string();
    const char* path = std::getenv("PATH");
    const std::string dirs(path ? path : "/usr/local/bin:/usr/bin:/bin");
    size_t from = 0;
    while (from <= dirs.size()) {
        size_t colon = dirs.find(':', from);
        if (colon == std::string::npos) colon = dirs.size();
        const std::string dir = dirs.substr(from, colon - from);
        from = colon + 1;
        if (dir.empty()) continue;
        const std::string candidate = dir + "/" + name;
#ifdef __APPLE__
        // Without a JDK, macOS's /usr/bin/java and javac only ask you to install one.
        if (dir == "/usr/bin" && (name == "java" || name == "javac") &&
            std::system("/usr/libexec/java_home >/dev/null 2>&1") != 0) continue;
#endif
        struct stat info {};
        if (stat(candidate.c_str(), &info) == 0 && S_ISREG(info.st_mode) && access(candidate.c_str(), X_OK) == 0)
            return candidate;
    }
    return {};
#endif
}

struct ScriptProcess::Impl {
    std::mutex lock;
    std::condition_variable wake;
    LineBuffer out, err;
    std::deque<std::string> outgoing;
    bool closing = false;
    bool started = false;
    std::thread outReader, errReader, writer;
#ifdef _WIN32
    HANDLE process = nullptr, job = nullptr;
    HANDLE input = nullptr, output = nullptr, error = nullptr;
#else
    pid_t pid = -1;
    int input = -1, output = -1, error = -1;
    int status = -1;
    bool reaped = false;
#endif

    void readLoop(bool standardError) {
        char buffer[4096];
        for (;;) {
#ifdef _WIN32
            DWORD got = 0;
            if (!ReadFile(standardError ? error : output, buffer, sizeof buffer, &got, nullptr) || got == 0) break;
#else
            const ssize_t got = ::read(standardError ? error : output, buffer, sizeof buffer);
            if (got < 0 && errno == EINTR) continue;
            if (got <= 0) break;
#endif
            std::lock_guard<std::mutex> hold(lock);
            (standardError ? err : out).add(buffer, size_t(got));
        }
        std::lock_guard<std::mutex> hold(lock);
        (standardError ? err : out).finish();
    }

    void writeLoop() {
        for (;;) {
            std::string line;
            {
                std::unique_lock<std::mutex> hold(lock);
                wake.wait(hold, [this] { return closing || !outgoing.empty(); });
                if (outgoing.empty()) break;  // closing, and everything was written
                line = std::move(outgoing.front());
                outgoing.pop_front();
            }
            size_t sent = 0;
            while (sent < line.size()) {
#ifdef _WIN32
                DWORD wrote = 0;
                if (!WriteFile(input, line.data() + sent, DWORD(line.size() - sent), &wrote, nullptr) || wrote == 0) return;
#else
                const ssize_t wrote = ::write(input, line.data() + sent, line.size() - sent);
                if (wrote < 0 && errno == EINTR) continue;
                if (wrote <= 0) return;
#endif
                sent += size_t(wrote);
            }
        }
    }
};

ScriptProcess::ScriptProcess() : impl_(std::make_unique<Impl>()) {}

ScriptProcess::~ScriptProcess() { stop(); }

bool ScriptProcess::start(const std::vector<std::string>& argv, const std::string& folder, std::string& error) {
    stop();
    impl_ = std::make_unique<Impl>();
    if (argv.empty()) { error = "nothing to run"; return false; }
    const std::string program = findProgram(argv[0]);
    if (program.empty()) { error = argv[0] + " was not found; install it or add it to PATH"; return false; }
    Impl& p = *impl_;
#ifdef _WIN32
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE childIn = nullptr, childOut = nullptr, childErr = nullptr;
    if (!CreatePipe(&childIn, &p.input, &inherit, 0) || !CreatePipe(&p.output, &childOut, &inherit, 0) ||
        !CreatePipe(&p.error, &childErr, &inherit, 0)) {
        error = "could not create pipes";
        for (HANDLE h : {childIn, childOut, childErr, p.input, p.output, p.error}) if (h) CloseHandle(h);
        p.input = p.output = p.error = nullptr;
        return false;
    }
    SetHandleInformation(p.input, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(p.output, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(p.error, HANDLE_FLAG_INHERIT, 0);
    std::wstring commandLine = quote(widen(program));
    for (size_t arg = 1; arg < argv.size(); ++arg) commandLine += L" " + quote(widen(argv[arg]));
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = childIn;
    startup.hStdOutput = childOut;
    startup.hStdError = childErr;
    PROCESS_INFORMATION info{};
    // Python and Java write UTF-8 when told to.
    SetEnvironmentVariableW(L"PYTHONIOENCODING", L"utf-8");
    SetEnvironmentVariableW(L"PYTHONUNBUFFERED", L"1");
    const std::wstring dir = widen(folder);
    const BOOL ok = CreateProcessW(widen(program).c_str(), &commandLine[0], nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, dir.empty() ? nullptr : dir.c_str(),
                                   &startup, &info);
    CloseHandle(childIn);
    CloseHandle(childOut);
    CloseHandle(childErr);
    if (!ok) {
        error = "could not start " + program;
        CloseHandle(p.input); CloseHandle(p.output); CloseHandle(p.error);
        p.input = p.output = p.error = nullptr;
        return false;
    }
    // A job ends the script and anything it started together.
    p.job = CreateJobObjectW(nullptr, nullptr);
    if (p.job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(p.job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
        AssignProcessToJobObject(p.job, info.hProcess);
    }
    ResumeThread(info.hThread);
    CloseHandle(info.hThread);
    p.process = info.hProcess;
#else
    static const bool ignoredPipeSignal = [] { std::signal(SIGPIPE, SIG_IGN); return true; }();
    (void)ignoredPipeSignal;
    int in[2], out[2], errp[2], report[2];
    if (pipe(in) || pipe(out) || pipe(errp) || pipe(report)) { error = "could not create pipes"; return false; }
    for (int fd : {in[1], out[0], errp[0], report[0], report[1]}) fcntl(fd, F_SETFD, FD_CLOEXEC);
    std::vector<char*> args;
    for (const auto& arg : argv) args.push_back(const_cast<char*>(arg.c_str()));
    args.push_back(nullptr);
    const pid_t child = fork();
    if (child == 0) {
        setpgid(0, 0);
        dup2(in[0], 0);
        dup2(out[1], 1);
        dup2(errp[1], 2);
        if (!folder.empty() && chdir(folder.c_str()) != 0) { int code = errno; (void)!::write(report[1], &code, sizeof code); _exit(127); }
        setenv("PYTHONIOENCODING", "utf-8", 1);
        setenv("PYTHONUNBUFFERED", "1", 1);
        execv(program.c_str(), args.data());
        int code = errno;
        (void)!::write(report[1], &code, sizeof code);
        _exit(127);
    }
    close(in[0]); close(out[1]); close(errp[1]); close(report[1]);
    if (child < 0) {
        close(in[1]); close(out[0]); close(errp[0]); close(report[0]);
        error = "could not start " + program;
        return false;
    }
    int code = 0;
    ssize_t got;
    do got = ::read(report[0], &code, sizeof code); while (got < 0 && errno == EINTR);
    close(report[0]);
    if (got == sizeof code) {
        close(in[1]); close(out[0]); close(errp[0]);
        waitpid(child, nullptr, 0);
        error = "could not start " + program;
        return false;
    }
    p.pid = child;
    p.input = in[1];
    p.output = out[0];
    p.error = errp[0];
#endif
    p.started = true;
    p.outReader = std::thread([&p] { p.readLoop(false); });
    p.errReader = std::thread([&p] { p.readLoop(true); });
    p.writer = std::thread([&p] { p.writeLoop(); });
    return true;
}

void ScriptProcess::write(const std::string& line) {
    std::lock_guard<std::mutex> hold(impl_->lock);
    if (!impl_->started || impl_->closing || impl_->outgoing.size() > 10000) return;
    impl_->outgoing.push_back(line + "\n");
    impl_->wake.notify_one();
}

void ScriptProcess::read(std::vector<std::string>& out, std::vector<std::string>& err) {
    std::lock_guard<std::mutex> hold(impl_->lock);
    while (!impl_->out.lines.empty()) { out.push_back(std::move(impl_->out.lines.front())); impl_->out.lines.pop_front(); }
    while (!impl_->err.lines.empty()) { err.push_back(std::move(impl_->err.lines.front())); impl_->err.lines.pop_front(); }
}

bool ScriptProcess::running() { return exitCode() == -1 && impl_->started; }

int ScriptProcess::exitCode() {
    Impl& p = *impl_;
    if (!p.started) return -1;
#ifdef _WIN32
    DWORD code = 0;
    if (!p.process || !GetExitCodeProcess(p.process, &code) || code == STILL_ACTIVE) return -1;
    return int(code);
#else
    if (!p.reaped) {
        int status = 0;
        if (waitpid(p.pid, &status, WNOHANG) != p.pid) return -1;
        p.reaped = true;
        p.status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
    }
    return p.status;
#endif
}

void ScriptProcess::stop() {
    if (!impl_ || !impl_->started) return;
    Impl& p = *impl_;
    {
        std::lock_guard<std::mutex> hold(p.lock);
        p.closing = true;
        p.wake.notify_all();
    }
    if (p.writer.joinable()) p.writer.join();
#ifdef _WIN32
    if (p.input) { CloseHandle(p.input); p.input = nullptr; }
    if (WaitForSingleObject(p.process, 1000) != WAIT_OBJECT_0) TerminateProcess(p.process, 1);
    if (p.job) { CloseHandle(p.job); p.job = nullptr; }  // ends anything the script started
    WaitForSingleObject(p.process, 2000);
#else
    if (p.input >= 0) { close(p.input); p.input = -1; }
    for (int waited = 0; waited < 20 && exitCode() == -1; ++waited) usleep(50000);
    if (exitCode() == -1) {
        kill(-p.pid, SIGTERM);
        for (int grace = 0; grace < 10 && exitCode() == -1; ++grace) usleep(50000);
        if (exitCode() == -1) { kill(-p.pid, SIGKILL); waitpid(p.pid, nullptr, 0); p.reaped = true; }
    }
    kill(-p.pid, SIGKILL);  // anything left in its group
#endif
    if (p.outReader.joinable()) p.outReader.join();
    if (p.errReader.joinable()) p.errReader.join();
#ifdef _WIN32
    if (p.output) CloseHandle(p.output);
    if (p.error) CloseHandle(p.error);
    if (p.process) CloseHandle(p.process);
    p.output = p.error = p.process = nullptr;
#else
    if (p.output >= 0) close(p.output);
    if (p.error >= 0) close(p.error);
    p.output = p.error = -1;
#endif
    p.started = false;
}

} // namespace comic_script
