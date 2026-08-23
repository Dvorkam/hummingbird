#include "style/compute/apply/ApplyColorUtils.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/utils/ColorUtils.h"
#include "core/utils/StringUtils.h"

namespace Hummingbird::Css::Apply {

namespace {
struct VarExpression {
    std::string_view name;
    std::string_view fallback;
    bool has_fallback = false;
};

bool is_var_function(std::string_view value) {
    auto trimmed = Core::Utils::trim_ascii_whitespace(value);
    return trimmed.size() >= 5 && trimmed.starts_with("var(") && trimmed.ends_with(")");
}

std::optional<VarExpression> parse_var_expression(std::string_view value) {
    auto trimmed = Core::Utils::trim_ascii_whitespace(value);
    if (!is_var_function(trimmed)) {
        return std::nullopt;
    }
    trimmed.remove_prefix(4);
    trimmed.remove_suffix(1);
    if (trimmed.empty()) {
        return std::nullopt;
    }
    size_t comma = trimmed.find(',');
    if (comma == std::string_view::npos) {
        auto name = Core::Utils::trim_ascii_whitespace(trimmed);
        if (name.empty()) {
            return std::nullopt;
        }
        return VarExpression{name, {}, false};
    }
    auto name = Core::Utils::trim_ascii_whitespace(trimmed.substr(0, comma));
    auto fallback = Core::Utils::trim_ascii_whitespace(trimmed.substr(comma + 1));
    if (name.empty()) {
        return std::nullopt;
    }
    return VarExpression{name, fallback, !fallback.empty()};
}

std::optional<std::string_view> resolve_custom_property(const ComputedStyle& style, const ComputedStyle* parent_style,
                                                        std::string_view name) {
    if (name.empty()) {
        return std::nullopt;
    }
    // No `std::string` built to look one up: the table hashes transparently,
    // and this runs once per `var()` in the sheet.
    if (const auto* own = style.custom_properties.find(name)) {
        return *own;
    }
    if (parent_style) {
        if (const auto* inherited = parent_style->custom_properties.find(name)) {
            return *inherited;
        }
    }
    return std::nullopt;
}

}  // namespace

namespace {

// Resolves a var() chain, refusing to follow a cycle.
//
// `--a: var(--b); --b: var(--a)` is not exotic — theme layers and defaulting
// idioms produce it in real stylesheets, and a self-reference
// (`--x: var(--x, fallback)`) is one typo away in any of them. CSS says a
// custom property that references itself, directly or through a chain, is
// INVALID AT COMPUTED-VALUE TIME: the declaration behaves as if it were not
// there, which is what returning nullopt does here.
//
// Before this, the recursion had no cycle check and no depth limit. It cost the
// browser a hard STACK_OVERFLOW on en.wikipedia.org, silent until a crash
// handler was added to say so.
std::optional<std::string> resolve_var_text_guarded(const ComputedStyle& style, const ComputedStyle* parent_style,
                                                    std::string_view value, std::vector<std::string>& seen) {
    auto parsed = parse_var_expression(value);
    if (!parsed) {
        return std::nullopt;
    }
    // A name already on this chain closes a cycle. The list is tiny — real
    // chains are two or three deep — so a linear scan beats a set.
    if (std::find(seen.begin(), seen.end(), parsed->name) != seen.end()) {
        return std::nullopt;
    }
    seen.emplace_back(parsed->name);

    auto resolved = resolve_custom_property(style, parent_style, parsed->name);
    std::string_view candidate = resolved.has_value() ? *resolved : parsed->fallback;
    if (candidate.empty()) {
        return std::nullopt;
    }
    if (is_var_function(candidate)) {
        return resolve_var_text_guarded(style, parent_style, candidate, seen);
    }
    return std::string(candidate);
}

}  // namespace

std::optional<std::string> resolve_var_text(const ComputedStyle& style, const ComputedStyle* parent_style,
                                            std::string_view value) {
    std::vector<std::string> seen;
    return resolve_var_text_guarded(style, parent_style, value, seen);
}

std::optional<Color> resolve_var_color(const ComputedStyle& style, const ComputedStyle* parent_style,
                                       std::string_view value) {
    auto text = resolve_var_text(style, parent_style, value);
    if (!text) {
        return std::nullopt;
    }
    return Core::Utils::parse_html_color(*text);
}

}  // namespace Hummingbird::Css::Apply
