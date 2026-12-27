#pragma once

#include <optional>
#include <string_view>

#include "style/compute/apply/PropertyApplier.h"

namespace Hummingbird::Css::Apply {

// The `display` a keyword computes to, or nullopt for a keyword this engine
// does not support. The cascade asks before a declaration competes
// (`StyleEngine`'s `merge_declarations`) and the applier asks when it applies
// one; both read this one table.
std::optional<ComputedStyle::Display> display_keyword(std::string_view ident);
// `-webkit-box` and `-webkit-inline-box`, the 2009 box model's two keywords.
bool is_legacy_box_keyword(std::string_view ident);

bool apply_layout_property(Property property, const Value& value, ComputedStyle& style,
                           StyleDefaults::StyleOverrides& overrides, Context& context);

}  // namespace Hummingbird::Css::Apply
