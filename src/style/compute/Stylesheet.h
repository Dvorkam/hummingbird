#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "core/GraphicsTypes.h"
#include "style/selector/NthPattern.h"

namespace Hummingbird::Css {

enum class Property {
    Unknown,
    Custom,
#define HB_CSS_PROPERTY(property_id, name_id, css_name, canonical_name, parser_hook, applier_hook, flags) property_id,
#define HB_CSS_PROPERTY_ALIAS(property_id, name_id, css_name, canonical_name, parser_hook, applier_hook, flags)
#include "style/registry/CssPropertyList.inl"
#undef HB_CSS_PROPERTY_ALIAS
#undef HB_CSS_PROPERTY
};

// Every unit a dimension may carry. Turning a length unit into px is
// `StyleValueUtils::length_to_px`, and only there.
//
// `Other` is a valid CSS unit that is not a length (an angle, a time, a
// frequency, a resolution, `fr`): such a declaration is kept, because it is
// valid and must still win the cascade, and length appliers ignore it as they
// always did. `Unknown` is everything else: a unit that is not CSS at all
// (`10qq`), or a length unit this engine cannot resolve (`ex`, `ch`, `cqw`).
// A declaration carrying one is DROPPED at parse time (T-CSS-VIEWPORT-UNITS-1),
// so the valid declaration before it applies, and no applier ever sees one.
enum class Unit {
    Px,
    Em,
    Rem,
    // Viewport-percentage lengths (css-values-4 §6.1.2): 1vw is 1% of the
    // viewport's width. Absolute at computed-value time, so they resolve in the
    // cascade like `rem`, and a viewport resize has to restyle.
    Vw,
    Vh,
    Vmin,
    Vmax,
    // The physical units (css-values-4 §6.2): fixed multiples of the px.
    Cm,
    Mm,
    Q,
    In,
    Pt,
    Pc,
    Percent,
    Other,
    Unknown,
};
inline constexpr std::size_t kUnitCount = static_cast<std::size_t>(Unit::Unknown) + 1;

struct Length {
    float value = 0.0f;
    Unit unit = Unit::Unknown;
};

struct Value {
    enum class Type {
        Identifier,
        Length,
        Color,
        Url,
        Number,
        Shadow,
        Clip,
        Calc,
        // A value that contains `var()` (css-variables-1 §3, "pending
        // substitution"). `ident` is the declaration's raw value text and
        // `substitution_source` the property it was written for: the property
        // itself, or the SHORTHAND it belongs to when this is one of a
        // shorthand's longhands. Nothing about it can be validated before the
        // cascade, so the parser keeps the text and StyleEngine substitutes the
        // custom properties into it and parses the result as
        // `<substitution_source>: <text>`, which is what the spec describes.
        PendingSubstitution,
    };

    // An additive calc() expression: an absolute px part, a percentage part
    // (e.g. calc(100% - 20px) => {px:-20, percent:100}) and the terms whose px
    // value only the cascade knows (em, rem, vw, vh, vmin, vmax), summed per
    // unit in `relative` and folded into px by `StyleValueUtils::calc_px` when
    // the value is applied. Only + and - are supported; `*`, `/` and nested
    // groups fail to parse, and such a declaration is dropped.
    struct Calc {
        float px = 0.0f;
        float percent = 0.0f;
        bool has_percent = false;
        std::array<float, kUnitCount> relative{};
    };

    struct Shadow {
        Length offset_x;
        Length offset_y;
        Length blur;
        Color color{0, 0, 0, 255};
    };

    // Legacy `clip: rect(top, right, bottom, left)`. Each edge is a length
    // offset from the box's top-left, or nullopt for `auto` (the box edge).
    struct Clip {
        std::optional<Length> top;
        std::optional<Length> right;
        std::optional<Length> bottom;
        std::optional<Length> left;
    };

    Type type = Type::Identifier;
    std::string ident;
    Length length;
    Color color{0, 0, 0, 255};
    float number = 0.0f;
    Shadow shadow;
    Clip clip;
    Calc calc;
    Property substitution_source = Property::Unknown;

    static Value identifier(std::string text) {
        Value v;
        v.type = Type::Identifier;
        v.ident = std::move(text);
        return v;
    }

    static Value length_value(float value, Unit unit) {
        Value v;
        v.type = Type::Length;
        v.length = {value, unit};
        return v;
    }

    static Value color_value(Color color) {
        Value v;
        v.type = Type::Color;
        v.color = color;
        return v;
    }

    static Value url_value(std::string text) {
        Value v;
        v.type = Type::Url;
        v.ident = std::move(text);
        return v;
    }

    static Value number_value(float value) {
        Value v;
        v.type = Type::Number;
        v.number = value;
        return v;
    }

    static Value shadow_value(Shadow shadow) {
        Value v;
        v.type = Type::Shadow;
        v.shadow = shadow;
        return v;
    }

    static Value clip_value(Clip clip) {
        Value v;
        v.type = Type::Clip;
        v.clip = clip;
        return v;
    }

