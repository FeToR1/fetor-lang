#include "debug_info.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <limits>
#include <set>
#include <stdexcept>
#include <string_view>

#include "fetor/debug_format.h"
#include "fetor/vm_layout.h"

namespace fetor::inspect {
namespace {
constexpr auto serializedWordSize = sizeof(std::uint32_t);
constexpr std::string_view debugSignature = debug_format::signature;
constexpr auto noExpressionId = std::numeric_limits<std::uint32_t>::max();

std::filesystem::path sourcePath(std::string text,
                                 const std::filesystem::path& root) {
    std::replace(text.begin(), text.end(), '\\', '/');
    const auto path = std::filesystem::u8path(text);
    return (path.is_absolute() ? path : root / path).lexically_normal();
}

bool sameSource(const std::string& file, const std::filesystem::path& requested,
                const std::filesystem::path& root) {
    if (file.empty()) return false;
    const auto recorded = sourcePath(file, root);
    std::error_code error;
    return recorded == requested ||
           std::filesystem::equivalent(recorded, requested, error);
}

class Reader {
   public:
    Reader(const std::vector<unsigned char>& bytes, bool little = false)
        : bytes_(bytes), little_(little) {}
    std::size_t remaining() const { return bytes_.size() - position_; }
    std::size_t position() const { return position_; }
    void skip(std::size_t size) {
        if (size > remaining()) fail("truncated data");
        position_ += size;
    }
    void records(std::uint32_t count, std::size_t minimum) const {
        if (count > remaining() / minimum) fail("invalid record count");
    }
    std::uint32_t word() {
        if (serializedWordSize > remaining()) fail("truncated integer");
        std::uint32_t result = 0;
        for (std::size_t i = 0; i < serializedWordSize; ++i) {
            const auto byte = bytes_[position_++];
            if (little_)
                result |= std::uint32_t{byte} << (i * 8);
            else
                result = (result << 8) | byte;
        }
        return result;
    }
    std::string text() { return bytes(word()); }
    std::string bytes(std::size_t size) {
        if (size > remaining()) fail("truncated string");
        const auto begin = position_;
        skip(size);
        return {bytes_.begin() + begin, bytes_.begin() + position_};
    }
    SourcePosition source() {
        SourcePosition result;
        result.file = text();
        result.line = word();
        result.column = word();
        return result;
    }
    std::vector<std::uint32_t> ids() {
        const auto count = word();
        records(count, serializedWordSize);
        std::vector<std::uint32_t> result;
        for (std::uint32_t i = 0; i < count; ++i) result.push_back(word());
        return result;
    }
    DebugType type() {
        DebugType result;
        result.base = text();
        result.ranks = ids();
        if (result.base.empty() ||
            std::any_of(
                result.ranks.begin(), result.ranks.end(),
                [](auto rank) { return rank == 0 || rank > vm::maxArrayRank; }))
            fail("invalid type");
        return result;
    }
    DebugVariable variable() {
        DebugVariable result;
        result.id = word();
        result.name = text();
        result.type = type();
        const auto displacement = word();
        const auto signedValue = displacement <= 0x7fffffff
                                     ? static_cast<std::int64_t>(displacement)
                                     : static_cast<std::int64_t>(displacement) -
                                           (std::int64_t{1} << 32);
        result.slot = static_cast<std::int32_t>(signedValue);
        result.source = source();
        return result;
    }
    [[noreturn]] static void fail(const std::string& message) {
        throw std::runtime_error("Invalid debug binary: " + message);
    }

