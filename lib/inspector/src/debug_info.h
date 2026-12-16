#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace fetor::inspect {

struct SourcePosition {
    std::string file;
    std::uint32_t line = 0, column = 0;
};
struct DebugType {
    std::string base;
    std::vector<std::uint32_t> ranks;
    std::string name() const;
};
struct DebugVariable {
    std::uint32_t id = 0;
    std::string name;
    DebugType type;
    std::int32_t slot = 0;
    SourcePosition source;
};
struct DebugExpression {
    SourcePosition source;
    std::uint32_t entry = 0;
    std::vector<std::uint32_t> visible;
};
struct DebugFunction {
    std::string name;
    DebugType result;
    SourcePosition source;
    std::uint32_t entry = 0, end = 0, frameBytes = 0;
    std::vector<DebugVariable> parameters, locals;
    std::vector<DebugExpression> expressions;

    const std::vector<std::uint32_t>& executableEntries() const {
        return executableEntries_;
    }

   private:
    friend class DebugInfo;
    std::vector<std::uint32_t> executableEntries_;
};
struct DebugInstruction {
    std::uint32_t begin = 0, end = 0;
    std::optional<std::uint32_t> expression;
    SourcePosition source;
    std::vector<std::uint32_t> initialized;
};
struct DebugField {
    std::string name;
    DebugType type;
};
struct DebugClass {
    DebugType type;
    std::vector<DebugField> fields;
};
class DebugInfo {
   public:
    struct Records {
        std::vector<DebugFunction> functions;
        std::vector<DebugInstruction> instructions;
        std::map<std::uint32_t, DebugClass> classes;
    };

    explicit DebugInfo(Records records);
    const std::vector<DebugFunction>& functions() const {
        return records_.functions;
    }
    const std::vector<DebugInstruction>& instructions() const {
        return records_.instructions;
    }
    const DebugClass* classAt(std::uint32_t table) const;
    const DebugFunction* functionAt(std::uint32_t address) const;
    const DebugInstruction* instructionAt(std::uint32_t address) const;
    std::vector<std::uint32_t> lineAddresses(
        const std::string& file, std::uint32_t line,
        const std::filesystem::path& root) const;
    std::map<std::uint32_t, std::uint32_t> sourceLines(
        const std::string& file, const std::filesystem::path& root) const;
    static DebugInfo decode(const std::vector<unsigned char>& payload);
    static std::optional<DebugInfo> load(const std::filesystem::path& binary);

   private:
    Records records_;
};

// Extract an actual named section from the Portable executable container.
std::optional<std::vector<unsigned char>> readSection(
    const std::vector<unsigned char>& binary, const std::string& name);
}  // namespace fetor::inspect