    static Value pending_substitution(Property source, std::string text) {
        Value v;
        v.type = Type::PendingSubstitution;
        v.ident = std::move(text);
        v.substitution_source = source;
        return v;
    }

    static Value calc_value(Calc calc) {
        Value v;
        v.type = Type::Calc;
        v.calc = calc;
        return v;
    }
};

// How one compound selector relates to the one before it.
//
// Hoisted out of `Selector` (which still names it, so every existing use reads
// the same) because `:has()` needs it too: its argument is a RELATIVE selector,
// and `:has(> .x)` differs from `:has(.x)` by exactly this. One enum rather than
// a second copy inside `SelectorPart`.
// The pseudo-elements a selector can end in that this engine generates boxes
// for (T-CSS-GENERATED-CONTENT-1, geometry slice). Every other pseudo-element
// still makes its selector invalid, so its rule is dropped and logged.
enum class PseudoElement { None, Before, After };

enum class SelectorCombinator {
    Descendant,
    Child,
    NextSibling,        // '+'
    SubsequentSibling,  // '~'
};

struct SelectorPart {
    enum class PseudoClass {
        Hover,
        Active,
        Focus,
        Visited,
        // An unvisited hyperlink: an element with an `href` that has not been
        // followed. The companion to `:visited`, and the reason it matters is
        // that `a:link { text-decoration: none }` is how essentially every site
        // turns the user-agent underline off. Without it that rule is dropped
        // (story 10.5.1 correctly discards rules it cannot evaluate) and every
        // link on the page gains an underline the author removed.
        Link,
        // Matches the document element. Implemented on purpose since story
        // 10.5.1 — it previously "worked" only because a selector starting with
        // ':' fell through the parser's recovery path and the remainder parsed
        // as a TAG selector named `root`, which happened to be the name of the
        // HTML parser's synthetic wrapper element.
        Root,

        // --- structural (T-CSS-STRUCTURAL-PSEUDO-1) ---
        //
        // Four positional forms, each carrying an `nth` pattern, because the
        // named ones ARE the functional one with a fixed argument:
        // `:first-child` is `:nth-child(1)` and `:last-of-type` is
        // `:nth-last-of-type(1)`. Writing them as one matcher parameterized by
        // (count from which end, restricted to the type or not) is not a
        // generalization for its own sake — it is the shape the spec defines
        // them in, and collapsing it would mean four near-copies of the same
        // sibling walk.
        NthChild,
        NthLastChild,
        NthOfType,
        NthLastOfType,
        // `:only-child` / `:only-of-type` are the one shape that is NOT an
        // An+B pattern: they are first AND last simultaneously, which no single
        // pattern expresses.
        OnlyChild,
        OnlyOfType,
        // Negation. Matches when NONE of its arguments match — the argument is
        // a list (`:not(.a, .b)`, Selectors 4) because a single-argument list
        // is the same code with one entry.
        Not,

        // The RELATIONAL pseudo-class: matches an element that contains (or is
        // followed by) something matching its argument.
        //
        // Different in kind from everything above it, and that is the whole
        // difficulty: every other pseudo-class asks about the element itself or
        // its position among siblings, so an element's style depends only on it
        // and its ancestors. `:has()` makes an ancestor's style depend on its
        // DESCENDANTS. That is sound here only because a restyle re-applies the
        // whole sheet over the whole document; the day anything restyles a
        // subtree in isolation, this is the rule that breaks it
        // (T-CSS-HAS-SELECTOR-1).
        Has,

        // A checked checkbox or radio. Modelled on the `checked` ATTRIBUTE,
        // which is where this engine already keeps the state: the input painter
        // reads it, and the script host sets and clears it. `:checked` is what
        // makes `:has()` useful rather than decorative — the CSS-only
        // disclosure that motivated the relational selector is
        // `.panel:has(> input:checked)`, and half of it is no help.
        Checked,
    };

    // A pseudo-class plus whatever parameterizes it. Before the structural
    // pseudo-classes there was nothing to carry, so the vector held bare enum
    // values; the functional forms are the reason it now holds a struct.
    struct Pseudo {
        PseudoClass type = PseudoClass::Hover;
        // Meaningful for the four Nth* forms only.
        NthPattern nth;
        // The argument list of `:not()` or `:has()`. Each entry is a compound
        // selector, so `:not(a.external)` is one entry with both a tag and a
        // class, and a list is an OR (`:has(.a, .b)` matches either).
        std::vector<SelectorPart> arguments;
        // For `:has()`, how each argument relates to the subject: `:has(> .x)`
        // is a child, `:has(.x)` a descendant. Parallel to `arguments` and
        // empty for every other pseudo-class, which has no relationship to
        // describe.
        std::vector<SelectorCombinator> argument_combinators;
    };

