#pragma once

#include <algorithm>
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

enum class Unit {
    Px,
    Em,
    Rem,
    Percent,
    Unknown,
};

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
    };

    // A resolved additive calc() expression: an absolute px part plus a
    // percentage part (e.g. calc(100% - 20px) => {px:-20, percent:100}). Only the
    // subset px/% with +/- is supported; anything else fails to parse.
    struct Calc {
        float px = 0.0f;
        float percent = 0.0f;
        bool has_percent = false;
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

    static Value calc_value(Calc calc) {
        Value v;
        v.type = Type::Calc;
        v.calc = calc;
        return v;
    }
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
    };

    // A pseudo-class plus whatever parameterizes it. Before the structural
    // pseudo-classes there was nothing to carry, so the vector held bare enum
    // values; the functional forms are the reason it now holds a struct.
    struct Pseudo {
        PseudoClass type = PseudoClass::Hover;
        // Meaningful for the four Nth* forms only.
        NthPattern nth;
        // `:not()`'s argument list. Each entry is a compound selector, so
        // `:not(a.external)` is one entry with both a tag and a class.
        std::vector<SelectorPart> arguments;
    };

    std::string tag;
    std::string id;
    std::vector<std::string> classes;
    std::vector<Pseudo> pseudo_classes;

    int specificity() const {
        int spec = 0;
        if (!id.empty()) spec += 100;
        spec += static_cast<int>(classes.size()) * 10;
        for (const auto& pseudo : pseudo_classes) {
            // `:not()` contributes the specificity of its ARGUMENT and none of
            // its own (Selectors 3 §9), so `:not(#a)` weighs as much as `#a`
            // while `:not(p)` weighs almost nothing. Treating it as a plain
            // pseudo-class would let `li:not(p)` outrank `li#x`.
            if (pseudo.type == PseudoClass::Not) {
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
    enum class Combinator {
        Descendant,
        Child,
        NextSibling,        // '+'
        SubsequentSibling,  // '~'
    };

    std::vector<SelectorPart> parts;
    std::vector<Combinator> combinators;
    // False when the selector contains something this engine cannot faithfully
    // evaluate (an unknown pseudo-class, a pseudo-element, a functional pseudo).
    // CSS requires such a rule to match NOTHING; before story 10.5.1 the unknown
    // part was silently discarded and the rest of the compound kept, so the rule
    // matched MORE than the author wrote — `div:first-child` styled every div.
    bool valid = true;

    int specificity() const {
        int spec = 0;
        for (const auto& part : parts) {
            spec += part.specificity();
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

// Width/height constraints from a parsed @media prelude (px only). Absent
// fields are unconstrained. Rules without a condition always apply.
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
