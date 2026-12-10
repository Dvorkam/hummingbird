#include "style/compute/apply/ApplyColorUtils.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/utils/Log.h"
#include "core/utils/StringUtils.h"
#include "core/utils/WarnOnce.h"
#include "style/parser/CssValueUtils.h"
#include "style/types/NestingLimit.h"

namespace Hummingbird::Css::Apply {

namespace {

// Why a substitution failed matters, because the two failures recover
// differently. A reference that is merely INVALID (missing, malformed) lets the
// `var()` that asked for it fall back; a CYCLE does not, since every property
// on a cycle is invalid whatever fallbacks sit inside it
// (T-CSS-VAR-CYCLE-FALLBACK-1 keeps the use-site fallback for later).
//
// TOO DEEP is the third: the references or fallbacks nest past
// `kMaxNestingDepth`. It ends the whole substitution, fallbacks included. A
// fallback rescuing it would make the result depend on which level happened to
// hit the limit, and the limit is this engine's, not the author's.
enum class Outcome {
    Ok,
    Invalid,
    Cycle,
    TooDeep,
};

bool is_ident_char(char c) {
    const auto byte = static_cast<unsigned char>(c);
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
           byte >= 0x80;
}

// `var(` at `at`, as a function and not the tail of a longer name
// (`--my-var(` is not one).
bool starts_var_function(std::string_view text, size_t at) {
    if (at + 4 > text.size() || text[at + 3] != '(') {
        return false;
    }
    if (!Core::Utils::equals_ignore_case(text.substr(at, 3), "var")) {
        return false;
    }
    return at == 0 || !is_ident_char(text[at - 1]);
}

// The index just past a quoted string starting at `at` (or the end of `text`
// when it is unterminated). The raw text was rebuilt from tokens, so a quote
// always opens a string, and a `(`, `,` or `var(` inside one is just text.
size_t skip_string(std::string_view text, size_t at) {
    const char quote = text[at];
    size_t i = at + 1;
    while (i < text.size()) {
        if (text[i] == '\\') {
            i += 2;
            continue;
        }
        if (text[i] == quote) {
            return i + 1;
        }
        ++i;
    }
    return text.size();
}

// The `)` that closes the `(` at `open`, or npos. Nested groups and strings
// are stepped over.
size_t find_closing_paren(std::string_view text, size_t open) {
    int depth = 0;
    size_t i = open;
    while (i < text.size()) {
        const char c = text[i];
        if (c == '"' || c == '\'') {
            i = skip_string(text, i);
            continue;
        }
        if (c == '(') {
            ++depth;
        } else if (c == ')' && --depth == 0) {
            return i;
        }
        ++i;
    }
    return std::string_view::npos;
}

// The first comma not inside a nested group or a string: in
// `var(--a, rgb(0, 0, 0))` the fallback is everything after the first one.
size_t find_top_level_comma(std::string_view text) {
    int depth = 0;
    size_t i = 0;
    while (i < text.size()) {
        const char c = text[i];
        if (c == '"' || c == '\'') {
            i = skip_string(text, i);
            continue;
        }
        if (c == '(') {
            ++depth;
        } else if (c == ')') {
            --depth;
        } else if (c == ',' && depth == 0) {
            return i;
        }
        ++i;
    }
    return std::string_view::npos;
}

class Substituter {
public:
    Substituter(const ComputedStyle& style, const ComputedStyle* parent_style)
        : m_style(style), m_parent_style(parent_style) {}