    // An attribute selector (Selectors 4 §6, T-CSS-ATTRIBUTE-SELECTORS-1):
    // `[name]`, or `[name <op> value]` with an optional `i`/`s` flag.
    struct Attribute {
        enum class Match {
            Exists,     // [a]
            Equals,     // [a=v]
            Includes,   // [a~=v]  v is one of a whitespace-separated list
            DashMatch,  // [a|=v]  v exactly, or v followed by '-'
            Prefix,     // [a^=v]
            Suffix,     // [a$=v]
            Substring,  // [a*=v]
        };
        // Lowercased: HTML attribute names are ASCII case-insensitive and the
        // DOM stores them lowercased.
        std::string name;
        std::string value;
        Match match = Match::Exists;
        // The `i` flag (and then `value` is stored lowercased). Values
        // otherwise compare case-sensitively, including
        // the attributes HTML lists as case-insensitive (`type`, `dir`, ...),
        // which is a known gap rather than an oversight.
        bool case_insensitive = false;
    };

    std::string tag;
    std::string id;
    std::vector<std::string> classes;
    std::vector<Attribute> attributes;
    std::vector<Pseudo> pseudo_classes;

    int specificity() const {
        int spec = 0;
        if (!id.empty()) spec += 100;
        // An attribute selector weighs as a class (Selectors 4 §17).
        spec += static_cast<int>(classes.size() + attributes.size()) * 10;
        for (const auto& pseudo : pseudo_classes) {
            // `:not()` and `:has()` both contribute the specificity of their
            // most specific ARGUMENT and none of their own (Selectors 4 §17), so
            // `:not(#a)` weighs as much as `#a` while `:not(p)` weighs almost
            // nothing. Treating either as a plain pseudo-class would let
            // `li:not(p)` outrank `li#x`.
            if (pseudo.type == PseudoClass::Not || pseudo.type == PseudoClass::Has) {
                int widest = 0;
                for (const auto& argument : pseudo.arguments) {
                    widest = std::max(widest, argument.specificity());
                }
                spec += widest;
                continue;
            }
            spec += 10;
        }
        if (!tag.empty() && tag != "*") spec += 1;
        return spec;
    }
};

struct Selector {
    // Named here as well, so every `Selector::Combinator` still reads.
    using Combinator = SelectorCombinator;

    std::vector<SelectorPart> parts;
    std::vector<Combinator> combinators;
    // False when the selector contains something this engine cannot faithfully
    // evaluate (an unknown pseudo-class, a pseudo-element, a functional pseudo).
    // CSS requires such a rule to match NOTHING; before story 10.5.1 the unknown
    // part was silently discarded and the rest of the compound kept, so the rule
    // matched MORE than the author wrote — `div:first-child` styled every div.
    bool valid = true;
    // `::before` / `::after` (or the legacy `:before` / `:after`) ending the
    // selector. Such a selector never matches an ELEMENT (`matches_selector`
    // says no, so `querySelector("p::before")` finds nothing); the cascade asks
    // `matches_originating_element` instead, and the declarations style the
    // pseudo-element generated inside the element the parts matched.
    PseudoElement pseudo_element = PseudoElement::None;

    int specificity() const {
        int spec = 0;
        for (const auto& part : parts) {
            spec += part.specificity();
        }
        // A pseudo-element weighs as a type selector (Selectors 4 §17).
        if (pseudo_element != PseudoElement::None) {
            spec += 1;
        }
        return spec;
    }
};

struct Declaration {
    Property property = Property::Unknown;
    std::string custom_property;
    Value value;
    bool important = false;
};

// Width/height constraints from a parsed @media prelude, in px (em and rem are
// converted at parse time). Absent fields are unconstrained. Rules without a
// condition always apply.
struct MediaCondition {
    std::optional<float> min_width;
    std::optional<float> max_width;
    std::optional<float> min_height;
    std::optional<float> max_height;
};

// Viewport context media conditions are evaluated against. The zero default
// means "no viewport known": conditioned rules with min-* requirements fail,
// which matches the previous behavior of skipping @media blocks entirely.
struct MediaContext {
    float viewport_width = 0.0f;
    float viewport_height = 0.0f;
};

inline bool media_condition_matches(const MediaCondition& condition, const MediaContext& context) {
    if (condition.min_width && context.viewport_width < *condition.min_width) return false;
    if (condition.max_width && context.viewport_width > *condition.max_width) return false;
    if (condition.min_height && context.viewport_height < *condition.min_height) return false;
    if (condition.max_height && context.viewport_height > *condition.max_height) return false;
    return true;
}

struct Rule {
    std::vector<Selector> selectors;
    std::vector<Declaration> declarations;
    std::optional<MediaCondition> media;
};

// One `src` entry of an @font-face rule: a url plus an optional lowercased
// format hint ("truetype", "opentype", "woff", "woff2", ...). The format is
// taken from an explicit `format(...)` when present, otherwise inferred from
// the url's file extension.
struct FontFaceSource {
    std::string url;
    std::string format;
};

// A parsed @font-face rule. `family` is normalized (lowercased, unquoted) to
// match how font-family names are compared during font resolution.
struct FontFaceRule {
    std::string family;
    std::vector<FontFaceSource> sources;
};

struct Stylesheet {
    std::vector<Rule> rules;
    std::unordered_set<std::string> unknown_properties;
    std::vector<FontFaceRule> font_faces;
};

}  // namespace Hummingbird::Css