   private:
    const std::vector<unsigned char>& bytes_;
    bool little_;
    std::size_t position_ = 0;
};
}  // namespace

std::optional<std::vector<unsigned char>> readSection(
    const std::vector<unsigned char>& binary, const std::string& name) {
    constexpr unsigned versionAndReservedWords = 5;
    constexpr unsigned sectionRecordSize = 24;
    constexpr unsigned sectionNameOffset = 18;
    constexpr unsigned symbolRecordSize = 16;
    constexpr unsigned fileRecordSize = 8;
    constexpr unsigned locationRecordSize = 20;
    constexpr unsigned mappingRecordSize = 16;

    Reader reader(binary, true);
    if (reader.text() != "P.TP.TB.") Reader::fail("not a Portable executable");
    for (unsigned i = 0; i < versionAndReservedWords; ++i)
        if (reader.word())
            Reader::fail("unsupported Portable container version");
    const auto sectionCount = reader.word(), symbolCount = reader.word(),
               fileCount = reader.word(), locationCount = reader.word(),
               mappingCount = reader.word(), blobCount = reader.word(),
               stringCount = reader.word();
    struct Section {
        std::uint32_t blob, name;
    };
    std::vector<Section> sections;
    reader.records(sectionCount, sectionRecordSize);
    for (std::uint32_t i = 0; i < sectionCount; ++i) {
        Section section;
        section.blob = reader.word();
        reader.skip(sectionNameOffset - serializedWordSize);
        section.name = reader.word();
        reader.skip(sectionRecordSize - sectionNameOffset - serializedWordSize);
        sections.push_back(section);
    }
    for (const auto [count, size] : {std::pair{symbolCount, symbolRecordSize},
                                     {fileCount, fileRecordSize},
                                     {locationCount, locationRecordSize},
                                     {mappingCount, mappingRecordSize}}) {
        reader.records(count, size);
        reader.skip(static_cast<std::size_t>(count) * size);
    }
    reader.records(blobCount, serializedWordSize);
    std::vector<std::uint32_t> sizes;
    for (std::uint32_t i = 0; i < blobCount; ++i)
        sizes.push_back(reader.word());
    std::vector<std::size_t> offsets;
    for (const auto size : sizes) {
        offsets.push_back(reader.position());
        reader.skip(size);
    }
    reader.records(stringCount, serializedWordSize);
    std::vector<std::string> strings;
    for (std::uint32_t i = 0; i < stringCount; ++i)
        strings.push_back(reader.text());
    if (reader.remaining()) Reader::fail("unexpected container trailer");
    std::optional<std::vector<unsigned char>> result;
    for (const auto& section : sections) {
        if (section.name >= strings.size() || section.blob >= sizes.size())
            Reader::fail("invalid section reference");
        if (strings[section.name] != name) continue;
        if (result) Reader::fail("duplicate " + name + " section");
        const auto first = offsets[section.blob];
        result = std::vector<unsigned char>(
            binary.begin() + first,
            binary.begin() + first + sizes[section.blob]);
    }
    return result;
}

std::string DebugType::name() const {
    std::string result = base;
    for (const auto rank : ranks)
        result += '(' + std::string(rank - 1, ',') + ')';
    return result;
}

DebugInfo::DebugInfo(Records records) : records_(std::move(records)) {
    std::uint32_t end = 0;
    std::vector<std::vector<bool>> present;
    present.reserve(functions().size());
    for (const auto& function : functions()) {
        if (function.entry < end || function.entry >= function.end ||
            function.end > vm::bankSize)
            Reader::fail("invalid or overlapping function ranges");
        end = function.end;
        for (const auto& expression : function.expressions)
            if (expression.entry < function.entry || expression.entry >= end)
                Reader::fail("expression outside its function");
        present.emplace_back(function.expressions.size());
    }
    end = 0;
    std::size_t owner = 0;
    for (const auto& instruction : instructions()) {
        if (instruction.begin < end || instruction.begin >= instruction.end ||
            instruction.end > vm::bankSize)
            Reader::fail("invalid instruction ranges");
        end = instruction.end;
        if (!instruction.expression) continue;
        while (owner < functions().size() &&
               functions()[owner].end <= instruction.begin)
            ++owner;
        if (owner == functions().size())
            Reader::fail("invalid expression ID");
        const auto& function = functions()[owner];
        if (instruction.begin < function.entry || end > function.end ||
            *instruction.expression >= function.expressions.size())
            Reader::fail("invalid expression ID");
        present[owner][*instruction.expression] = true;
    }
    for (std::size_t i = 0; i < functions().size(); ++i) {
        auto& function = records_.functions[i];
        auto& entries = function.executableEntries_;
        entries.clear();
        const auto& groups = present[i];
        for (std::size_t id = 0; id < groups.size(); ++id)
            if (groups[id]) entries.push_back(function.expressions[id].entry);
    }
}

const DebugClass* DebugInfo::classAt(std::uint32_t table) const {
    const auto found = records_.classes.find(table);
    return found == records_.classes.end() ? nullptr : &found->second;
}

const DebugFunction* DebugInfo::functionAt(std::uint32_t address) const {
    const auto& table = functions();
    const auto found = std::upper_bound(table.begin(), table.end(), address,
                                        [](auto value, const auto& function) {
                                            return value < function.entry;
                                        });
    if (found == table.begin()) return nullptr;
    const auto& function = *std::prev(found);
    return address < function.end ? &function : nullptr;
}

const DebugInstruction* DebugInfo::instructionAt(std::uint32_t address) const {
    const auto& table = instructions();
    const auto found =
        std::upper_bound(table.begin(), table.end(), address,
                         [](auto value, const auto& instruction) {
                             return value < instruction.begin;
                         });
    if (found == table.begin()) return nullptr;
    const auto& result = *std::prev(found);
    return address < result.end ? &result : nullptr;
}

std::vector<std::uint32_t> DebugInfo::lineAddresses(
    const std::string& file, std::uint32_t line,
    const std::filesystem::path& root) const {
    const auto requested = sourcePath(file, root);
    std::map<std::string, bool> files;
    const auto matches = [&](const SourcePosition& position) {
        if (position.line != line) return false;
        const auto [it, inserted] = files.try_emplace(position.file, false);
        if (inserted) it->second = sameSource(position.file, requested, root);
        return it->second;
    };
    std::set<std::uint32_t> addresses;
    std::set<std::pair<std::uint32_t, std::uint32_t>> groups;
    for (const auto& instruction : instructions()) {
        if (!instruction.expression) continue;
        const auto* function = functionAt(instruction.begin);
        const auto& expression = function->expressions[*instruction.expression];
        if (matches(expression.source)) {
            addresses.insert(expression.entry);
        } else if (matches(instruction.source) &&
                   groups.emplace(function->entry, *instruction.expression)
                       .second) {
            addresses.insert(instruction.begin);
        }
    }
    return {addresses.begin(), addresses.end()};
}

std::map<std::uint32_t, std::uint32_t> DebugInfo::sourceLines(
    const std::string& file, const std::filesystem::path& root) const {
    const auto requested = sourcePath(file, root);
    std::map<std::string, bool> files;
    const auto matches = [&](const SourcePosition& source) {
        if (!source.line) return false;
        const auto [it, inserted] = files.try_emplace(source.file, false);
        if (inserted) it->second = sameSource(source.file, requested, root);
        return it->second;
    };
    std::map<std::uint32_t, std::uint32_t> lines;
    for (const auto& instruction : instructions()) {
        if (matches(instruction.source))
            lines.try_emplace(instruction.begin, instruction.source.line);
        if (!instruction.expression) continue;
        const auto* function = functionAt(instruction.begin);
        const auto& expression = function->expressions[*instruction.expression];
        if (matches(expression.source))
            lines.insert_or_assign(expression.entry, expression.source.line);
    }
    return lines;
}

DebugInfo DebugInfo::decode(const std::vector<unsigned char>& payload) {
    // Minimum encoded sizes.
    constexpr unsigned minFunctionSize = 48;
    constexpr unsigned minVariableSize = 32;
    constexpr unsigned minExpressionSize = 16;
    constexpr unsigned minInstructionSize = 24;

    Reader reader(payload);
    if (reader.remaining() < debugSignature.size() ||
        reader.bytes(debugSignature.size()) != debugSignature)
        Reader::fail("unrecognized debug signature; rebuild the binary");
    Records result;
    const auto functions = reader.word(), instructions = reader.word();
    reader.records(functions, minFunctionSize);
    for (std::uint32_t i = 0; i < functions; ++i) {
        DebugFunction function;
        function.name = reader.text();
        function.result = reader.type();
        function.source = reader.source();
        function.entry = reader.word();
        function.end = reader.word();
        function.frameBytes = reader.word();
        const auto parameters = reader.word(), locals = reader.word(),
                   expressions = reader.word();
        reader.records(parameters, minVariableSize);
        for (std::uint32_t j = 0; j < parameters; ++j)
            function.parameters.push_back(reader.variable());
        reader.records(locals, minVariableSize);
        for (std::uint32_t j = 0; j < locals; ++j)
            function.locals.push_back(reader.variable());
        std::set<std::uint32_t> ids;
        for (const auto* list : {&function.parameters, &function.locals})
            for (const auto& variable : *list)
                if (!ids.insert(variable.id).second)
                    Reader::fail("duplicate variable ID");
        reader.records(expressions, minExpressionSize);
        for (std::uint32_t j = 0; j < expressions; ++j) {
            DebugExpression expression;
            expression.source = reader.source();
            expression.entry = reader.word();
            expression.visible = reader.ids();
            for (const auto id : expression.visible)
                if (!ids.count(id)) Reader::fail("unknown visible variable");
            function.expressions.push_back(std::move(expression));
        }
        result.functions.push_back(std::move(function));
    }
    reader.records(instructions, minInstructionSize);
    for (std::uint32_t i = 0; i < instructions; ++i) {
        DebugInstruction instruction;
        instruction.begin = reader.word();
        instruction.end = reader.word();
        const auto expression = reader.word();
        if (expression != noExpressionId) instruction.expression = expression;
        instruction.source = reader.source();
        instruction.initialized = reader.ids();
        if (!result.instructions.empty() &&
            instruction.begin != result.instructions.back().end)
            Reader::fail("invalid instruction ranges");
        result.instructions.push_back(std::move(instruction));
    }
    const auto count = reader.word();
    reader.records(count, 16);
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto table = reader.word();
        DebugClass object{reader.type(), {}};
        if (table > vm::bankSize - vm::addressSize ||
            !object.type.ranks.empty())
            Reader::fail("invalid class description");
        const auto fields = reader.word();
        if (fields > (vm::bankSize - vm::objectHeaderSize) / vm::wordSize)
            Reader::fail("class exceeds the Data bank");
        reader.records(fields, 12);
        for (std::uint32_t j = 0; j < fields; ++j)
            object.fields.push_back({reader.text(), reader.type()});
        if (!result.classes.emplace(table, std::move(object)).second)
            Reader::fail("duplicate class method table");
    }
    if (reader.remaining()) Reader::fail("unexpected debug section trailer");
    return DebugInfo(std::move(result));
}

std::optional<DebugInfo> DebugInfo::load(const std::filesystem::path& binary) {
    std::ifstream input(binary, std::ios::binary);
    if (!input)
        throw std::runtime_error("Cannot open binary: " + binary.u8string());
    const std::vector<unsigned char> bytes{
        std::istreambuf_iterator<char>(input), {}};
    if (input.bad())
        throw std::runtime_error("Cannot read binary: " + binary.u8string());
    auto section = readSection(bytes, "fetor_debug");
    if (!section) return std::nullopt;
    return decode(*section);
}
}  // namespace fetor::inspect
