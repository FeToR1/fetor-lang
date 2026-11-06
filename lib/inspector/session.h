#pragma once

#include <chrono>
#include <iosfwd>
#include <optional>
#include <stdexcept>

#include "child_process.h"
#include "mi.h"

namespace fetor::inspect {
class CommandError : public std::runtime_error {
   public:
    using std::runtime_error::runtime_error;
};

class Session {
   public:
    Session(const std::vector<std::string>& command,
            std::chrono::milliseconds timeout, std::ostream& output);
    ~Session();
    mi::Record request(const std::string& command, bool waitForStop = false);
    void close();
    bool finished() const { return finished_; }
    bool running() const { return running_; }
    bool started() const { return started_; }
    const std::optional<mi::Record>& stop() const { return stop_; }

   private:
    Process process_;
    std::chrono::milliseconds timeout_;
    std::ostream& output_;
    std::size_t token_ = 0;
    bool finished_ = false, running_ = false, started_ = false, closed_ = false;
    std::optional<mi::Record> stop_;
    mi::Record receive(std::chrono::steady_clock::time_point deadline);
};
}  // namespace fetor::inspect
