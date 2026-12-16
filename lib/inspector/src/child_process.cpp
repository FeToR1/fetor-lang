#include "child_process.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

#include <csignal>
#endif

namespace fetor::inspect {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr std::size_t maxLineBytes = 4 * 1024 * 1024;
constexpr std::size_t readChunkBytes = 4 * 1024;
constexpr auto pollInterval = 5ms;
constexpr auto exitGracePeriod = 2s;

#ifdef _WIN32
struct Handle {
    HANDLE value = nullptr;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { close(); }
    void close() {
        if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
        value = nullptr;
    }
};

std::wstring wide(const std::string& text) {
    const auto count =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                            static_cast<int>(text.size()), nullptr, 0);
    if (!count && !text.empty())
        throw std::runtime_error("Invalid UTF-8 process argument");
    std::wstring result(count, 0);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                        static_cast<int>(text.size()), result.data(), count);
    return result;
}

std::wstring quoted(const std::string& argument) {
    std::wstring result = L"\"";
    std::size_t slashes = 0;
    for (const auto character : wide(argument)) {
        if (character == L'\\') {
            ++slashes;
            continue;
        }
        result.append(slashes * (character == L'"' ? 2 : 1), L'\\');
        slashes = 0;
        if (character == L'"') result += L'\\';
        result += character;
    }
    result.append(slashes * 2, L'\\');
    return result + L'"';
}

[[noreturn]] void systemError(const char* operation) {
    throw std::runtime_error(std::string(operation) +
                             " failed (Windows error " +
                             std::to_string(GetLastError()) + ")");
}
#else
constexpr int childSetupFailure = 127;

struct Pipe {
    int ends[2] = {-1, -1};
    Pipe(const Pipe&) = delete;
    Pipe& operator=(const Pipe&) = delete;
    Pipe() {
        if (pipe(ends)) throw std::runtime_error(std::strerror(errno));
        if (fcntl(ends[0], F_SETFD, FD_CLOEXEC) < 0 ||
            fcntl(ends[1], F_SETFD, FD_CLOEXEC) < 0) {
            const auto error = errno;
            close(ends[0]);
            close(ends[1]);
            throw std::runtime_error(std::strerror(error));
        }
    }
    ~Pipe() {
        for (const auto fd : ends)
            if (fd >= 0) close(fd);
    }
};
#endif
}  // namespace

struct Process::State {
#ifdef _WIN32
    Handle input, output, process, job;
#else
    int input = -1, output = -1;
    pid_t pid = -1;
    ~State() {
        if (input >= 0) close(input);
        if (output >= 0) close(output);
    }
#endif
};

