#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "style/types/ComputedStyle.h"

namespace Hummingbird::Css::Apply {

// `var()` substitution (css-variables-1 §3) over a declaration's raw value
// text: every `var(--name[, fallback])` is replaced by the custom property's
// value as seen from `style` (then `parent_style`), or by its fallback when the
// property is missing or itself invalid. Custom property values that hold
// `var()` are substituted the same way, recursively.
//
// nullopt means the value is INVALID AT COMPUTED-VALUE TIME: a reference
// with no value and no fallback, a malformed `var()`, a dependency cycle
// (`--a: var(--b); --b: var(--a)`; a cycle is not rescued by an inner
// fallback, T-CSS-VAR-CYCLE-FALLBACK-1), a result over
// `kMaxSubstitutedLength`, or references and fallbacks nested deeper than
// `kMaxNestingDepth` (`style/types/NestingLimit.h`; warned about, and not
// rescued by a fallback either).
//
// (Kept in this file for history: substitution grew out of the colour
// resolver that used to be its only caller.)
std::optional<std::string> substitute_var_references(const ComputedStyle& style, const ComputedStyle* parent_style,
                                                     std::string_view text);

// A substitution larger than this is refused. Custom properties may reference
// each other several times each, so a short sheet can describe an
// exponentially long value (`--b: var(--a) var(--a)`, `--c: var(--b)
// var(--b)`, ...); browsers cap it for the same reason.
inline constexpr size_t kMaxSubstitutedLength = 64 * 1024;

}  // namespace Hummingbird::Css::Apply
