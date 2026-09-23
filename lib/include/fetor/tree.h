#pragma once

#include <memory>
#include <string>
#include <vector>

namespace fetor {

struct Node {
    std::string kind;
    std::string value;
    std::vector<std::unique_ptr<Node>> children;
};

}  // namespace fetor
