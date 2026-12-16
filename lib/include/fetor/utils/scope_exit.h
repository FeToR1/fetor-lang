#pragma once

#include <utility>

namespace fetor {

template <typename Action>
class ScopeExit {
   public:
    explicit ScopeExit(Action action) : action_(std::move(action)) {}
    ScopeExit(const ScopeExit&) = delete;
    ScopeExit& operator=(const ScopeExit&) = delete;
    ~ScopeExit() { action_(); }

   private:
    Action action_;
};

}  // namespace fetor
