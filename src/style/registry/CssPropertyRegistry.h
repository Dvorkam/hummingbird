#pragma once

#include <optional>
#include <span>
#include <string_view>

#include "style/registry/CssPropertyList.h"

namespace Hummingbird::Css::PropertyRegistry {

struct PropertyEntry {
    std::string_view name;
    Property property;
};

Property parse_property_name(std::string_view name);
bool is_supported_property(std::string_view name);

// True for a property name carrying a browser vendor prefix (`-webkit-`, `-moz-`,
// `-ms-`, `-o-`, `-khtml-`). Used by the parser to silently drop unrecognized prefixed
// properties (T-CSS-COMPAT-ALIAS-1): they are non-standard, so warning about them
// is pure noise, while unknown *standard* properties still warn.
bool is_vendor_prefixed_name(std::string_view name);

// The keyword translation for the `-webkit-box-*` properties the Compatibility
// Standard maps onto flex properties (§3.4.4): `-webkit-box-orient: vertical`
// is `flex-direction: column`. They are registered as aliases of the target in
// `CssPropertyList.inl`, so the pair shares one cascade slot; this is the half
// an alias cannot express, a value spelled differently.
//
// `has_legacy_keywords(name)` says whether `name` is such a property at all;
// `legacy_keyword` returns the standard keyword, or nullopt for a keyword the
// legacy property does not have, which makes the declaration invalid.
bool has_legacy_keywords(std::string_view property_name);
std::optional<std::string_view> legacy_keyword(std::string_view property_name, std::string_view keyword);
std::span<const PropertyEntry> entries();
std::string_view canonical_property_name(Property property);
ParserHook parser_hook(Property property);
ApplyHook applier_hook(Property property);

}  // namespace Hummingbird::Css::PropertyRegistry
