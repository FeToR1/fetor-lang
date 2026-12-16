#pragma once

#include <unordered_set>

#include "fetor/tree.h"

namespace fetor::detail {

inline bool defaultMatchesType(const Parameter& parameter) {
    if (!parameter.defaultValue) return true;
    const Type actual{parameter.defaultValue->type};
    return actual == parameter.type ||
           (actual.isIntegerScalar() && parameter.type.isIntegerScalar());
}

template <typename Reject>
void checkParameterList(const std::vector<Parameter>& parameters,
                        Reject&& reject) {
    std::unordered_set<std::string> names;
    bool optional = false;
    for (const auto& parameter : parameters) {
        if (parameter.defaultValue)
            optional = true;
        else if (optional)
            reject(parameter.location,
                   "A required parameter cannot follow a default value");
        if (!names.insert(parameter.name).second)
            reject(parameter.location,
                   "Duplicate parameter name '" + parameter.name + "'");
    }
}

}  // namespace fetor::detail