    Outcome run(std::string_view text, std::string& out) {
        // One level per fallback entered and per custom property followed:
        // both come back here, and both are as deep as the page writes them.
        NestingGuard nesting(m_nesting_depth);
        if (nesting.too_deep()) {
            return Outcome::TooDeep;
        }
        size_t i = 0;
        while (i < text.size()) {
            const char c = text[i];
            if (c == '"' || c == '\'') {
                const size_t end = skip_string(text, i);
                out.append(text.substr(i, end - i));
                i = end;
                continue;
            }
            if (starts_var_function(text, i)) {
                const size_t open = i + 3;
                const size_t close = find_closing_paren(text, open);
                // An unclosed `var(` is closed by the end of the value, as
                // the tokenizer closes any block at end of input.
                const size_t end = close == std::string_view::npos ? text.size() : close;
                const Outcome outcome = substitute_reference(text.substr(open + 1, end - open - 1), out);
                if (outcome != Outcome::Ok) {
                    return outcome;
                }
                i = close == std::string_view::npos ? text.size() : close + 1;
                continue;
            }
            out.push_back(c);
            ++i;
        }
        return out.size() > kMaxSubstitutedLength ? Outcome::Invalid : Outcome::Ok;
    }

private:
    // `inner` is what sits between the parens of one `var()`.
    Outcome substitute_reference(std::string_view inner, std::string& out) {
        const size_t comma = find_top_level_comma(inner);
        const std::string_view name = Core::Utils::trim_ascii_whitespace(inner.substr(0, comma));
        if (name.size() < 3 || !name.starts_with("--")) {
            return Outcome::Invalid;
        }
        // A name already on this chain closes a cycle. Real chains are two or
        // three deep, so a linear scan beats a set. Before the guard existed,
        // a cycle on en.wikipedia.org overflowed the stack.
        if (std::find(m_chain.begin(), m_chain.end(), name) != m_chain.end()) {
            return Outcome::Cycle;
        }
        if (const Resolved* resolved = resolve_property(name)) {
            if (resolved->outcome == Outcome::Ok) {
                out += resolved->text;
                return out.size() > kMaxSubstitutedLength ? Outcome::Invalid : Outcome::Ok;
            }
            if (resolved->outcome == Outcome::Cycle || resolved->outcome == Outcome::TooDeep) {
                return resolved->outcome;
            }
            // Otherwise the custom property is itself invalid at computed-value
            // time, which a reference treats exactly like a missing one.
        }
        if (comma == std::string_view::npos) {
            return Outcome::Invalid;
        }
        // `var(--x,)` is valid and substitutes nothing.
        return run(Core::Utils::trim_ascii_whitespace(inner.substr(comma + 1)), out);
    }

    struct Resolved {
        Outcome outcome = Outcome::Invalid;
        std::string text;
    };

    // A custom property's substituted value, computed once per Substituter.
    //
    // Without this every reference recomputed it, and a fallback at each level
    // makes that exponential in TIME even though the length cap holds:
    // `--vN: var(--vN-1, 2px) var(--vN-1, 2px)` alternates between an
    // over-long (invalid) level and a short one built from fallbacks, while the
    // work doubles per level. Thirty levels took about ten minutes per element
    // (Euclid, S022#2).
    //
    // A name's outcome does not depend on the chain it was reached from: a
    // `Cycle` result means the name reaches a name on the chain, which reaches
    // it back, so the name is on a cycle and resolves to `Cycle` from anywhere.
    // nullptr when the property does not exist.
    const Resolved* resolve_property(std::string_view name) {
        if (const auto it = m_resolved.find(name); it != m_resolved.end()) {
            return &it->second;
        }
        const std::string* value = lookup(name);
        if (!value) {
            return nullptr;
        }
        m_chain.push_back(name);
        Resolved resolved;
        resolved.outcome = run(*value, resolved.text);
        m_chain.pop_back();
        if (resolved.outcome != Outcome::Ok) {
            resolved.text.clear();
        }
        if (resolved.outcome == Outcome::TooDeep) {
            // Not remembered under the name: unlike a cycle, this outcome
            // depends on how deep the name was reached from. It ends the whole
            // substitution, so nothing asks for the name again anyway.
            m_too_deep = std::move(resolved);
            return &m_too_deep;
        }
        return &m_resolved.insert_or_assign(name, std::move(resolved)).first->second;
    }

    // No `std::string` built to look a name up: the table hashes
    // transparently, and this runs once per `var()` per element.
    const std::string* lookup(std::string_view name) const {
        if (const std::string* own = m_style.custom_properties.find(name)) {
            return own;
        }
        return m_parent_style ? m_parent_style->custom_properties.find(name) : nullptr;
    }

    const ComputedStyle& m_style;
    const ComputedStyle* m_parent_style;
    std::vector<std::string_view> m_chain;
    int m_nesting_depth = 0;
    Resolved m_too_deep;
    // Keys view the names in the declaration text or the custom property
    // tables, both alive for the Substituter's lifetime.
    std::unordered_map<std::string_view, Resolved> m_resolved;
};

}  // namespace

std::optional<std::string> substitute_var_references(const ComputedStyle& style, const ComputedStyle* parent_style,
                                                     std::string_view text) {
    std::string out;
    Substituter substituter(style, parent_style);
    const Outcome outcome = substituter.run(text, out);
    if (outcome == Outcome::TooDeep) {
        // Said once per value, and for a bounded number of values: this runs
        // per element, and the text is the page's.
        constexpr size_t kMaxReported = 32;
        static Core::Utils::WarnOnce reported;
        const std::string quoted = excerpt_for_log(text);
        if (reported.seen().size() < kMaxReported && reported.should_log(quoted)) {
            HB_LOG_WARN("[style] var() nested deeper than "
                        << kMaxNestingDepth << " levels, value invalid at computed-value time: " << quoted);
        }
    }
    if (outcome != Outcome::Ok) {
        return std::nullopt;
    }
    return out;
}

}  // namespace Hummingbird::Css::Apply
