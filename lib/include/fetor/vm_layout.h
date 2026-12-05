#pragma once

#include <cstdint>

namespace fetor::vm {

inline constexpr std::uint32_t bankSize = 0x10000;
inline constexpr std::uint32_t wordSize = 8;
inline constexpr std::uint32_t addressSize = 4;
inline constexpr std::uint32_t frameHeaderSize = 2 * addressSize;
inline constexpr std::uint32_t frameReturnAddressOffset = addressSize;
inline constexpr std::uint32_t objectHeaderSize = 2 * addressSize;
inline constexpr std::uint32_t stringDescriptorSize = 2 * addressSize;
// The allocator takes the dimension lengths from the VM stack.
inline constexpr std::uint32_t maxArrayRank = bankSize / wordSize - 1;

}  // namespace fetor::vm
