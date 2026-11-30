#include "mi.h"

#include <cctype>
#include <stdexcept>

namespace fetor::mi {
namespace {
class Parser {
   public:
    explicit Parser(const std::string& input) : input_(input) {}
    Record record() {
        Record result;
        while (position_ < input_.size() && std::isdigit(peek()))
            result.token += input_[position_++];
        result.prefix = take();
        if (result.prefix == '~' || result.prefix == '@' ||
            result.prefix == '&') {
            result.value.text = string();
        } else {
            result.kind = name();
            result.value.kind = Value::Kind::Tuple;
            while (accept(',')) result.value.children.push_back(element(0));
        }
        spaces();
        if (position_ != input_.size()) fail();
        return result;
    }

   private:
    const std::string& input_;
    std::size_t position_ = 0;

    [[noreturn]] void fail() const {
        throw std::runtime_error("Malformed MI reply at column " +
                                 std::to_string(position_));
    }
    unsigned char peek() const {
        return position_ < input_.size()
                   ? static_cast<unsigned char>(input_[position_])
                   : 0;
    }
    char take() {
        if (position_ == input_.size()) fail();
        return input_[position_++];
    }
    void spaces() {
        while (position_ < input_.size() &&
               (peek() == ' ' || peek() == '\t' || peek() == '\r'))
            ++position_;
    }
    bool accept(char character) {
        spaces();
        if (peek() != character) return false;
        ++position_;
        return true;
    }
    std::string name() {
        const auto begin = position_;
        while (position_ < input_.size() &&
               (std::isalnum(peek()) || peek() == '_' || peek() == '-'))
            ++position_;
        if (begin == position_) fail();
        return input_.substr(begin, position_ - begin);
    }
    std::string string() {
        spaces();
        if (take() != '"') fail();
        std::string result;
        while (position_ < input_.size()) {
            const auto character = take();
            if (character == '"') return result;
            if (character != '\\') {
                result += character;
                continue;
            }
            const auto escaped = take();
            switch (escaped) {
                case 'n':
                    result += '\n';
                    break;
                case 'r':
                    result += '\r';
                    break;
                case 't':
                    result += '\t';
                    break;
                case 'b':
                    result += '\b';
                    break;
                case 'f':
                    result += '\f';
                    break;
                case 'v':
                    result += '\v';
                    break;
                case 'a':
                    result += '\a';
                    break;
                case '\\':
                case '"':
                    result += escaped;
                    break;
                default: {
                    if (escaped < '0' || escaped > '7') fail();
                    unsigned value = escaped - '0';
                    for (unsigned i = 1;
                         i < 3 && peek() >= '0' && peek() <= '7'; ++i)
                        value = value * 8 + (take() - '0');
                    if (value > 255) fail();
                    result += static_cast<char>(value);
                }
            }
        }
        fail();
    }
    Value element(unsigned depth) {
        if (depth > 64) fail();
        spaces();
        Value result;
        const auto start = position_;
        if (std::isalpha(peek()) || peek() == '_') {
            const auto key = name();
            if (accept('='))
                result.name = key;
            else
                position_ = start;
        }
        if (peek() == '"') {
            result.text = string();
        } else if (peek() == '{' || peek() == '[') {
            const auto opening = take();
            const auto closing = opening == '{' ? '}' : ']';
            result.kind =
                opening == '{' ? Value::Kind::Tuple : Value::Kind::List;
            if (!accept(closing)) {
                result.children.push_back(element(depth + 1));
                while (accept(','))
                    result.children.push_back(element(depth + 1));
                if (!accept(closing)) fail();
            }
        } else {
            fail();
        }
        return result;
    }
};
}  // namespace

const Value* Value::find(const std::string& key) const {
    for (const auto& child : children)
        if (child.name == key) return &child;
    return nullptr;
}

std::string Value::get(const std::string& key) const {
    const auto* value = find(key);
    return value ? value->text : std::string{};
}

std::optional<Record> parse(const std::string& line) {
    if (line == "(gdb)" || line == "(gdb) ") {
        Record prompt;
        prompt.prefix = '>';
        return prompt;
    }
    const auto position = line.find_first_not_of("0123456789");
    if (position == std::string::npos ||
        std::string("^*+=~@&").find(line[position]) == std::string::npos)
        return std::nullopt;
    return Parser(line).record();
}

std::string quote(const std::string& value) {
    std::string result = "\"";
    for (const unsigned char byte : value) {
        if (byte == '\\' || byte == '"') result += '\\';
        if (byte == '\n')
            result += "\\n";
        else if (byte == '\r')
            result += "\\r";
        else if (byte == '\t')
            result += "\\t";
        else if (byte < 32 || byte == 127) {
            result += '\\';
            result += static_cast<char>('0' + ((byte >> 6) & 7));
            result += static_cast<char>('0' + ((byte >> 3) & 7));
            result += static_cast<char>('0' + (byte & 7));
        } else
            result += static_cast<char>(byte);
    }
    return result + '"';
}
}  // namespace fetor::mi
