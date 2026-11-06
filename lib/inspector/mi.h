#pragma once

#include <optional>
#include <string>
#include <vector>

namespace fetor::mi {
struct Value {
    enum class Kind { Text, Tuple, List };
    Kind kind = Kind::Text;
    std::string name;
    std::string text;
    std::vector<Value> children;

    const Value* find(const std::string& key) const;
    std::string get(const std::string& key) const;
};

struct Record {
    char prefix = 0;
    std::string token;
    std::string kind;
    Value value;
};

// Non-MI lines from the transport return nullopt; malformed MI throws.
std::optional<Record> parse(const std::string& line);
std::string quote(const std::string& value);
}  // namespace fetor::mi
