#pragma once

#include <stddef.h>

#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "core/utils/WarnOnce.h"
#include "style/compute/Stylesheet.h"
#include "style/parser/CssTokenizer.h"
#include "style/registry/CssPropertyRegistry.h"

namespace Hummingbird::Css {

// The properties a declaration of `property` can set: its longhands for a
// shorthand this parser expands (`margin` -> the four `margin-*`), the property
// itself otherwise. A declaration holding `var()` is emitted once per entry, as
// a pending-substitution value, so that it competes in the cascade under
// exactly the keys its expansion would have used.
std::vector<Property> substitution_targets(Property property);

class Parser {
public:
    explicit Parser(std::string_view input);
    Stylesheet parse();

    // A bare declaration list with no selector and no braces — the contents of a
    // `style="..."` attribute. Same grammar as a rule body, so it goes through
    // the same code: an inline `background: url(x) no-repeat` has to mean what it
    // means in a stylesheet, and a second implementation would drift.
    std::vector<Declaration> parse_declaration_block();

private:
    const Token& peek() const;
    const Token& advance();
    bool match(TokenType type);
    bool eof() const;

    void skip_whitespace_tokens();
    Selector parse_selector();
    SelectorPart parse_simple_selector(bool& valid);
    bool parse_functional_pseudo(const std::string& name, SelectorPart& part);
    bool parse_not_argument(std::vector<SelectorPart>& out);
    bool parse_has_argument(std::vector<SelectorPart>& out, std::vector<SelectorCombinator>& combinators);
    // `[name]` / `[name <op> value <flag>?]` with the cursor on the '['. Returns
    // nullopt, cursor anywhere inside the group, for anything not understood.
    std::optional<SelectorPart::Attribute> parse_attribute_selector();
    std::string read_parenthesized_text();
    std::vector<Selector> parse_selectors();
    Property parse_property();
    Value parse_value();
    std::vector<Value> parse_value_list(bool* important = nullptr);
    bool consume_important_flag();
    std::vector<Declaration> parse_declarations();
    Property parse_property_name(std::string_view name) const;
    Value parse_hash_value();
    Value parse_identifier_value();
    std::optional<Color> parse_color_function();
    std::optional<Value::Calc> parse_calc();
    Value parse_number_value();
    std::string parse_font_family_list(bool* important = nullptr);
    // Grid values are captured as a canonical whitespace-separated string (with
    // repeat() expanded and units normalized) that the apply hook re-parses into
    // ComputedStyle grid structures, so Value/Stylesheet stay grid-agnostic.
    //
    // `invalid` is set when the value is one this engine cannot represent (an
    // unknown length unit, a repeat() it cannot expand); the declaration is
    // then dropped and named.
    std::string parse_grid_track_list_text(bool& invalid, bool* important = nullptr);
    std::string parse_grid_placement_text(bool* important = nullptr);
    std::string parse_gap_text(bool& invalid, bool* important = nullptr);
    // Grammars that need the raw token stream rather than a parsed value list
    // (font-family's comma list, the grid trio). Returns true when consumed.
    bool consume_content_declaration(Property property, std::vector<Declaration>& decls);
    bool consume_raw_value_declaration(PropertyRegistry::ParserHook hook, Property property,
                                       std::vector<Declaration>& decls);
    bool consume_custom_property_declaration(std::string_view property_name, std::vector<Declaration>& decls);
    // Reports selector syntax the engine cannot evaluate (deduped).
    void note_unsupported_selector(std::string_view text);
    static std::string describe_selector_context(const SelectorPart& part, std::string_view unsupported);
    std::string source_between(size_t from, size_t to) const;
    std::string read_one_grid_track(bool& invalid, std::string* minmax_min = nullptr);
    // Steps over a balanced (...) group the cursor is sitting on.
    void skip_parenthesized_group();
    // The rest of a declaration's value as source text (to its `;` or `}`),
    // `!important` removed. Custom properties and pending-substitution values.
    std::string read_raw_value_text(bool* important = nullptr);
    // True when the value the cursor is on contains a `var()` before its end.
    bool value_references_var() const;
    bool consume_pending_substitution_declaration(Property property, std::string_view property_name,
                                                  std::vector<Declaration>& decls);
    void report_unknown_property(std::string_view property_name);
    bool consume_declaration(std::vector<Declaration>& decls);
    bool drops_unusable_value(std::string_view property_name, const std::vector<Value>& values, size_t value_start,
                              size_t value_end);
    bool drops_unknown_legacy_keyword(std::string_view property_name, std::vector<Value>& values, size_t value_start,
                                      size_t value_end);
    bool drops_unknown_color(Property property, std::string_view property_name, std::vector<Value>& values,
                             size_t value_start, size_t value_end);
    void handle_at_rule(Stylesheet& sheet, const std::optional<MediaCondition>& enclosing_media);
    void parse_font_face(Stylesheet& sheet);
    // Drops the rest of the current rule: prelude, then its block or `;`.
    void skip_rule_remainder();
    // Steps over a balanced {...} block the cursor is sitting on.
    void skip_braced_block();
    std::optional<MediaCondition> parse_media_prelude();
    bool parse_one_rule(Stylesheet& sheet, const std::optional<MediaCondition>& media);

    std::string m_buffer;
    // The tokens AND the storage escaped lexemes point into — see `TokenStream`.
    // Kept as one member so the two cannot be separated by accident.
    TokenStream m_stream;
    size_t m_pos = 0;
    // Levels of nesting the parse is inside right now, whatever kind: a
    // selector in `:not()`, a track in `minmax()`, a rule in `@media`. Every
    // function here that calls itself takes a `NestingGuard` on it
    // (`style/types/NestingLimit.h`).
    int m_nesting_depth = 0;
    // Set while a `:has()` argument is being parsed: `:has()` may not nest
    // (Selectors 4 §4.5), at any depth of the argument — `:has(:not(:has()))`
    // is as invalid as `:has(:has())` — and the whole selector is dropped.
    bool m_inside_has = false;
    // Set while the argument of `:not()` or `:has()` is being parsed: a
    // selector inside a selector, where `::before` / `::after` may not appear.
    bool m_inside_pseudo_argument = false;
    // The `::before` / `::after` of the selector being parsed, recorded by
    // `parse_simple_selector` and moved onto the `Selector` by `parse_selector`,
    // which is also where "a pseudo-element must come last" is enforced.
    PseudoElement m_pseudo_element = PseudoElement::None;
    Core::Utils::WarnOnce m_unknown_properties;
    Core::Utils::WarnOnce m_unsupported_selectors;
    Core::Utils::WarnOnce m_unsupported_values;
};

}  // namespace Hummingbird::Css
