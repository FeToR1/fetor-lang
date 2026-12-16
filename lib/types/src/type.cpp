#include "fetor/type.h"

#include <algorithm>
#include <tuple>

namespace fetor {

Type Type::withOuterArrays(const std::vector<std::size_t>& ranks) const {
    if (std::find(ranks.begin(), ranks.end(), 0) != ranks.end())
        throw std::invalid_argument("An array rank must be positive");
    if (!ranks.empty() && (std::holds_alternative<TypeKind>(base_) &&
                           (std::get<TypeKind>(base_) == TypeKind::Undefined ||
                            std::get<TypeKind>(base_) == TypeKind::Void)))
        throw std::invalid_argument("An array needs a value type");
    auto result = *this;
    result.arrayRanks_.insert(result.arrayRanks_.end(), ranks.begin(),
                              ranks.end());
    return result;
}

std::size_t Type::outerRank() const {
    if (!isArray()) throw std::logic_error("Expected an array type");
    return arrayRanks_.back();
}

Type Type::elementType() const {
    if (!isArray()) throw std::logic_error("Expected an array type");
    auto result = *this;
    result.arrayRanks_.pop_back();
    return result;
}

bool Type::operator==(const Type& other) const {
    return base_ == other.base_ && arguments_ == other.arguments_ &&
           arrayRanks_ == other.arrayRanks_;
}

bool Type::operator<(const Type& other) const {
    return std::tie(base_, arguments_, arrayRanks_) <
           std::tie(other.base_, other.arguments_, other.arrayRanks_);
}

std::string Type::toString() const {
    const auto* name = customName();
    std::string result = name ? *name : spelling(std::get<TypeKind>(base_));
    if (!arguments_.empty()) {
        result += '{';
        for (std::size_t i = 0; i < arguments_.size(); ++i) {
            if (i) result += ", ";
            result += arguments_[i].toString();
        }
        result += '}';
    }
    for (const auto rank : arrayRanks_)
        result += '(' + std::string(rank - 1, ',') + ')';
    return result;
}

}  // namespace fetor
