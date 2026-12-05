#include "fetor/ir.h"

#include "fetor/utils/overloaded.h"

namespace fetor::vm {

FrameSlot parameterSlot(std::size_t index, std::size_t count) {
    return {-static_cast<std::int32_t>(frameHeaderSize +
                                       wordSize * (count - index))};
}

std::size_t constantSize(const ConstantValue& value) {
    return std::visit(Overloaded{
                          [](std::uint64_t) { return std::size_t{wordSize}; },
                          [](const std::string& text) {
                              return stringDescriptorSize + text.size();
                          },
                      },
                      value);
}

std::uint32_t instructionSize(const InstructionData& instruction) {
    return std::visit(Overloaded{[](const SetFP&) { return 5u; },
                                 [](const Initialize&) { return 1u; },
                                 [](const Arithmetic64&) { return 15u; },
                                 [](const Compare64&) { return 15u; },
                                 [](const Jump&) { return 5u; },
                                 [](const JumpIfNonzero&) { return 10u; },
                                 [](const Call&) { return 5u; },
                                 [](const Enter&) { return 5u; },
                                 [](const Return&) { return 1u; },
                                 [](const GetRV64&) { return 6u; },
                                 [](const Push64&) { return 6u; },
                                 [](const Drop&) { return 5u; },
                                 [](const SetRV64&) { return 6u; },
                                 [](const Move64&) { return 10u; },
                                 [](const Negate64&) { return 10u; },
                                 [](const BitNot64&) { return 10u; },
                                 [](const ConvertInteger&) { return 10u; },
                                 [](const CheckShift32&) { return 6u; },
                                 [](const ParseInput&) { return 6u; },
                                 [](const AllocateArray&) { return 10u; },
                                 [](const ArrayAddress&) { return 14u; },
                                 [](const AllocateObject&) { return 13u; },
                                 [](const FieldAddress&) { return 13u; },
                                 [](const VirtualCall&) { return 9u; },
                                 [](const Halt&) { return 1u; }},
                      instruction);
}

std::uint32_t instructionSize(const Instruction& instruction) {
    return instructionSize(instruction.data);
}

}  // namespace fetor::vm
