#include "style/compute/StyleEngine.h"

#include <stddef.h>

#include <algorithm>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "core/ArenaAllocator.h"
#include "core/GraphicsTypes.h"
#include "core/dom/Element.h"
#include "core/dom/Node.h"
#include "core/utils/StringUtils.h"
#include "core/utils/Timing.h"
#include "html/HtmlAttributeNames.h"
#include "html/HtmlTagMetadata.h"
#include "html/HtmlTagNames.h"
#include "style/compute/StyleDefaults.h"
#include "style/compute/StyleValueUtils.h"
#include "style/compute/Stylesheet.h"
#include "style/compute/apply/ApplyColorUtils.h"
#include "style/compute/apply/ApplyLayout.h"
#include "style/compute/apply/PropertyApplier.h"
#include "style/parser/CssParser.h"
#include "style/registry/CssPropertyRegistry.h"
#include "style/registry/CssValueNames.h"
#include "style/selector/SelectorMatcher.h"
#include "style/types/ComputedStyle.h"
#include "style/types/UnsupportedDisplay.h"

namespace Hummingbird::Css {

namespace {

struct MatchedProperty {
    int specificity;
    size_t order;
    Value value;
    bool important;
};

// Cascade: importance beats specificity beats source order (T-CSS-IMPORTANT-1).
bool declaration_wins(bool important, int specificity, size_t order, const MatchedProperty& incumbent) {
    if (important != incumbent.important) return important;
    if (specificity != incumbent.specificity) return specificity > incumbent.specificity;
    return order > incumbent.order;
}

struct StyleResult {
    ComputedStyle style;
    StyleDefaults::StyleOverrides overrides;
};

struct PropertyHash {
    size_t operator()(Property property) const { return static_cast<size_t>(property); }
};

using PropertyMap = std::unordered_map<Property, MatchedProperty, PropertyHash>;
using CustomPropertyMap = std::unordered_map<std::string, MatchedProperty>;

struct MatchedDeclarations {
    PropertyMap properties;
    CustomPropertyMap custom_properties;
    // The strongest `display` declaration whose keyword this engine does not
    // support. It never competes (see `merge_declarations`); it is kept so the
    // element it would have styled can be named in a warning.
    std::optional<MatchedProperty> unsupported_display;
};

// A `display` declaration whose keyword is not a display value here
// (`flow-root`, `contents`, `-ms-flexbox`). To a browser that does not support
// a keyword the declaration is invalid and is dropped by the parser, so the
// supported declaration it was written after is the one that applies:
//
//     display: -webkit-box; display: -webkit-flex; display: -ms-flexbox;
//
// Kept in the cascade, the last of those three won it and then set nothing, so
// the two before it were lost with it. It is taken out HERE rather than in the
// parser because the warning is only worth having with the element on it
// (`warn_unsupported_display`), and the parser has no element.
//
// The CSS-wide keywords are not display values either and are deliberately not
// caught: `display: initial` over an earlier `display: none` must not bring the
// `none` back. They go on to the applier as before.
bool is_unsupported_display(const Declaration& decl) {
    if (decl.property != Property::Display || decl.value.type != Value::Type::Identifier) {
        return false;
    }
    const std::string& ident = decl.value.ident;
    static constexpr std::string_view kCssWide[] = {"inherit", "initial", "unset", "revert", "revert-layer"};
    if (std::find(std::begin(kCssWide), std::end(kCssWide), ident) != std::end(kCssWide)) {
        return false;
    }
    return !Apply::display_keyword(ident);
}

// A single (rule, selector) pair, tagged with its document-order sequence so
// candidates gathered from several buckets can be re-sorted into cascade order.
struct RuleCandidate {
    const Rule* rule;
    const Selector* selector;
    size_t sequence;
};

// Rules bucketed by the key (rightmost) compound selector's most specific simple
// part, so an element only tests selectors that could plausibly match it instead
// of the whole sheet (T-PERF-STYLE-1). Media-non-matching rules are excluded at
// build time, since a build is scoped to one MediaContext.
struct RuleIndex {
    std::unordered_map<std::string, std::vector<RuleCandidate>> by_id;
    std::unordered_map<std::string, std::vector<RuleCandidate>> by_class;
    std::unordered_map<std::string, std::vector<RuleCandidate>> by_tag;
    // Keyed by attribute NAME, for a key compound with no id, class or tag
    // (`[hidden]`, `[type=checkbox]:checked`). Without it every such rule sat in
    // `universal` and was tested against every element, and attribute
    // selectors are common on modern pages (`[data-*]`, `[aria-*]`).
    std::unordered_map<std::string, std::vector<RuleCandidate>> by_attribute;
    std::vector<RuleCandidate> universal;
    // No rule at all. Most pages have no `::after` rules, and an element then
    // skips its pseudo-element cascade without gathering a single bucket.
    bool empty = true;
};

// Reset at the top of every `apply`. A file-local object rather than a
// parameter threaded through four functions: they are all in this anonymous
// namespace, `apply` is not reentrant, and an instrument should not reshape the
// code it measures (AGENTS.md's interface-tax check).
StyleEngine::Stats& stats() {
    static StyleEngine::Stats instance;
    return instance;
}

// Charges its lifetime to `match_ms`. RAII because the function it times has
// several exits, and a timer that misses one under-reports exactly the case
// worth seeing.
struct MatchTimer {
    Core::Clock::time_point start = Core::Clock::now();
    ~MatchTimer() { stats().match_ms += Core::duration_ms(start, Core::Clock::now()); }
};

// One index per pseudo-element: `which == None` holds the rules that style
// elements, `Before` / `After` the rules that style those pseudo-elements. A
// selector lands in exactly one, so an element's own cascade never sees a
// `::before` rule and vice versa. `sequence` is still the rule's place in the
// whole sheet, which keeps cascade order meaningful inside each index.
//
// `content_only` keeps just the rules that declare `content`. Without one of
// those a pseudo-element has no box, so the per-element test runs on that small
// index first and the full cascade only for the few elements it matches. The
// rest are mostly universal resets (`*, :before, :after { box-sizing: ... }`),
// which would otherwise be tested twice more against every element in the
// document: about 20ms of a 60ms style pass on seznam.cz.
bool declares_content(const Rule& rule) {
    return std::any_of(rule.declarations.begin(), rule.declarations.end(),
                       [](const Declaration& declaration) { return declaration.property == Property::Content; });
}

RuleIndex build_rule_index(const Stylesheet& sheet, const MediaContext& media, PseudoElement which,
                           bool content_only = false) {
    RuleIndex index;
    size_t sequence = 0;
    for (const auto& rule : sheet.rules) {
        if (rule.media && !media_condition_matches(*rule.media, media)) {
            continue;
        }
        const bool skip_rule = content_only && !declares_content(rule);
        for (const auto& selector : rule.selectors) {
            RuleCandidate candidate{&rule, &selector, sequence++};
            if (skip_rule || selector.parts.empty() || selector.pseudo_element != which) {
                continue;
            }
            const SelectorPart& key = selector.parts.back();
            if (!key.id.empty()) {
                index.by_id[key.id].push_back(candidate);
            } else if (!key.classes.empty()) {
                index.by_class[key.classes.front()].push_back(candidate);
            } else if (!key.tag.empty() && key.tag != "*") {
                index.by_tag[key.tag].push_back(candidate);
            } else if (!key.attributes.empty()) {
                index.by_attribute[key.attributes.front().name].push_back(candidate);
            } else {
                index.universal.push_back(candidate);
            }
        }
    }
    index.empty = index.by_id.empty() && index.by_class.empty() && index.by_tag.empty() && index.by_attribute.empty() &&
                  index.universal.empty();
    return index;
}

struct RuleIndexes {
    RuleIndex element;
    RuleIndex before;
    RuleIndex after;
    RuleIndex before_content;
    RuleIndex after_content;
};

// Above anything a selector can reach: id=100, class=10, tag=1, so no realistic
// selector chain approaches this.
constexpr int kInlineStyleSpecificity = 1000000;

// Folds one source of declarations into the cascade. Shared between selector
// matches and the `style` attribute so the two cannot resolve conflicts by
// different rules — `order` keeps counting across both, which is what makes a
// later declaration win a tie.
void merge_declarations(const std::vector<Declaration>& declarations, int specificity, MatchedDeclarations& matched,
                        size_t& order) {
    for (const auto& decl : declarations) {
        if (decl.property == Property::Custom) {
            if (decl.custom_property.empty()) {
                ++order;
                continue;
            }
            auto it = matched.custom_properties.find(decl.custom_property);
            if (it == matched.custom_properties.end() ||
                declaration_wins(decl.important, specificity, order, it->second)) {
                matched.custom_properties[decl.custom_property] = {specificity, order, decl.value, decl.important};
            }
            ++order;
            continue;
        }
        if (is_unsupported_display(decl)) {
            if (!matched.unsupported_display ||
                declaration_wins(decl.important, specificity, order, *matched.unsupported_display)) {
                matched.unsupported_display = MatchedProperty{specificity, order, decl.value, decl.important};
            }
            ++order;
            continue;
        }
        auto it = matched.properties.find(decl.property);
        if (it == matched.properties.end() || declaration_wins(decl.important, specificity, order, it->second)) {
            matched.properties[decl.property] = {specificity, order, decl.value, decl.important};
        }
        ++order;
    }
}

// Says which element asked for a `display` it did not get. Only when the
// unsupported declaration would have WON: `display: -ms-flexbox; display: flex`
// asks for nothing this engine fails to give.
void warn_if_unsupported_display_would_win(const MatchedDeclarations& matched, const DOM::Element* element) {
    if (!matched.unsupported_display) {
        return;
    }
    const MatchedProperty& unsupported = *matched.unsupported_display;
    const auto winner = matched.properties.find(Property::Display);
    if (winner == matched.properties.end()) {
        warn_unsupported_display("style", unsupported.value.ident, element, "element keeps its default");
    } else if (declaration_wins(unsupported.important, unsupported.specificity, unsupported.order, winner->second)) {
        warn_unsupported_display("style", unsupported.value.ident, element,
                                 "the declaration before it applies (" + winner->second.value.ident + ")");
    }
}

// `display: -webkit-box` is a flex container (Compatibility Standard §3.4.5)
// with one exception, which is the only reason most pages still write it:
//
//     display: -webkit-box; -webkit-box-orient: vertical; -webkit-line-clamp: 3;
//
// That box holds running text to be cut after N lines. Both Blink and Gecko lay
// it out as a BLOCK container, and it has to be one: as a flex container every
// inline child (a link, a `<b>`) would become a flex item of its own, stacked
// in a column, and the paragraph would fall apart.
//
// So it stays the block it has been here all along, and says so, because the
// clamp itself is not implemented (T-CSS-LINE-CLAMP-1): the text is shown in
// full. Read from the winning DECLARATIONS, which is all a rule about what the
// author wrote can be read from; a `var()` in the clamp counts as a clamp.
bool legacy_box_is_line_clamp_block(const MatchedDeclarations& matched, const ComputedStyle& style) {
    const auto display = matched.properties.find(Property::Display);
    if (display == matched.properties.end() || display->second.value.type != Value::Type::Identifier ||
        !Apply::is_legacy_box_keyword(display->second.value.ident)) {
        return false;
    }
    const auto clamp = matched.properties.find(Property::WebkitLineClamp);
    if (clamp == matched.properties.end()) {
        return false;
    }
    const Value& lines = clamp->second.value;
    const bool clamps =
        lines.type == Value::Type::PendingSubstitution || (lines.type == Value::Type::Number && lines.number > 0.0f);
    return clamps && style.is_column_flex_container();
}

// `pseudo` selects the cascade: an element's own (`None`), or that of its
// `::before` / `::after`, which matches the same selectors against the same
// element but never takes the `style` attribute (it styles the element only).
MatchedDeclarations collect_matched_properties(const RuleIndex& index, const DOM::Node* node,
                                               PseudoElement pseudo = PseudoElement::None) {
    MatchedDeclarations matched;

    const auto* element = dynamic_cast<const DOM::Element*>(node);
    if (!element) return matched;

    if (pseudo == PseudoElement::None) {
        ++stats().elements;
    } else {
        ++stats().pseudo_elements;
    }
    const MatchTimer timer;

    // Gather the candidate selectors whose key part could match this element:
    // its id bucket, one bucket per class, its tag bucket, one bucket per
    // attribute it carries, and the universal set.
    std::vector<const RuleCandidate*> candidates;
    auto append_bucket = [&](const std::unordered_map<std::string, std::vector<RuleCandidate>>& buckets,
                             const std::string& key) {
        auto it = buckets.find(key);
        if (it == buckets.end()) return;
        for (const auto& candidate : it->second) {
            candidates.push_back(&candidate);
        }
    };

    if (const auto* id = element->find_attribute(Hummingbird::Html::AttributeNames::Id); id && !id->empty()) {
        append_bucket(index.by_id, *id);
    }
    if (const auto* classes = element->find_attribute(Hummingbird::Html::AttributeNames::Class);
        classes && !classes->empty()) {
        for (auto token : Core::Utils::split_ascii_whitespace(*classes)) {
            append_bucket(index.by_class, std::string(token));
        }
    }
    append_bucket(index.by_tag, std::string(element->get_tag_name()));
    if (!index.by_attribute.empty()) {
        for (const auto& attribute : element->get_attributes()) {
            append_bucket(index.by_attribute, attribute.first);
        }
    }
    for (const auto& candidate : index.universal) {
        candidates.push_back(&candidate);
    }
    stats().candidates += candidates.size();
    stats().universal_candidates += index.universal.size();
    const auto gathered = Core::Clock::now();
    stats().gather_ms += Core::duration_ms(timer.start, gathered);

    // Restore cascade (document) order across the mixed buckets before applying.
    std::sort(candidates.begin(), candidates.end(),
              [](const RuleCandidate* a, const RuleCandidate* b) { return a->sequence < b->sequence; });
    const auto sorted = Core::Clock::now();
    stats().sort_ms += Core::duration_ms(gathered, sorted);

    // Folding a matched rule's declarations into the cascade is charged to
    // `merge_ms`, not to `test_ms`. It runs only for candidates that MATCHED -
    // 21194 of 232988 on lemonde.fr - so leaving it inside the loop's total
    // would report work that is not selector testing as though it were, and the
    // whole point of this split is to say which of the four to attack.
    size_t order = 0;
    double merge_ms = 0.0;
    for (const auto* candidate : candidates) {
        if (!matches_originating_element(node, *candidate->selector)) continue;
        ++stats().selector_matches;
        const auto merge_start = Core::Clock::now();
        merge_declarations(candidate->rule->declarations, candidate->selector->specificity(), matched, order);
        merge_ms += Core::duration_ms(merge_start, Core::Clock::now());
    }
    stats().test_ms += Core::duration_ms(sorted, Core::Clock::now()) - merge_ms;

    // The `style` attribute, last and loudest. CSS puts it in its own cascade
    // layer above every author selector, which a specificity beyond anything a
    // selector can reach models exactly — and because `declaration_wins` tests
    // `!important` FIRST, an `!important` in a stylesheet still beats a plain
    // inline declaration, which is the one case where the attribute does not win.
    const auto inline_start = Core::Clock::now();
    if (const auto* inline_css = element->find_attribute(Hummingbird::Html::AttributeNames::Style);
        pseudo == PseudoElement::None && inline_css && !inline_css->empty()) {
        Parser parser(*inline_css);
        merge_declarations(parser.parse_declaration_block(), kInlineStyleSpecificity, matched, order);
    }
    // The inline `style` attribute is parsed and merged here, after the loop.
    // Charged to `merge_ms` as well, so that gather + sort + test + merge adds
    // up to `match_ms` rather than leaving an unexplained remainder.
    merge_ms += Core::duration_ms(inline_start, Core::Clock::now());
    stats().merge_ms += merge_ms;

    return matched;
}

// One declaration's value after `var()` substitution, parsed again as
// `<property>: <text>`. A shorthand's longhands all carry the same text, so
// the work is done once per declaration rather than once per longhand.
struct SubstitutedDeclaration {
    Property source = Property::Unknown;
    const std::string* text = nullptr;
    // Empty when the value is invalid at computed-value time.
    std::vector<Declaration> expanded;
};

const std::vector<Declaration>& substituted_declarations(const Value& value,
                                                         std::vector<SubstitutedDeclaration>& substitutions,
                                                         const ComputedStyle& style,
                                                         const ComputedStyle* parent_style) {
    for (const auto& done : substitutions) {
        if (done.source == value.substitution_source && *done.text == value.ident) {
            return done.expanded;
        }
    }
    SubstitutedDeclaration result{value.substitution_source, &value.ident, {}};
    if (auto text = Apply::substitute_var_references(style, parent_style, value.ident)) {
        Parser reparse(std::string(PropertyRegistry::canonical_property_name(value.substitution_source)) + ":" + *text);
        result.expanded = reparse.parse_declaration_block();
        // The text no longer holds a `var()`, so nothing can come back
        // pending; dropping it anyway keeps a bug here from recursing.
        std::erase_if(result.expanded,
                      [](const Declaration& decl) { return decl.value.type == Value::Type::PendingSubstitution; });
    }
    substitutions.push_back(std::move(result));
    return substitutions.back().expanded;
}

// Applies a pending-substitution value (a declaration that held `var()`) to
// one of the properties it was declared for.
//
// When substitution fails, or its result does not parse, the declaration is
// INVALID AT COMPUTED-VALUE TIME (css-variables-1 §3.1): it still won the
// cascade, so no earlier declaration of the property comes back; the property
// behaves as `unset`. Doing nothing gives exactly that for an inherited
// property, whose override flag stays clear so `inherit_from_parent` copies the
// parent. A non-inherited property keeps the value it had before author
// declarations, which is its initial value except where `StyleDefaults` gives
// the element a UA default (the gap `T-CSS-INHERIT-OVER-UA-DEFAULT-1` also
// meets; this engine has no `initial`/`unset` keywords to apply instead).
void apply_pending_substitution(Property property, const Value& value,
                                std::vector<SubstitutedDeclaration>& substitutions, ComputedStyle& style,
                                StyleDefaults::StyleOverrides& overrides, Apply::Context& context) {
    const auto& expanded = substituted_declarations(value, substitutions, style, context.parent_style);
    for (const auto& decl : expanded) {
        // A shorthand's result may not mention this longhand (`border: 1px
        // solid` sets no colour); then the longhand is left alone, exactly as
        // when the same text is written without a `var()`.
        if (decl.property != property) {
            continue;
        }
        if (decl.value.type == Value::Type::Identifier && decl.value.ident == "inherit") {
            continue;
        }
        Apply::apply_property(property, decl.value, style, overrides, context);
    }
}

void apply_properties_to_style(const PropertyMap& properties, ComputedStyle& style,
                               StyleDefaults::StyleOverrides& overrides, bool& display_set, float parent_font_size,
                               const StyleValueUtils::LengthBasis& basis, const ComputedStyle* parent_style,
                               const DOM::Element* element) {
    Apply::Context context{parent_font_size, basis, parent_style, &display_set, element};
    display_set = false;
    std::vector<SubstitutedDeclaration> substitutions;
    for (const auto& entry : PropertyRegistry::entries()) {
        auto it = properties.find(entry.property);
        if (it == properties.end()) {
            continue;
        }
        // CSS-wide `inherit` (T-CSS-INHERIT-1): leave the field untouched and
        // its override flag unset so inherit_from_parent copies the parent's
        // computed value. This is exact for inherited properties (DDG's
        // `font-family: inherit`); non-inherited properties fall back to
        // their initial value, which is the supported slice for now.
        const Value& value = it->second.value;
        if (value.type == Value::Type::Identifier && value.ident == "inherit") {
            continue;
        }
        if (value.type == Value::Type::PendingSubstitution) {
            apply_pending_substitution(entry.property, value, substitutions, style, overrides, context);
            continue;
        }
        Apply::apply_property(entry.property, value, style, overrides, context);
    }
}

void apply_custom_properties(const CustomPropertyMap& properties, ComputedStyle& style) {
    for (const auto& [name, property] : properties) {
        // `--x: inherit` keeps the parent's value (custom properties inherit
        // by default; the parent merge in compute_node fills the gap).
        if (property.value.ident == "inherit") {
            continue;
        }
        style.custom_properties.set(name, property.value.ident);
    }
}

// Fills inherited text/font properties from the parent for any field the
// element did not set itself (tracked by `overrides`). Non-inherited box
// properties are intentionally NOT handled here: the element's computed style
// already holds its own values, so they need no per-field copy and adding a new
// non-inherited property requires no change to this function. Only the small,
// stable set of genuinely inherited CSS properties is enumerated below; a new
// *inherited* property must be added here (guarded by
// StyleEngineTest.InheritsAllInheritedProperties).
void inherit_from_parent(ComputedStyle& style, const ComputedStyle& parent,
                         const StyleDefaults::StyleOverrides& overrides) {
    if (!overrides.color) style.color = parent.color;
    if (!overrides.underline) style.underline = parent.underline;
    if (!overrides.underline_thickness) style.underline_thickness = parent.underline_thickness;
    if (!overrides.underline_offset) style.underline_offset = parent.underline_offset;
    if (!overrides.link_color) style.link_color = parent.link_color;
    if (!overrides.vlink_color) style.vlink_color = parent.vlink_color;
    if (!overrides.whitespace) style.whitespace = parent.whitespace;
    if (!overrides.font_monospace) style.font_monospace = parent.font_monospace;
    if (!overrides.weight) style.weight = parent.weight;
    if (!overrides.style) style.style = parent.style;
    if (!overrides.font_size) style.font_size = parent.font_size;
    if (!overrides.font_face) style.font_face = parent.font_face;
    if (!overrides.text_align) style.text_align = parent.text_align;
    if (!overrides.text_transform) style.text_transform = parent.text_transform;
    if (!overrides.cursor) style.cursor = parent.cursor;
    if (!overrides.letter_spacing) style.letter_spacing = parent.letter_spacing;
    if (!overrides.text_indent) style.text_indent = parent.text_indent;
    if (!overrides.word_wrap) style.word_wrap = parent.word_wrap;
    if (!overrides.line_height) style.line_height = parent.line_height;
    if (!overrides.list_style_type) style.list_style_type = parent.list_style_type;
    if (!overrides.list_style_position) style.list_style_position = parent.list_style_position;
    if (!overrides.visibility) style.visibility = parent.visibility;
    if (!overrides.pointer_events) style.pointer_events = parent.pointer_events;
    if (!overrides.text_shadow) style.text_shadow = parent.text_shadow;
}

// Returns a computed style based on matching rules and parent style (for inheritance in the future).
// For a pseudo-element, `node` is the ORIGINATING element and `parent_style`
// its computed style, which is what a `::before` inherits from. It has no UA
// defaults (none of the element's apply to it) and starts from `display`'s
// initial value, `inline`. `matched` comes in from the caller, because the
// pseudo-element case has to know whether anything matched at all before it
// is worth building a style.
StyleResult build_style_from(const MatchedDeclarations& matched, const DOM::Node* node,
                             const ComputedStyle* parent_style, const StyleValueUtils::LengthBasis& basis,
                             PseudoElement pseudo) {
    StyleResult result{default_computed_style(), {}};
    ComputedStyle& style = result.style;
    bool display_set = matched.properties.find(Property::Display) != matched.properties.end();

    const auto* element = dynamic_cast<const DOM::Element*>(node);
    if (pseudo != PseudoElement::None) {
        style.display = ComputedStyle::Display::Inline;
    } else if (element) {
        // Minimal UA defaults for basic HTML readability.
        StyleDefaults::apply_user_agent_defaults(*element, style, result.overrides, display_set, parent_style);
        StyleDefaults::apply_legacy_attributes(*element, style, result.overrides);
    }

    // Non-font em lengths use the element's computed font size. Make an
    // inherited parent size available before applying this element's box
    // properties; an explicit font-size runs first in registry order and wins.
    if (parent_style && !result.overrides.font_size) {
        style.font_size = parent_style->font_size;
    }

    apply_custom_properties(matched.custom_properties, style);

    float parent_font_size = parent_style ? parent_style->font_size : style.font_size;
    apply_properties_to_style(matched.properties, style, result.overrides, display_set, parent_font_size, basis,
                              parent_style, element);
    warn_if_unsupported_display_would_win(matched, element);
    if (legacy_box_is_line_clamp_block(matched, style)) {
        const bool inline_level = style.display == ComputedStyle::Display::InlineFlex;
        style.display = inline_level ? ComputedStyle::Display::InlineBlock : ComputedStyle::Display::Block;
        warn_unsupported_display("style", matched.properties.at(Property::Display).value.ident, element,
                                 "-webkit-line-clamp is not applied, laid out as a block with its text in full");
    }

    // `visible` cannot sit opposite a non-visible value: it computes to `auto`
    // (css-overflow-3 §3). A box cannot let content spill on one axis while
    // clipping the other, so the spilling axis has to become scrollable instead.
    //
    // This is what makes the commonest overflow declaration on the web behave.
    // `overflow-x: hidden` means "no sideways scrollbar"; without this rule the
    // y axis stays `visible`, the box is a scroll container that clips both
    // ways, and on `body` that propagates to the viewport and the page stops
    // scrolling entirely — which is how the DuckDuckGo results page presented.
    using Overflow = ComputedStyle::Overflow;
    if (style.overflow_x == Overflow::Visible && style.overflow_y != Overflow::Visible) {
        style.overflow_x = Overflow::Auto;
    } else if (style.overflow_y == Overflow::Visible && style.overflow_x != Overflow::Visible) {
        style.overflow_y = Overflow::Auto;
    }

    return result;
}

StyleResult build_style_for(const RuleIndex& index, const DOM::Node* node, const ComputedStyle* parent_style,
                            const StyleValueUtils::LengthBasis& basis) {
    return build_style_from(collect_matched_properties(index, node), node, parent_style, basis, PseudoElement::None);
}

// The document's root element establishes the `rem` reference. The tree handed to
// the engine is the parser's synthetic <root> wrapper (see Html::Parser::parse),
// so the wrapper must be skipped or `html { font-size: ... }` — including the
// common 62.5% idiom — would never move `rem`. `root_font_size` is nullopt until
// that element has been computed; until then rem uses the initial 16px reference,
// which is also what the root element's own rem lengths must use (CSS Values 3
// §5.1.1 gives the root's own font-size the initial value as its reference; we
// extend that to the root's other lengths to avoid the circular dependency).
bool establishes_root_font_size(const DOM::Node* node) {
    const auto* element = dynamic_cast<const DOM::Element*>(node);
    return element && element->get_tag_name() != Hummingbird::Html::TagNames::Root;
}

// CSS Display §2.7: a flex or grid ITEM is blockified — its `display` computes
// to the block-level equivalent, so `inline` and `inline-block` become `block`
// and `inline-flex` becomes `flex`.
//
// This is not a formality. An item that keeps its inline display goes down the
// engine's inline path, and the difference is invisible while the item is wide
// enough for its text and appears the moment one is not: an `<a>` flex item
// crushed to 70.9px around a 104px word laid out 48px tall — three lines —
// where the same item declared `display: block` was 16px. Every crushed nav
// link on a real page has that shape (T-LAYOUT-FLEX-BLOCKIFY-ITEMS-1).
ComputedStyle::Display blockify(ComputedStyle::Display display) {
    switch (display) {
        case ComputedStyle::Display::Inline:
        case ComputedStyle::Display::InlineBlock:
            return ComputedStyle::Display::Block;
        case ComputedStyle::Display::InlineFlex:
            return ComputedStyle::Display::Flex;
        case ComputedStyle::Display::InlineTable:
            return ComputedStyle::Display::Table;
        // A table-INTERNAL box (and a caption) loses its table role entirely:
        // CSS 2.1 §9.7's table lists each of them as computing to `block`, and
        // CSS Display §2.7 says the same thing as "its inner display type
        // converts to flow". A floated `table-cell` is a block, not a cell
        // looking for a row.
        case ComputedStyle::Display::TableRowGroup:
        case ComputedStyle::Display::TableHeaderGroup:
        case ComputedStyle::Display::TableFooterGroup:
        case ComputedStyle::Display::TableRow:
        case ComputedStyle::Display::TableCell:
        case ComputedStyle::Display::TableColumnGroup:
        case ComputedStyle::Display::TableColumn:
        case ComputedStyle::Display::TableCaption:
            return ComputedStyle::Display::Block;
        // Already block-level, so their own equivalent; `none` generates no
        // box to blockify. Listed rather than defaulted, so a display added
        // later has to be placed here on purpose.
        case ComputedStyle::Display::Block:
        case ComputedStyle::Display::ListItem:
        case ComputedStyle::Display::Flex:
        case ComputedStyle::Display::Grid:
        case ComputedStyle::Display::Table:
        case ComputedStyle::Display::None:
            return display;
    }
    return display;
}

// FLEX only, though the spec blockifies grid items by exactly the same rule.
//
// Grid was measured and left out rather than reasoned about. `GridBox` has no
// intrinsic sizing of its own, and today a shrink-to-fit grid reaches the right
// answer only because its items are often inline-level and
// `intrinsic_content_right` trusts an inline child's laid-out x. Blockify them
// and that route closes: a fixed `100px 200px` grid measures 200 — the widest
// child, which is a block's rule — instead of 300. Correcting one rule to break
// another is not a fix, so grid keeps its inline items until it can size itself
// (T-LAYOUT-GRID-INTRINSIC-WIDTH-1 carries both numbers).
bool establishes_flex_items(const ComputedStyle* style) {
    if (!style) {
        return false;
    }
    return style->display == ComputedStyle::Display::Flex || style->display == ComputedStyle::Display::InlineFlex;
}

// CSS 2.1 §9.7, the relationship between `display`, `position` and `float`,
// for an element whose `display` is not `none`:
//
//   1. `position: absolute` or `fixed`: `float` computes to `none` and
//      `display` is blockified;
//   2. otherwise, a float other than `none`: `display` is blockified.
//
// Both are COMPUTED-value rules, for the reason the flex-item rule beside them
// is: the render tree picks a box class from `display`, and an `inline` it is
// handed builds an `InlineBox`, which has no width and no height to honour. A
// floated `<a class="thumb">` with `width: 32.9%; height: 40px` therefore
// painted nothing at all on seznam.cz, and so did every absolutely positioned
// `<span>` (T-STYLE-BLOCKIFY-FLOAT-ABSPOS-1).
//
// Dropping the float of an absolute box is the same rule's other half. Layout
// already gets that right on its own (`resolve_float_type` is told to ignore an
// out-of-flow box, and the flows record a static position before they ask), but
// the computed value is what script reads back, and a consumer that asks
// `float_type` should not have to remember to ask `position` first.
//
// The root element is blockified by the same section and is not handled here:
// `<html>` already defaults to block and nothing has asked for
// `html { display: inline }`.
void apply_display_position_float(ComputedStyle& style) {
    if (style.display == ComputedStyle::Display::None) {
        return;
    }
    const bool absolutely_positioned =
        style.position == ComputedStyle::Position::Absolute || style.position == ComputedStyle::Position::Fixed;
    if (absolutely_positioned) {
        style.float_type = ComputedStyle::Float::None;
    }
    if (absolutely_positioned || style.float_type != ComputedStyle::Float::None) {
        style.display = blockify(style.display);
    }
}

// Everything that turns a cascaded style into a computed one, shared by an
// element and its pseudo-elements so the two cannot drift apart: inheritance,
// the web-font key, and the computed-value rules (border width, blockification).
// `is_element` is false for a text node only; a pseudo-element is a box like an
// element's and gets every rule.
ComputedStyle finish_computed_style(StyleResult own, bool is_element, const ComputedStyle* parent_style,
                                    const FontFaceRegistry* fonts,
                                    Core::Utils::CompatibilityWarnings* compatibility_warnings) {
    // Start from the element's own computed style: every non-inherited (box)
    // property is already correct by construction, so no per-field copy list is
    // needed. Only inherited properties fall back to the parent. (Text nodes
    // have no overrides, so they inherit everything.)
    ComputedStyle style = std::move(own.style);

    if (parent_style) {
        inherit_from_parent(style, *parent_style, own.overrides);
        // Custom properties inherit; the element's own values take precedence.
        // An element that declares none — nearly all of them — takes a pointer
        // to its parent's table instead of copying it entry by entry.
        stats().custom_property_copies += style.custom_properties.inherit_from(parent_style->custom_properties);
    }

    // font-family is final here (cascade + inheritance done); resolve any
    // matching @font-face to its loadable key so paint uses the web font.
    if (fonts && !fonts->empty()) {
        style.font_src = fonts->resolve(style.font_face);
    }
    style.compatibility_warnings = compatibility_warnings;

    // CSS 2.1 border-width: the computed value is 0 when border-style is `none`
    // or `hidden`. This is a COMPUTED-value rule, not a paint-time one, so it
    // belongs here rather than in the painter: a `border: 2px hidden` box must
    // be 2px NARROWER than it would otherwise be, and layout reads the widths
    // long before anything paints. Doing it at the end of the cascade is what
    // makes it order-independent — `border-width: 2px; border-style: hidden`
    // and the reverse order must agree.
    // Per side: `border-right: none` zeroes the right width only.
    if (!ComputedStyle::border_style_paints(style.border_style.top)) style.border_width.top = 0.0f;
    if (!ComputedStyle::border_style_paints(style.border_style.right)) style.border_width.right = 0.0f;
    if (!ComputedStyle::border_style_paints(style.border_style.bottom)) style.border_width.bottom = 0.0f;
    if (!ComputedStyle::border_style_paints(style.border_style.left)) style.border_width.left = 0.0f;

    // Blockification, for the same reason and in the same place as the rule
    // above: it is a COMPUTED-value rule, so everything downstream — the render
    // tree's choice of box class most of all — has to see the blockified value
    // rather than rediscover it. Elements only; a text node generates an inline
    // box by its nature, and the anonymous flex item wrapping it is the render
    // tree's business rather than the cascade's.
    if (is_element) {
        const ComputedStyle::Display cascaded = style.display;
        apply_display_position_float(style);
        if (establishes_flex_items(parent_style)) {
            style.display = blockify(style.display);
        }
        if (style.display != cascaded) {
            style.blockified_from = cascaded;
        }
    }
    return style;
}

// Elements whose `::before` / `::after` generate nothing in a browser: the
// void elements, which have no content to put a generated box beside, and the
// replaced elements, whose content is not the element's children. Layout
// builds these from the tag (`TagRenderMap`) and would have nowhere to put a
// generated child anyway.
bool generates_pseudo_element_boxes(const DOM::Element& element) {
    const std::string_view tag = element.get_tag_name();
    if (Hummingbird::Html::TagMetadata::is_void_tag(tag)) {
        return false;
    }
    static constexpr std::string_view kReplaced[] = {"textarea", "select", "svg",    "iframe", "video",
                                                     "audio",    "canvas", "object", "embed"};
    return std::find(std::begin(kReplaced), std::end(kReplaced), tag) == std::end(kReplaced);
}

// The computed style of the element's `::before` or `::after`, or null when it
// generates no box (see `ComputedStyle::before_style` for the contract).
std::shared_ptr<const ComputedStyle> compute_pseudo_element(const RuleIndex& index, const RuleIndex& content_index,
                                                            const DOM::Element& element,
                                                            const ComputedStyle& element_style, PseudoElement pseudo,
                                                            const FontFaceRegistry* fonts,
                                                            Core::Utils::CompatibilityWarnings* compatibility_warnings,
                                                            const StyleValueUtils::LengthBasis& basis) {
    // `content` defaults to `normal`, which generates nothing here, so a
    // pseudo-element no rule gave a `content` cannot have a box: ask the small
    // content-only index first (see `build_rule_index`).
    if (content_index.empty ||
        collect_matched_properties(content_index, &element, pseudo).properties.count(Property::Content) == 0) {
        return nullptr;
    }
    MatchedDeclarations matched = collect_matched_properties(index, &element, pseudo);
    ComputedStyle style = finish_computed_style(build_style_from(matched, &element, &element_style, basis, pseudo),
                                                /*is_element=*/true, &element_style, fonts, compatibility_warnings);
    // A string of nothing but collapsible white space (`content: " "`, the
    // clearfix) in a box that is not `display: inline`: the box's own line
    // holds only that white space, which CSS 2.1 §16.6.1 removes, so the box
    // is as empty as `content: ""`. In an inline box the space joins the
    // parent's line between two words and shows, so there it stays text.
    //
    // Space, tab, LF and CR: the set layout's `collapse_whitespace` collapses,
    // so "empty" means the same thing on both sides. A form feed is not in it
    // (CSS Text 3 §4.1 collapses spaces, tabs and segment breaks only), and
    // `content: "\C"` is one character of text.
    if (style.content == ComputedStyle::Content::String && style.display != ComputedStyle::Display::Inline &&
        style.whitespace != ComputedStyle::WhiteSpace::Preserve &&
        style.content_text.find_first_not_of(" \t\n\r") == std::string::npos) {
        style.content = ComputedStyle::Content::EmptyString;
        style.content_text.clear();
    }
    const bool has_text = style.content == ComputedStyle::Content::String;
    if ((!has_text && style.content != ComputedStyle::Content::EmptyString) ||
        style.display == ComputedStyle::Display::None) {
        return nullptr;
    }
    if (has_text) {
        // The style of the text inside the box: what a DOM text node there
        // would get, which is the pseudo-element's inherited properties and
        // no box properties of its own.
        style.content_text_style = std::make_shared<const ComputedStyle>(
            finish_computed_style(build_style_from({}, nullptr, &style, basis, PseudoElement::None),
                                  /*is_element=*/false, &style, fonts, compatibility_warnings));
    }
    ++stats().pseudo_element_boxes;
    return std::make_shared<const ComputedStyle>(std::move(style));
}

// What every node of one `apply` shares: the rule indexes, the fonts, and the
// viewport the viewport units resolve against, with the flag that records
// whether any of them did.
struct ComputeEnvironment {
    const RuleIndexes& indexes;
    const FontFaceRegistry* fonts = nullptr;
    Core::Utils::CompatibilityWarnings* compatibility_warnings = nullptr;
    MediaContext viewport;
    bool* viewport_used = nullptr;
};

void compute_node(const ComputeEnvironment& env, DOM::Node* node, const ComputedStyle* parent_style,
                  std::optional<float> root_font_size) {
    ++stats().nodes;
    const StyleValueUtils::LengthBasis basis{root_font_size.value_or(default_computed_style().font_size), env.viewport,
                                             env.viewport_used};
    ComputedStyle style =
        finish_computed_style(build_style_for(env.indexes.element, node, parent_style, basis), node->is_element(),
                              parent_style, env.fonts, env.compatibility_warnings);

    // Generated content, from the element's FINAL style: a pseudo-element
    // inherits from it, and is a flex item if the element is a flex container.
    const auto* element = dynamic_cast<const DOM::Element*>(node);
    if (element && style.display != ComputedStyle::Display::None && generates_pseudo_element_boxes(*element)) {
        style.before_style =
            compute_pseudo_element(env.indexes.before, env.indexes.before_content, *element, style,
                                   PseudoElement::Before, env.fonts, env.compatibility_warnings, basis);
        style.after_style = compute_pseudo_element(env.indexes.after, env.indexes.after_content, *element, style,
                                                   PseudoElement::After, env.fonts, env.compatibility_warnings, basis);
    }

    node->set_computed_style(std::make_shared<ComputedStyle>(std::move(style)));

    std::optional<float> descendant_root_font_size = root_font_size;
    if (!descendant_root_font_size && establishes_root_font_size(node)) {
        descendant_root_font_size = node->get_computed_style()->font_size;
    }
    for (const auto& child : node->get_children()) {
        compute_node(env, child.get(), node->get_computed_style().get(), descendant_root_font_size);
    }
}

}  // namespace

void StyleEngine::apply(const Stylesheet& sheet, DOM::Node* root, const MediaContext& media,
                        const FontFaceRegistry* fonts) {
    if (!root) return;
    // Index the sheet once per apply (bucketed by key selector), then walk the
    // tree testing only candidate rules per element instead of the whole sheet.
    stats() = Stats{};
    const RuleIndexes indexes{build_rule_index(sheet, media, PseudoElement::None),
                              build_rule_index(sheet, media, PseudoElement::Before),
                              build_rule_index(sheet, media, PseudoElement::After),
                              build_rule_index(sheet, media, PseudoElement::Before, /*content_only=*/true),
                              build_rule_index(sheet, media, PseudoElement::After, /*content_only=*/true)};
    // Whether any length on the page was written in a viewport unit: then the
    // computed styles depend on the viewport's SIZE, and a resize has to
    // restyle, not just relayout (T-CSS-VIEWPORT-UNITS-1).
    viewport_dependent_ = false;
    const ComputeEnvironment env{indexes, fonts, compatibility_warnings_, media, &viewport_dependent_};
    compute_node(env, root, nullptr, std::nullopt);
}

const StyleEngine::Stats& StyleEngine::last_apply_stats() {
    return stats();
}

}  // namespace Hummingbird::Css
