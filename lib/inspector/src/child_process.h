#pragma once

#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace fetor::inspect {
class Timeout : public std::runtime_error {
   public:
    using std::runtime_error::runtime_error;
};

class Process {
   public:
    explicit Process(const std::vector<std::string>& command);
    ~Process();
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;
    void write(const std::string& line);
    std::string readLine(std::chrono::milliseconds timeout);
    bool wait(std::chrono::milliseconds timeout);

   private:
    struct State;
    std::unique_ptr<State> state_;
    std::string buffer_;
};
}  // namespace fetor::inspect
