#pragma once

#include <string>
#include <vector>

#include "style/compute/Stylesheet.h"

namespace Hummingbird::Css {

std::string value_to_text(const Value& value);
std::string join_value_list(const std::vector<Value>& list);
// Rebuilds `var(--x[, fallback])` from a LOOSE token list ([var][--x][...]).
// Only font-family still reads a var that way; every other value list keeps
// each `var(...)` whole (see `Parser::parse_value_list`).
std::string build_var_expression(const std::vector<Value>& list);

}  // namespace Hummingbird::Css
