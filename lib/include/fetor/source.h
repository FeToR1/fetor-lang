#pragma once

#include <memory>
#include <string>

#include "fetor/tree.h"

namespace fetor {

struct SourceFile {
    std::string name;
    std::unique_ptr<Program> tree;
};

struct AnalysisError {
    std::string sourceName;
    SourceLocation location;
    std::string message;
};

}  // namespace fetor
