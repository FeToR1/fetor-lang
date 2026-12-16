#pragma once

#include <cstddef>

namespace fetor {

enum class LocalId : std::size_t {};
enum class BlockId : std::size_t {};
enum class ExpressionId : std::size_t {};

constexpr std::size_t index(BlockId id) { return static_cast<std::size_t>(id); }

}  // namespace fetor