Process::Process(const std::vector<std::string>& command)
    : state_(std::make_unique<State>()) {
    if (command.empty() || command[0].empty())
        throw std::invalid_argument("Empty debugger command");
#ifdef _WIN32
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    Handle childInput, childOutput;
    if (!CreatePipe(&childInput.value, &state_->input.value, &security, 0) ||
        !CreatePipe(&state_->output.value, &childOutput.value, &security, 0))
        systemError("CreatePipe");
    if (!SetHandleInformation(state_->input.value, HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(state_->output.value, HANDLE_FLAG_INHERIT, 0))
        systemError("SetHandleInformation");
    state_->job.value = CreateJobObjectW(nullptr, nullptr);
    if (!state_->job.value) systemError("CreateJobObject");
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(state_->job.value,
                                 JobObjectExtendedLimitInformation, &limits,
                                 sizeof(limits)))
        systemError("SetInformationJobObject");
    std::wstring arguments;
    for (const auto& argument : command) {
        if (!arguments.empty()) arguments += L' ';
        arguments += quoted(argument);
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = childInput.value;
    startup.hStdOutput = childOutput.value;
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION info{};
    if (!CreateProcessW(nullptr, arguments.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr,
                        &startup, &info))
        systemError("CreateProcess");
    state_->process.value = info.hProcess;
    Handle thread;
    thread.value = info.hThread;
    if (!AssignProcessToJobObject(state_->job.value, info.hProcess)) {
        TerminateProcess(info.hProcess, ERROR_CANCELLED);
        systemError("AssignProcessToJobObject");
    }
    if (ResumeThread(info.hThread) == static_cast<DWORD>(-1))
        systemError("ResumeThread");
#else
    Pipe input, output;
    std::vector<char*> arguments;
    for (const auto& argument : command)
        arguments.push_back(const_cast<char*>(argument.c_str()));
    arguments.push_back(nullptr);
    std::signal(SIGPIPE, SIG_IGN);
    state_->pid = fork();
    if (state_->pid < 0) throw std::runtime_error(std::strerror(errno));
    if (state_->pid == 0) {
        setpgid(0, 0);
        if (dup2(input.ends[0], STDIN_FILENO) < 0 ||
            dup2(output.ends[1], STDOUT_FILENO) < 0)
            _exit(childSetupFailure);
        for (const auto fd :
             {input.ends[0], input.ends[1], output.ends[0], output.ends[1]})
            close(fd);
        execvp(arguments[0], arguments.data());
        _exit(childSetupFailure);
    }
    setpgid(state_->pid, state_->pid);
    state_->input = input.ends[1];
    input.ends[1] = -1;
    state_->output = output.ends[0];
    output.ends[0] = -1;
#endif
}

Process::~Process() {
    try {
#ifdef _WIN32
        state_->input.close();
        if (!wait(exitGracePeriod)) {
            TerminateJobObject(state_->job.value, ERROR_CANCELLED);
            wait(exitGracePeriod);
        }
#else
        if (state_->input >= 0) {
            close(state_->input);
            state_->input = -1;
        }
        if (!wait(exitGracePeriod)) {
            kill(-state_->pid, SIGTERM);
            if (!wait(exitGracePeriod)) {
                kill(-state_->pid, SIGKILL);
                wait(exitGracePeriod);
            }
        }
#endif
    } catch (...) { /* Native handles still close through State. */
    }
}

bool Process::wait(std::chrono::milliseconds timeout) {
#ifdef _WIN32
    const auto result = WaitForSingleObject(
        state_->process.value, static_cast<DWORD>(timeout.count()));
    if (result == WAIT_FAILED) systemError("WaitForSingleObject");
    return result == WAIT_OBJECT_0;
#else
    if (state_->pid < 0) return true;
    const auto deadline = Clock::now() + timeout;
    do {
        int status = 0;
        const auto result = waitpid(state_->pid, &status, WNOHANG);
        if (result == state_->pid || (result < 0 && errno == ECHILD)) {
            state_->pid = -1;
            return true;
        }
        if (result < 0 && errno != EINTR)
            throw std::runtime_error(std::strerror(errno));
        std::this_thread::sleep_for(pollInterval);
    } while (Clock::now() < deadline);
    return false;
#endif
}

void Process::write(const std::string& line) {
    const auto data = line + '\n';
    std::size_t offset = 0;
    while (offset < data.size()) {
#ifdef _WIN32
        DWORD count = 0;
        if (!WriteFile(state_->input.value, data.data() + offset,
                       static_cast<DWORD>(data.size() - offset), &count,
                       nullptr))
            systemError("WriteFile");
#else
        const auto count =
            ::write(state_->input, data.data() + offset, data.size() - offset);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) throw std::runtime_error(std::strerror(errno));
#endif
        if (!count) throw std::runtime_error("Debugger input pipe closed");
        offset += static_cast<std::size_t>(count);
    }
}

std::string Process::readLine(std::chrono::milliseconds timeout) {
    const auto deadline = Clock::now() + timeout;
    do {
        const auto newline = buffer_.find('\n');
        if (newline != std::string::npos) {
            if (newline > maxLineBytes)
                throw std::runtime_error("Debugger reply is too large");
            auto line = buffer_.substr(0, newline);
            buffer_.erase(0, newline + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            return line;
        }
        if (buffer_.size() > maxLineBytes)
            throw std::runtime_error("Debugger reply is too large");
        char bytes[readChunkBytes];
        bool eof = false;
#ifdef _WIN32
        DWORD available = 0, count = 0;
        if (!PeekNamedPipe(state_->output.value, nullptr, 0, nullptr,
                           &available, nullptr)) {
            if (GetLastError() != ERROR_BROKEN_PIPE)
                systemError("PeekNamedPipe");
            eof = true;
        } else if (available) {
            if (!ReadFile(state_->output.value, bytes,
                          std::min<DWORD>(available, sizeof(bytes)), &count,
                          nullptr))
                systemError("ReadFile");
            buffer_.append(bytes, count);
            continue;
        } else
            std::this_thread::sleep_for(pollInterval);
#else
        pollfd descriptor{state_->output, POLLIN, 0};
        const auto remaining =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline -
                                                                  Clock::now());
        const auto ready = poll(
            &descriptor, 1,
            static_cast<int>(std::max<std::int64_t>(0, remaining.count())));
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0) throw std::runtime_error(std::strerror(errno));
        if (ready) {
            const auto count = read(state_->output, bytes, sizeof(bytes));
            if (count < 0 && errno == EINTR) continue;
            if (count < 0) throw std::runtime_error(std::strerror(errno));
            eof = count == 0;
            if (count > 0) {
                buffer_.append(bytes, static_cast<std::size_t>(count));
                continue;
            }
        }
#endif
        if (eof) {
            if (buffer_.empty())
                throw std::runtime_error("Debugger transport closed");
            auto line = std::move(buffer_);
            buffer_.clear();
            return line;
        }
    } while (Clock::now() < deadline);
    throw Timeout("Debugger reply timed out");
}
}  // namespace fetor::inspect
