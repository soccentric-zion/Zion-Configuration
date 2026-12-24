// YAML read as JSON: plain scalars get their core-schema type, quoted scalars
// stay strings.
#pragma once
#include <string>

#include "wc/json_util.h"

namespace wc {

// Throws JsonError.
Json yaml_to_json(const std::string& text);

}  // namespace wc
