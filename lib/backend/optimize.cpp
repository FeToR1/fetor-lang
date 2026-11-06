#include "fetor/ir.h"

namespace fetor::vm {
namespace {

bool removeFallthroughJumps(Program& program) {
    // Keep computations, stores and labels intact for source-level debugging.
    // Only replace a final jump to the next fragment with fallthrough.
    bool changed = false;
    for (std::size_t i = 0; i + 1 < program.code.size(); ++i) {
        auto& instructions = program.code[i].instructions;
        if (instructions.empty()) continue;
        const auto* jump = std::get_if<Jump>(&instructions.back().data);
        if (jump && jump->target.name == program.code[i + 1].name) {
            instructions.pop_back();
            changed = true;
        }
    }
    return changed;
}

}  // namespace

void optimize(Program& program) {
    bool changed;
    do {
        changed = removeFallthroughJumps(program);
    } while (changed);
}

}  // namespace fetor::vm
