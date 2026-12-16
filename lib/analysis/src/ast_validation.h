#pragma once

#include "fetor/source.h"

namespace fetor::detail {

bool validateAst(const SourceFile& file, std::vector<AnalysisError>& errors);

}  // namespace fetor::detail
