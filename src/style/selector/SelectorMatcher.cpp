#include "style/selector/SelectorMatcher.h"

#include <stddef.h>

#include <cctype>
#include <string>
#include <string_view>
#include <vector>

#include "core/dom/Element.h"
#include "core/dom/Node.h"
#include "core/utils/StringUtils.h"
#include "html/HtmlAttributeNames.h"
#include "html/HtmlTagNames.h"
#include "style/compute/StyleDefaults.h"
#include "style/compute/Stylesheet.h"

namespace Hummingbird::Css {

// Declared ahead of the helpers because `:not()` matches a compound selector
// against the same element, so the matcher is mutually recursive with itself.
bool matches_simple_selector(const DOM::Node* node, const SelectorPart& selector);
bool has_relative_match(const DOM::Element& subject, const SelectorPart& argument, SelectorCombinator combinator);

namespace {
// `:checked` (Selectors 4 §14.3.4) is defined for a checked checkbox or radio
// and a selected option — nothing else, so `<div checked>` and a text input
// carrying a stray `checked` do not match. The attribute IS the state here:
// the input painter reads it and the script host writes it, so a `checked`
// property set from JavaScript and a `checked` attribute in the markup are
// the same thing to this selector, which is what a page expects.
bool is_checked_control(const DOM::Element& element) {
    const auto& tag = element.get_tag_name();
    if (tag == Hummingbird::Html::TagNames::Input) {
        return StyleDefaults::input_type_is_toggle(element) && element.find_attribute("checked") != nullptr;
    }
    if (tag == Hummingbird::Html::TagNames::Option) {
        return element.find_attribute("selected") != nullptr;
    }
    return false;
}

bool has_id(const DOM::Element& element, const std::string& expected) {
    const auto* value = element.find_attribute(Hummingbird::Html::AttributeNames::Id);
    return value && *value == expected;
}

bool has_all_classes(const DOM::Element& element, const std::vector<std::string>& expected) {
    if (expected.empty()) {
        return true;
    }
    const auto* value = element.find_attribute(Hummingbird::Html::AttributeNames::Class);
    if (!value || value->empty()) {
        return false;
    }
    // Scanned in place rather than split into a vector. This is called once per
    // (element, candidate) pair, so the vector the obvious version builds was
    // ~233,000 heap allocations in one restyle of lemonde.fr - each of them
    // re-splitting the very same attribute the previous candidate had split
    // (T-PERF-STYLE-APPLY-COST-1).
    for (const auto& cls : expected) {
        if (!Core::Utils::contains_ascii_whitespace_token(*value, cls)) {
            return false;
        }
    }
    return true;
}

// Selectors 4 §6. The three substring operators and `~=` match nothing for an
// empty value, and `~=` nothing for a value containing whitespace: the spec
// says so explicitly, because otherwise `[a^=""]` would match every `[a]`.
bool attribute_value_matches(std::string_view actual, const SelectorPart::Attribute& attribute) {
    using Match = SelectorPart::Attribute::Match;
    const std::string_view expected = attribute.value;
    switch (attribute.match) {
        case Match::Exists:
            return true;
        case Match::Equals:
            return actual == expected;
        case Match::Includes:
            if (expected.empty() || expected.find_first_of(" \t\n\f\r") != std::string_view::npos) {
                return false;
            }
            return Core::Utils::contains_ascii_whitespace_token(actual, expected);
        case Match::DashMatch:
            return actual == expected ||
                   (actual.size() > expected.size() && actual.starts_with(expected) && actual[expected.size()] == '-');
        case Match::Prefix:
            return !expected.empty() && actual.starts_with(expected);
        case Match::Suffix:
            return !expected.empty() && actual.ends_with(expected);
        case Match::Substring:
            return !expected.empty() && actual.find(expected) != std::string_view::npos;
    }
    return false;
}

bool matches_attribute(const DOM::Element& element, const SelectorPart::Attribute& attribute) {
    const auto* value = element.find_attribute(attribute.name);
    if (!value) {
        return false;
    }
    if (!attribute.case_insensitive || attribute.match == SelectorPart::Attribute::Match::Exists) {
        return attribute_value_matches(*value, attribute);
    }
    // The `i` flag: ASCII case-insensitive. The parser stored the selector's
    // value lowercased, so lowering the element's side and reusing the one
    // matcher keeps a single definition of each operator; the copy is paid only
    // by selectors that carry the flag.
    return attribute_value_matches(Core::Utils::to_lower(*value), attribute);
}

// Element siblings only: text/comment nodes between elements are ignored,
// matching how CSS sibling combinators are defined.
const DOM::Node* previous_element_sibling(const DOM::Node* node) {
    const DOM::Node* parent = node ? node->get_parent() : nullptr;
    if (!parent) {
        return nullptr;
    }
    const DOM::Node* previous = nullptr;
    for (const auto& child : parent->get_children()) {
        if (child.get() == node) {
            return previous;
        }
        if (child->is_element()) {
            previous = child.get();
        }
    }
    return nullptr;
}
// `:root` is the DOCUMENT ELEMENT — <html>. The tree handed to the style engine
// is wrapped in the HTML parser's synthetic `root` element (see
// Html::Parser::parse), which is not a real element and must not be confused
// with the document element, so the test is "my parent is that wrapper, or I
// have no element parent at all".
//
// Before story 10.5.1 `:root` matched the WRAPPER, and only by accident: the
// selector parser could not start a selector with ':', so `:root` degraded to a
// tag selector that happened to share the wrapper's name. It reached the whole
// tree by inheritance either way, which is why nobody noticed.
bool is_document_element(const DOM::Element* element) {
    if (!element) return false;
    const DOM::Node* parent = element->get_parent();
    if (!parent) return true;
    const auto* parent_element = dynamic_cast<const DOM::Element*>(parent);
    if (!parent_element) return true;
    return parent_element->get_tag_name() == Hummingbird::Html::TagNames::Root;
}

// Where an element sits among its ELEMENT siblings, counted from both ends and
// both with and without a type restriction — every number the positional
// pseudo-classes ask for, gathered in one walk of the parent's child list.
//
// All four come from a single pass because computing them together makes the
// "of type" variants visibly the same code with one extra comparison, rather
// than a second implementation that can drift from the first.
//
// Cost: this walk runs once per candidate element, so a container with N
// matching children is O(N^2). Known and deliberate — see
// `T-CSS-SIBLING-INDEX-COST-1`, which belongs with story 10.9.1 because caching
// it is a change to the style pass's lifetime rules, not to this file.
struct SiblingPosition {
    int index = 1;           // 1-based, from the start
    int index_from_end = 1;  // 1-based, from the end
    int type_index = 1;
    int type_index_from_end = 1;
};

// An element with no parent (the document element, or a detached subtree) is an
// only child of one: CSS has nothing else to count it against, and `:first-child`
// does match the root in every browser.
SiblingPosition sibling_position(const DOM::Element& element) {
    SiblingPosition position;
    const DOM::Node* parent = element.get_parent();
    if (!parent) {
        return position;
    }
    int before = 0;
    int after = 0;
    int type_before = 0;
    int type_after = 0;
    bool seen = false;
    for (const auto& child : parent->get_children()) {
        const auto* sibling = dynamic_cast<const DOM::Element*>(child.get());
        if (!sibling) {
            continue;
        }
        if (sibling == &element) {
            seen = true;
            continue;
        }
        const bool same_type = sibling->get_tag_name() == element.get_tag_name();
        if (seen) {
            ++after;
            if (same_type) ++type_after;
        } else {
            ++before;
            if (same_type) ++type_before;
        }
    }
    position.index = before + 1;
    position.index_from_end = after + 1;
    position.type_index = type_before + 1;
    position.type_index_from_end = type_after + 1;
    return position;
}

bool matches_structural(const DOM::Element& element, const SelectorPart::Pseudo& pseudo) {
    using PseudoClass = SelectorPart::PseudoClass;
    const SiblingPosition position = sibling_position(element);
    switch (pseudo.type) {
        case PseudoClass::NthChild:
            return pseudo.nth.matches(position.index);
        case PseudoClass::NthLastChild:
            return pseudo.nth.matches(position.index_from_end);
        case PseudoClass::NthOfType:
            return pseudo.nth.matches(position.type_index);
        case PseudoClass::NthLastOfType:
            return pseudo.nth.matches(position.type_index_from_end);
        case PseudoClass::OnlyChild:
            return position.index == 1 && position.index_from_end == 1;
        case PseudoClass::OnlyOfType:
            return position.type_index == 1 && position.type_index_from_end == 1;
        default:
            // Unreachable: the caller dispatches here only for the cases above.
            // The exhaustiveness guard that matters lives in that switch, which
            // has no `default` and so fails to compile on a new pseudo-class.
            return false;
    }
}

}  // namespace

// Does anything in the relationship named by `combinator` match `argument`?
//
// The descendant case is the expensive one and the reason `:has()` has a
// reputation: it walks the subtree of every element the rule is tested against.
// What keeps that affordable here is the rule index — a selector's key is its
// rightmost compound, so `.panel:has(> input:checked)` is only ever tested
// against elements carrying `.panel`. A rule whose key is universal
// (`:has(.x) { … }` on its own) has no such protection and walks every subtree
// in the document; that is a property of the selector the author wrote, and the
// same is true in every engine.
bool has_relative_match(const DOM::Element& subject, const SelectorPart& argument, SelectorCombinator combinator) {
    switch (combinator) {
        case SelectorCombinator::Child:
            for (const auto& child : subject.get_children()) {
                if (matches_simple_selector(child.get(), argument)) {
                    return true;
                }
            }
            return false;
        case SelectorCombinator::NextSibling:
        case SelectorCombinator::SubsequentSibling: {
            const auto* parent = subject.get_parent();
            if (!parent) {
                return false;
            }
            bool after_subject = false;
            for (const auto& sibling : parent->get_children()) {
                if (sibling.get() == &subject) {
                    after_subject = true;
                    continue;
                }
                if (!after_subject || !sibling || !sibling->is_element()) {
                    continue;
                }
                if (matches_simple_selector(sibling.get(), argument)) {
                    return true;
                }
                // `+` is the IMMEDIATELY following element and stops here
                // whether or not it matched; `~` keeps looking.
                if (combinator == SelectorCombinator::NextSibling) {
                    return false;
                }
            }
            return false;
        }
        case SelectorCombinator::Descendant:
        default:
            for (const auto& child : subject.get_children()) {
                if (!child) {
                    continue;
                }
                if (matches_simple_selector(child.get(), argument)) {
                    return true;
                }
                if (child->is_element() &&
                    has_relative_match(static_cast<const DOM::Element&>(*child), argument, combinator)) {
                    return true;
                }
            }
            return false;
    }
}

bool matches_simple_selector(const DOM::Node* node, const SelectorPart& selector) {
    // `is_element()` then a static_cast, not a dynamic_cast. This is the hottest
    // line in style application - once per (element, candidate) pair plus once
    // per ancestor step, 1.8 million times in one restyle of a 3000-rule
    // fixture - and RTTI was a measurable fraction of it
    // (T-PERF-STYLE-APPLY-COST-1).
    if (!node || !node->is_element()) {
        return false;
    }
    const auto* element = static_cast<const DOM::Element*>(node);

    if (!selector.tag.empty() && selector.tag != "*" && element->get_tag_name() != selector.tag) {
        return false;
    }
    if (!selector.id.empty() && !has_id(*element, selector.id)) {
        return false;
    }
    if (!has_all_classes(*element, selector.classes)) {
        return false;
    }
    for (const auto& attribute : selector.attributes) {
        if (!matches_attribute(*element, attribute)) {
            return false;
        }
    }

    for (const auto& pseudo : selector.pseudo_classes) {
        bool matches = false;
        switch (pseudo.type) {
            case SelectorPart::PseudoClass::Hover:
                matches = element->has_pseudo_state(DOM::Element::PseudoState::Hover);
                break;
            case SelectorPart::PseudoClass::Active:
                matches = element->has_pseudo_state(DOM::Element::PseudoState::Active);
                break;
            case SelectorPart::PseudoClass::Focus:
                matches = element->has_pseudo_state(DOM::Element::PseudoState::Focus);
                break;
            case SelectorPart::PseudoClass::Link:
                // Any hyperlink that has not been visited. `href` is what makes
                // an element a link — an <a> without one is just an anchor and
                // matches neither :link nor :visited.
                matches = element->find_attribute(Hummingbird::Html::AttributeNames::Href) != nullptr &&
                          !element->has_pseudo_state(DOM::Element::PseudoState::Visited);
                break;
            case SelectorPart::PseudoClass::Visited:
                matches = element->has_pseudo_state(DOM::Element::PseudoState::Visited);
                break;
            case SelectorPart::PseudoClass::Root:
                matches = is_document_element(element);
                break;
            case SelectorPart::PseudoClass::NthChild:
            case SelectorPart::PseudoClass::NthLastChild:
            case SelectorPart::PseudoClass::NthOfType:
            case SelectorPart::PseudoClass::NthLastOfType:
            case SelectorPart::PseudoClass::OnlyChild:
            case SelectorPart::PseudoClass::OnlyOfType:
                matches = matches_structural(*element, pseudo);
                break;
            case SelectorPart::PseudoClass::Checked:
                matches = is_checked_control(*element);
                break;
            case SelectorPart::PseudoClass::Has: {
                // A selector LIST is an OR: `:has(.a, .b)` matches an element
                // containing either.
                matches = false;
                for (size_t i = 0; i < pseudo.arguments.size(); ++i) {
                    const SelectorCombinator combinator = i < pseudo.argument_combinators.size()
                                                              ? pseudo.argument_combinators[i]
                                                              : SelectorCombinator::Descendant;
                    if (has_relative_match(*element, pseudo.arguments[i], combinator)) {
                        matches = true;
                        break;
                    }
                }
                break;
            }
            case SelectorPart::PseudoClass::Not:
                // The complement of the argument LIST: `:not(.a, .b)` matches
                // an element that is neither. Note this asks about the same
                // element, never its ancestors — `:not()` is a compound-level
                // test, not a combinator.
                matches = true;
                for (const auto& argument : pseudo.arguments) {
                    if (matches_simple_selector(element, argument)) {
                        matches = false;
                        break;
                    }
                }
                break;
        }
        if (!matches) {
            return false;
        }
    }

    return true;
}

namespace {

// The outcome of matching a selector's compounds from `index` leftwards. The
// two "fails" beyond the local one are what keep backtracking affordable: they
// say no other choice further right can succeed either, so the search stops
// instead of retrying every ancestor (the classic WebKit/Blink formulation).
enum class ChainMatch {
    Matches,
    FailsLocally,      // this node is wrong; another candidate may still work
    FailsAllSiblings,  // no earlier sibling can work; an ancestor still may
    FailsCompletely,   // nothing reachable from here can work
};

// Does `node` match `parts[index]`, with `parts[0..index)` matching through the
// combinators to its left?
//
// This has to BACKTRACK. Taking the nearest ancestor that matches a compound
// and moving on — which is what this used to do — fails selectors that a
// further ancestor would satisfy: `.menu > li a` against the link of a NESTED
// list item takes the inner `li`, whose parent is a `ul`, and gives up, when
// the outer `li` is a child of `.menu` and the link is inside it. Every
// sub-menu link on a site styled that way lost its rule.
ChainMatch match_chain(const DOM::Node* node, const Selector& selector, size_t index) {
    if (!matches_simple_selector(node, selector.parts[index])) {
        return ChainMatch::FailsLocally;
    }
    if (index == 0) {
        return ChainMatch::Matches;
    }
    const size_t next = index - 1;
    const auto combinator =
        next < selector.combinators.size() ? selector.combinators[next] : Selector::Combinator::Descendant;
    switch (combinator) {
        case Selector::Combinator::Child: {
            const DOM::Node* parent = node->get_parent();
            return parent ? match_chain(parent, selector, next) : ChainMatch::FailsCompletely;
        }
        case Selector::Combinator::NextSibling: {
            const DOM::Node* sibling = previous_element_sibling(node);
            return sibling ? match_chain(sibling, selector, next) : ChainMatch::FailsAllSiblings;
        }
        case Selector::Combinator::SubsequentSibling:
            for (const DOM::Node* sibling = previous_element_sibling(node); sibling;
                 sibling = previous_element_sibling(sibling)) {
                const ChainMatch result = match_chain(sibling, selector, next);
                if (result != ChainMatch::FailsLocally) {
                    return result;
                }
            }
            return ChainMatch::FailsAllSiblings;
        case Selector::Combinator::Descendant:
        default:
            for (const DOM::Node* ancestor = node->get_parent(); ancestor; ancestor = ancestor->get_parent()) {
                const ChainMatch result = match_chain(ancestor, selector, next);
                if (result == ChainMatch::Matches || result == ChainMatch::FailsCompletely) {
                    return result;
                }
            }
            return ChainMatch::FailsCompletely;
    }
}

}  // namespace

bool matches_selector(const DOM::Node* node, const Selector& selector) {
    if (selector.pseudo_element != PseudoElement::None) {
        return false;
    }
    return matches_originating_element(node, selector);
}

bool matches_originating_element(const DOM::Node* node, const Selector& selector) {
    if (selector.parts.empty()) {
        return false;
    }
    return match_chain(node, selector, selector.parts.size() - 1) == ChainMatch::Matches;
}

}  // namespace Hummingbird::Css
