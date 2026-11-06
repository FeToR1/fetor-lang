#include "session.h"

#include <algorithm>
#include <ostream>

namespace fetor::inspect {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
}  // namespace

Session::Session(const std::vector<std::string>& command,
                 std::chrono::milliseconds timeout, std::ostream& output)
    : process_(command), timeout_(timeout), output_(output) {
    const auto deadline = Clock::now() + timeout_;
    while (receive(deadline).prefix != '>') {
        if (Clock::now() >= deadline)
            throw Timeout("Debugger startup timed out");
    }
}

Session::~Session() {
    try {
        close();
    } catch (...) { /* Process closes pipes and owns the child. */
    }
}

mi::Record Session::receive(Clock::time_point deadline) {
    while (Clock::now() < deadline) {
        if (interruptRequested_.exchange(false) && running_)
            process_.write("0-exec-interrupt");
        const auto remaining =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline -
                                                                  Clock::now());
        std::string line;
        try {
            line = process_.readLine(std::min(remaining, 100ms));
        } catch (const Timeout&) {
            continue;
        }
        auto record = mi::parse(line);
        if (!record) {
            if (!line.empty() && line != "Completed.") output_ << line << '\n';
            continue;
        }
        if (record->prefix == '*' && record->kind == "stopped") {
            stop_ = *record;
            running_ = false;
            finished_ = record->value.get("reason").rfind("exited", 0) == 0;
        }
        if ((record->prefix == '^' || record->prefix == '*') &&
            record->kind == "running") {
            running_ = true;
            started_ = true;
        }
        if (record->prefix == '~' || record->prefix == '@' ||
            record->prefix == '&') {
            auto text = record->value.text;
            if (text != "Finished.") {
                if (record->prefix == '@' && text.rfind("Output: ", 0) == 0)
                    text.erase(0, 8);
                output_ << text;
                output_.flush();
            }
        }
        return *record;
    }
    throw Timeout("Debugger reply timed out");
}

mi::Record Session::request(const std::string& command, bool waitForStop) {
    if (closed_) throw CommandError("Debugger session is closed");
    const auto token = std::to_string(++token_);
    process_.write(token + command);
    if (waitForStop) stop_.reset();
    std::optional<mi::Record> result;
    bool stopped = false;
    const auto deadline = Clock::now() + timeout_;
    do {
        auto record = receive(deadline);
        if (record.prefix == '*' && record.kind == "stopped") stopped = true;
        if (record.prefix == '^' && record.token == token) {
            if (record.kind == "error")
                throw CommandError(record.value.get("msg"));
            result = std::move(record);
        }
        if (result && (!waitForStop || stopped)) {
            if (waitForStop) running_ = false;
            return *result;
        }
    } while (Clock::now() < deadline);
    throw Timeout(
        "Debugger has not stopped; use interrupt or increase --timeout");
}

void Session::close() {
    if (closed_) return;
    if (!finished_) {
        timeout_ = std::min(timeout_, std::chrono::milliseconds(2000));
        try {
            request("-gdb-exit");
        } catch (...) { /* EOF also closes the bridge. */
        }
    }
    closed_ = true;
    process_.wait(2s);
}
}  // namespace fetor::inspect
