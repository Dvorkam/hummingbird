#include "style/parser/CssParser.h"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <initializer_list>
#include <optional>
#include <ostream>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

#include "core/GraphicsTypes.h"
#include "core/utils/ColorUtils.h"
#include "core/utils/Log.h"
#include "core/utils/ParseUtils.h"
#include "core/utils/StringUtils.h"
#include "style/compute/StyleValueUtils.h"
#include "style/parser/CssValueUtils.h"
#include "style/registry/CssPropertyRegistry.h"
#include "style/registry/CssValueNames.h"
#include "style/types/ComputedStyle.h"
#include "style/types/GridLimits.h"
#include "style/types/NestingLimit.h"

namespace Hummingbird::Css {

namespace {
// What `parse_identifier_value` returns for a calc() it cannot evaluate; the
// declaration carrying it is dropped (`Parser::drops_unusable_value`).
constexpr std::string_view kUnsupportedCalc = "calc";
}  // namespace

Parser::Parser(std::string_view input) : m_buffer(input) {
    Tokenizer tokenizer(m_buffer);
    m_stream = tokenizer.tokenize();
}

const Token& Parser::peek() const {
    return m_stream.tokens[m_pos];
}

const Token& Parser::advance() {
    if (!eof()) ++m_pos;
    return m_stream.tokens[m_pos - 1];
}

bool Parser::match(TokenType type) {
    if (peek().type == type) {
        advance();
        return true;
    }
    return false;
}

bool Parser::eof() const {
    return peek().type == TokenType::End;
}

void Parser::skip_whitespace_tokens() {
    while (peek().type == TokenType::Whitespace) {
        advance();
    }
}

static bool is_selector_start(TokenType type) {
    // Colon belongs here since story 10.5.1. Without it a selector beginning
    // with a pseudo-class (`:root { }`, `:hover { }`) was not recognized as a
    // selector at all: it fell through the recovery path, the bare ':' was
    // consumed, and the remainder parsed as a TAG selector. That is the accident
    // by which `:root` used to "work" — it matched the HTML parser's synthetic
    // wrapper element, which happens to be named `root`.
    //
    // `[` belongs here for the same reason: `[hidden] { }` IS a selector, and
    // it must reach `parse_simple_selector` to be parsed (or, for a form this
    // engine cannot evaluate, reported and dropped) rather than fall into
    // recovery unnamed.
    return type == TokenType::Identifier || type == TokenType::Dot || type == TokenType::Hash ||
           type == TokenType::Star || type == TokenType::Colon || type == TokenType::LBracket;
}

Selector Parser::parse_selector() {
    Selector selector;
    m_pseudo_element = PseudoElement::None;
    skip_whitespace_tokens();
    if (!is_selector_start(peek().type)) {
        return selector;
    }

    // A pseudo-element ends its selector: `.a::before .b` is invalid, not a
    // descendant of a generated box.
    const auto parse_compound = [&] {
        if (m_pseudo_element != PseudoElement::None) {
            note_unsupported_selector("a compound selector after ::before/::after");
            selector.valid = false;
        }
        selector.parts.push_back(parse_simple_selector(selector.valid));
    };

    parse_compound();
    while (true) {
        bool saw_whitespace = false;
        while (peek().type == TokenType::Whitespace) {
            saw_whitespace = true;
            advance();
        }

        std::optional<Selector::Combinator> explicit_combinator;
        if (match(TokenType::Greater)) {
            explicit_combinator = Selector::Combinator::Child;
        } else if (match(TokenType::Plus)) {
            explicit_combinator = Selector::Combinator::NextSibling;
        } else if (match(TokenType::Tilde)) {
            explicit_combinator = Selector::Combinator::SubsequentSibling;
        }
        if (explicit_combinator) {
            while (peek().type == TokenType::Whitespace) {
                advance();
            }
            if (!is_selector_start(peek().type)) {
                break;
            }
            selector.combinators.push_back(*explicit_combinator);
            parse_compound();
            continue;
        }

        if (!saw_whitespace || !is_selector_start(peek().type)) {
            break;
        }
        selector.combinators.push_back(Selector::Combinator::Descendant);
        parse_compound();
    }
    if (selector.parts.size() > static_cast<size_t>(kMaxSelectorCompounds)) {
        note_unsupported_selector("a selector of more than " + std::to_string(kMaxSelectorCompounds) +
                                  " compound selectors");
        selector.valid = false;
    }
    selector.pseudo_element = m_pseudo_element;
    m_pseudo_element = PseudoElement::None;
    return selector;
}

namespace {

// The non-functional pseudo-classes, keyed by name. `:first-child` and company
// live here rather than in the functional table because they take no argument —
// but they are still the positional matchers, so they carry the An+B pattern
// the spec defines them as.
std::optional<SelectorPart::Pseudo> lookup_plain_pseudo(std::string_view name) {
    using PseudoClass = SelectorPart::PseudoClass;
    const auto simple = [](PseudoClass type) { return SelectorPart::Pseudo{type, {}, {}}; };
    const auto positional = [](PseudoClass type) { return SelectorPart::Pseudo{type, NthPattern{0, 1}, {}}; };
    if (name == "hover") return simple(PseudoClass::Hover);
    if (name == "active") return simple(PseudoClass::Active);
    if (name == "focus") return simple(PseudoClass::Focus);
    if (name == "visited") return simple(PseudoClass::Visited);
    if (name == "link") return simple(PseudoClass::Link);
    if (name == "root") return simple(PseudoClass::Root);
    // The state lives on the `checked` attribute, which is where the input
    // painter reads it and the script host writes it, so there is nothing new to
    // track — only a selector that can ask.
    if (name == "checked") return simple(PseudoClass::Checked);

    if (name == "first-child") return positional(PseudoClass::NthChild);
    if (name == "last-child") return positional(PseudoClass::NthLastChild);
    if (name == "first-of-type") return positional(PseudoClass::NthOfType);
    if (name == "last-of-type") return positional(PseudoClass::NthLastOfType);
    if (name == "only-child") return simple(PseudoClass::OnlyChild);
    if (name == "only-of-type") return simple(PseudoClass::OnlyOfType);
    return std::nullopt;
}

std::optional<SelectorPart::PseudoClass> lookup_nth_pseudo(std::string_view name) {
    using PseudoClass = SelectorPart::PseudoClass;
    if (name == "nth-child") return PseudoClass::NthChild;
    if (name == "nth-last-child") return PseudoClass::NthLastChild;
    if (name == "nth-of-type") return PseudoClass::NthOfType;
    if (name == "nth-last-of-type") return PseudoClass::NthLastOfType;
    return std::nullopt;
}

}  // namespace

// Rebuilds the source text of a balanced `(...)` group as a flat string, with
// each whitespace run collapsed to one space, and leaves the cursor after the
// closing paren.
//
// An+B is read from text rather than from tokens on purpose. The tokenizer has
// no concept of the microsyntax, so it splits it unpredictably — `2n+1` arrives
// as three tokens, `-n+3` as two, and `n-1` as ONE, because '-' is an identifier
// character. Reassembling the characters and scanning them is both shorter and
// far easier to be confident about than a token-shaped grammar with those cases
// spelled out.
std::string Parser::read_parenthesized_text() {
    if (peek().type != TokenType::LParen) {
        return {};
    }
    advance();
    std::string text;
    int depth = 1;
    while (!eof()) {
        if (peek().type == TokenType::LParen) ++depth;
        if (peek().type == TokenType::RParen) {
            --depth;
            if (depth == 0) {
                advance();
                break;
            }
        }
        const Token& token = advance();
        if (token.type == TokenType::Whitespace) {
            text.push_back(' ');
            continue;
        }
        append_source_text(text, token);
    }
    return text;
}

// Parses the argument of `:not(...)` — a comma-separated list of compound
// selectors — into `out`. Returns false when any of them is something this
// engine cannot evaluate, which invalidates the whole selector: a `:not()` whose
// argument is only half understood would match the wrong complement, and
// matching the inverse of what an author wrote is the exact failure story 10.5.1
// existed to end.
bool Parser::parse_not_argument(std::vector<SelectorPart>& out) {
    while (true) {
        skip_whitespace_tokens();
        if (!is_selector_start(peek().type)) {
            return false;
        }
        bool argument_valid = true;
        SelectorPart part = parse_simple_selector(argument_valid);
        if (!argument_valid) {
            return false;
        }
        out.push_back(std::move(part));
        skip_whitespace_tokens();
        if (peek().type == TokenType::RParen || eof()) {
            return true;
        }
        // A combinator inside `:not()` is Selectors 4's complex-selector form
        // (`:not(.a > .b)`), which this engine does not evaluate. Rejecting it
        // is what keeps the "argument fully understood" contract above honest.
        if (!match(TokenType::Comma)) {
            return false;
        }
    }
}

// `:has()`'s argument is a RELATIVE selector list: each entry may lead with a
// combinator describing how it relates to the subject, and a bare compound means
// a descendant.
//
// Only a single compound per entry, as with `:not()`. A complex argument
// (`:has(.a .b)`) is rejected, which drops the rule — the same conservative
// answer the parser already gives for anything it cannot evaluate faithfully,
// and strictly better than the status quo where every `:has()` rule is dropped.
bool Parser::parse_has_argument(std::vector<SelectorPart>& out, std::vector<SelectorCombinator>& combinators) {
    while (true) {
        skip_whitespace_tokens();
        SelectorCombinator combinator = SelectorCombinator::Descendant;
        if (match(TokenType::Greater)) {
            combinator = SelectorCombinator::Child;
        } else if (match(TokenType::Plus)) {
            combinator = SelectorCombinator::NextSibling;
        } else if (match(TokenType::Tilde)) {
            combinator = SelectorCombinator::SubsequentSibling;
        }
        skip_whitespace_tokens();
        if (!is_selector_start(peek().type)) {
            return false;
        }
        bool argument_valid = true;
        SelectorPart part = parse_simple_selector(argument_valid);
        if (!argument_valid) {
            return false;
        }
        out.push_back(std::move(part));
        combinators.push_back(combinator);
        skip_whitespace_tokens();
        if (peek().type == TokenType::RParen || eof()) {
            return true;
        }
        if (!match(TokenType::Comma)) {
            return false;
        }
    }
}

// Parses `<name>(...)` with the cursor on the '('. On success the pseudo is
// appended to `part`; on failure nothing is appended and the group is consumed
// anyway, so the caller's only job is to invalidate the selector.
bool Parser::parse_functional_pseudo(const std::string& name, SelectorPart& part) {
    if (auto nth = lookup_nth_pseudo(name)) {
        const std::string argument = read_parenthesized_text();
        auto pattern = parse_an_plus_b(argument);
        if (!pattern) {
            return false;
        }
        part.pseudo_classes.push_back(SelectorPart::Pseudo{*nth, *pattern, {}});
        return true;
    }

    const bool is_not = name == "not";
    const bool is_has = name == "has";
    // `:not(:not(:not(...)))` nests, and every level is one more set of frames
    // on a recursive parse (and later on the matcher's and on `specificity()`'s
    // walk of the same arguments), so the nesting is capped.
    NestingGuard nesting(m_nesting_depth);
    if ((!is_not && !is_has) || nesting.too_deep() || (is_has && m_inside_has)) {
        skip_parenthesized_group();
        return false;
    }

    const size_t group_start = m_pos;
    advance();  // '('
    SelectorPart::Pseudo pseudo{is_has ? SelectorPart::PseudoClass::Has : SelectorPart::PseudoClass::Not, {}, {}, {}};
    const bool was_inside_has = m_inside_has;
    const bool was_inside_argument = m_inside_pseudo_argument;
    m_inside_has = was_inside_has || is_has;
    m_inside_pseudo_argument = true;
    const bool parsed = is_has ? parse_has_argument(pseudo.arguments, pseudo.argument_combinators)
                               : parse_not_argument(pseudo.arguments);
    m_inside_has = was_inside_has;
    m_inside_pseudo_argument = was_inside_argument;
    // Rewind and re-consume the group as an opaque unit either way: on failure
    // the cursor is stranded mid-argument, and on success the argument parser
    // stops AT the ')' without eating it. One path for both is less to get
    // wrong than two.
    m_pos = group_start;
    skip_parenthesized_group();
    if (!parsed || pseudo.arguments.empty()) {
        return false;
    }
    part.pseudo_classes.push_back(std::move(pseudo));
    return true;
}

// An attribute selector (Selectors 4 §6). The value is an identifier or a
// string; a number (`[width=100]`) is invalid per spec and is rejected, as are a
// namespace prefix (`[xlink|href]`) and any flag other than `i` or `s`.
std::optional<SelectorPart::Attribute> Parser::parse_attribute_selector() {
    using Match = SelectorPart::Attribute::Match;
    const auto is_delim = [](const Token& token, std::string_view text) {
        return token.type == TokenType::Delim && token.lexeme == text;
    };

    advance();  // '['
    skip_whitespace_tokens();
    if (peek().type != TokenType::Identifier) {
        return std::nullopt;
    }
    SelectorPart::Attribute attribute;
    attribute.name = Core::Utils::to_lower(std::string(advance().lexeme));
    skip_whitespace_tokens();
    if (match(TokenType::RBracket)) {
        return attribute;
    }

    // `=` alone, or one of `~ * ^ $ |` IMMEDIATELY followed by `=`. A
    // whitespace token between them makes it something else, which is rejected.
    if (is_delim(peek(), "=")) {
        attribute.match = Match::Equals;
    } else {
        const Token& op = peek();
        if (op.type == TokenType::Tilde) {
            attribute.match = Match::Includes;
        } else if (op.type == TokenType::Star) {
            attribute.match = Match::Substring;
        } else if (is_delim(op, "^")) {
            attribute.match = Match::Prefix;
        } else if (is_delim(op, "$")) {
            attribute.match = Match::Suffix;
        } else if (is_delim(op, "|")) {
            attribute.match = Match::DashMatch;
        } else {
            return std::nullopt;
        }
        advance();
        if (!is_delim(peek(), "=")) {
            return std::nullopt;
        }
    }
    advance();  // '='
    skip_whitespace_tokens();
    if (peek().type != TokenType::Identifier && peek().type != TokenType::String) {
        return std::nullopt;
    }
    attribute.value = std::string(advance().lexeme);
    skip_whitespace_tokens();
    if (peek().type == TokenType::Identifier) {
        const std::string flag = Core::Utils::to_lower(std::string(advance().lexeme));
        if (flag != "i" && flag != "s") {
            return std::nullopt;
        }
        attribute.case_insensitive = flag == "i";
        if (attribute.case_insensitive) {
            // Lowered once here; the matcher lowers only the element's side.
            attribute.value = Core::Utils::to_lower(attribute.value);
        }
        skip_whitespace_tokens();
    }
    if (!match(TokenType::RBracket)) {
        return std::nullopt;
    }
    return attribute;
}

SelectorPart Parser::parse_simple_selector(bool& valid) {
    SelectorPart selector;
    if (match(TokenType::Star)) {
        selector.tag = "*";
    } else if (peek().type == TokenType::Identifier) {
        // Type selectors match HTML elements ASCII-case-insensitively
        // (Selectors 4 §5.1), and the HTML parser stores every tag name
        // lowercased, so the selector is lowercased to meet it. Kept verbatim,
        // `TD { }` and `A:hover { }` — ordinary in older stylesheets — matched
        // nothing at all.
        selector.tag = Core::Utils::to_lower(std::string(advance().lexeme));
    }
    bool pseudo_element_here = false;
    while (true) {
        if (pseudo_element_here && (peek().type == TokenType::Dot || peek().type == TokenType::Hash ||
                                    peek().type == TokenType::Colon || peek().type == TokenType::LBracket)) {
            // `::before:hover` is valid CSS (a user-action pseudo-class may
            // follow a pseudo-element) but is not modelled: dropped, and said.
            note_unsupported_selector(describe_selector_context(selector, "::before/::after followed by more"));
            valid = false;
            pseudo_element_here = false;
        }
        if (match(TokenType::Dot)) {
            if (peek().type == TokenType::Identifier) {
                selector.classes.emplace_back(advance().lexeme);
                continue;
            }
            break;
        }
        if (match(TokenType::Hash)) {
            if (peek().type == TokenType::Identifier) {
                selector.id = advance().lexeme;
                continue;
            }
            break;
        }
        if (match(TokenType::Colon)) {
            // A second ':' means a PSEUDO-ELEMENT (`::before`). None are
            // implemented, and degrading `p::before` to `p` put declarations
            // meant for a generated box onto the real element.
            const bool pseudo_element = match(TokenType::Colon);
            if (peek().type != TokenType::Identifier) {
                valid = false;  // a bare ':' is not a selector
                break;
            }
            auto pseudo = Core::Utils::to_lower(std::string(advance().lexeme));
            // A functional pseudo (`:not(...)`, `:nth-child(2n+1)`). Whether it
            // is understood or not, the whole argument group has to be consumed
            // so the rule's `{` is still found and the block is consumed as a
            // unit; only the RULE is dropped, never the parse.
            const bool functional = peek().type == TokenType::LParen;
            const PseudoElement generated = !functional && pseudo == "before"  ? PseudoElement::Before
                                            : !functional && pseudo == "after" ? PseudoElement::After
                                                                               : PseudoElement::None;
            // `:before` and `:after` with ONE colon are the CSS 2 spelling of
            // the same pseudo-elements, and still the commoner one in older
            // stylesheets: seznam.cz's thumbnail is `.article__img-wrap:before`.
            if (pseudo_element || generated != PseudoElement::None) {
                // Only `::before` and `::after` generate boxes, and only at the
                // end of the top-level selector: not inside `:not()`/`:has()`,
                // and not twice. Anything else is dropped rather than degraded,
                // because degrading `p::selection` to `p` puts declarations
                // meant for a pseudo-element onto the real element.
                if (generated != PseudoElement::None && !m_inside_pseudo_argument &&
                    m_pseudo_element == PseudoElement::None) {
                    m_pseudo_element = generated;
                    pseudo_element_here = true;
                    continue;
                }
                if (functional) {
                    skip_parenthesized_group();
                }
                note_unsupported_selector(describe_selector_context(selector, "::" + pseudo));
                valid = false;
                continue;
            }
            if (functional) {
                const size_t group_start = m_pos;
                if (!parse_functional_pseudo(pseudo, selector)) {
                    // With the argument VERBATIM, not as `has()`. The bare form
                    // says a rule with `:has()` was dropped and nothing about
                    // why — and once `:has()` itself parses, "why" is the only
                    // question left. Two seznam.cz rules kept being reported as
                    // `.atm-collapsible:has()` after the selector landed, and
                    // whether the culprit was an attribute selector, a nested
                    // pseudo or a complex argument could not be read off the
                    // log at all. The source text answers it in one line.
                    note_unsupported_selector(
                        describe_selector_context(selector, ":" + pseudo + source_between(group_start, m_pos)));
                    valid = false;
                }
                continue;
            }
            if (auto plain = lookup_plain_pseudo(pseudo)) {
                selector.pseudo_classes.push_back(std::move(*plain));
            } else {
                note_unsupported_selector(describe_selector_context(selector, ":" + pseudo));
                valid = false;
            }
            continue;
        }
        if (peek().type == TokenType::LBracket) {
            const size_t group_start = m_pos;
            if (auto attribute = parse_attribute_selector()) {
                selector.attributes.push_back(std::move(*attribute));
                continue;
            }
            // Not understood (a namespace prefix, a number value, an unknown
            // flag or operator): the group is consumed so the prelude still
            // ends at its own `{`, and only this rule is dropped. A quoted
            // value is one String token, so a `{` or `]` inside it cannot end
            // the group early.
            m_pos = group_start + 1;
            while (!eof() && peek().type != TokenType::RBracket && peek().type != TokenType::LBrace &&
                   peek().type != TokenType::RBrace && peek().type != TokenType::Semicolon) {
                advance();
            }
            match(TokenType::RBracket);
            note_unsupported_selector(describe_selector_context(selector, source_between(group_start, m_pos)));
            valid = false;
            continue;
        }
        break;
    }
    return selector;
}

std::vector<Selector> Parser::parse_selectors() {
    std::vector<Selector> selectors;
    skip_whitespace_tokens();
    if (!is_selector_start(peek().type)) {
        return selectors;
    }
    selectors.push_back(parse_selector());
    skip_whitespace_tokens();
    while (match(TokenType::Comma)) {
        skip_whitespace_tokens();
        if (!is_selector_start(peek().type)) {
            break;
        }
        selectors.push_back(parse_selector());
        skip_whitespace_tokens();
    }
    // Per CSS Syntax, ONE invalid selector invalidates the whole rule, not just
    // its own branch of the list — `a, p::before { color: red }` styles no `a`
    // either. Returning an empty list is how the rule gets dropped; the caller
    // still consumes the block, so parsing continues normally from the next rule.
    for (const auto& selector : selectors) {
        if (!selector.valid) {
            return {};
        }
    }
    return selectors;
}

// The source text of a token span, for a diagnostic that has to show what it
// could not parse, or for a `var()` kept verbatim. Lexemes are substrings of the
// source (or decoded escapes that stand in for one), and a string is re-quoted,
// so concatenating them reproduces the author's spelling — whitespace tokens
// included, which is what keeps `:has(> .x)` readable.
std::string Parser::source_between(size_t from, size_t to) const {
    std::string text;
    for (size_t i = from; i < to && i < m_stream.tokens.size(); ++i) {
        append_source_text(text, m_stream.tokens[i]);
    }
    return text;
}

// Unsupported selector syntax is a real compatibility gap, so it is reported
// like one rather than silently dropped — the whole point of this story is that
// the engine stops PRETENDING to understand these.
void Parser::note_unsupported_selector(std::string_view text) {
    // Quoted up to a length. A pseudo-class nested past the limit is reported
    // by every level above the one that gave up, each time with all the text
    // inside it: 4000 levels would be megabytes of log for one rule. Cut, the
    // levels read alike and are reported once.
    const std::string quoted = excerpt_for_log(text);
    if (m_unsupported_selectors.should_log(quoted)) {
        HB_LOG_WARN("[parser] Unsupported CSS selector, rule dropped: " << quoted);
    }
}

// The compound selector this pseudo was attached to — `.c_kF:not(.open)` rather
// than a bare `not()`.
//
// The bare form dedupes to one line per pseudo KIND, which says a page uses
// `:not()` seventeen times and nothing about WHICH seventeen rules were lost.
// That is the wrong half of the information when a specific element is styled
// wrongly: a full-screen `position: fixed` overlay on super.cz stayed visible
// because a rule that hid it was dropped, and there was no way to ask which
// rule, or even whether one existed.
//
// Dropped rules are a compatibility gap the engine already reports honestly;
// this only makes the report searchable by the class name of the element you are
// looking at.
std::string Parser::describe_selector_context(const SelectorPart& part, std::string_view unsupported) {
    std::ostringstream os;
    if (!part.tag.empty()) os << part.tag;
    if (!part.id.empty()) os << "#" << part.id;
    for (const auto& cls : part.classes) os << "." << cls;
    os << unsupported;
    return os.str();
}

Property Parser::parse_property() {
    if (peek().type != TokenType::Identifier) return Property::Unknown;
    return parse_property_name(advance().lexeme);
}

Value Parser::parse_value() {
    if (eof()) return Value::identifier("");

    if (match(TokenType::Hash)) return parse_hash_value();
    if (peek().type == TokenType::Url) {
        return Value::url_value(std::string(advance().lexeme));
    }
    if (peek().type == TokenType::Identifier) return parse_identifier_value();
    if (peek().type == TokenType::Number) return parse_number_value();
    if (peek().type == TokenType::String) {
        // `Value` has no string type, so a string travels as an identifier
        // holding its contents. That is what the tokenizer used to make of it
        // anyway, minus the corruption: the `font` shorthand's quoted family
        // names are the one real consumer.
        return Value::identifier(std::string(advance().lexeme));
    }

    advance();
    return Value::identifier("");
}

// Consumes `!important` (whitespace allowed after the bang). Called with peek()
// on a Bang token; a bang followed by anything else is consumed and ignored.
bool Parser::consume_important_flag() {
    advance();  // '!'
    skip_whitespace_tokens();
    if (peek().type == TokenType::Identifier && Core::Utils::to_lower(std::string(peek().lexeme)) == "important") {
        advance();
        return true;
    }
    return false;
}

std::vector<Value> Parser::parse_value_list(bool* important) {
    std::vector<Value> values;
    // A `{` ends the list too: no ordinary property value contains a block, so
    // one here means the "declaration" was really a nested rule.
    while (!eof() && peek().type != TokenType::Semicolon && peek().type != TokenType::RBrace &&
           peek().type != TokenType::LBrace) {
        if (peek().type == TokenType::Whitespace) {
            advance();
            continue;
        }
        if (peek().type == TokenType::Bang) {
            bool flagged = consume_important_flag();
            if (important) *important |= flagged;
            continue;
        }
        if (peek().type == TokenType::Identifier) {
            size_t lookahead = m_pos + 1;
            while (lookahead < m_stream.tokens.size() && m_stream.tokens[lookahead].type == TokenType::Whitespace) {
                ++lookahead;
            }
            if (lookahead < m_stream.tokens.size() && m_stream.tokens[lookahead].type == TokenType::Colon) {
                break;
            }
        }
        // Preserve `/` as a marker so shorthands can split on it (the
        // `background` position/size and `font` size/line-height separator).
        if (peek().type == TokenType::Slash) {
            values.push_back(Value::identifier("/"));
            advance();
            continue;
        }
        if (peek().type == TokenType::Hash || peek().type == TokenType::Identifier ||
            peek().type == TokenType::Number || peek().type == TokenType::Url || peek().type == TokenType::String) {
            values.push_back(parse_value());
            continue;
        }
        advance();
    }
    return values;
}

std::vector<Declaration> Parser::parse_declaration_block() {
    return parse_declarations();
}

std::vector<Declaration> Parser::parse_declarations() {
    std::vector<Declaration> decls;
    while (!eof() && peek().type != TokenType::RBrace) {
        // A `{}` block inside a declaration list is a NESTED RULE (CSS
        // nesting, not implemented here) and is stepped over whole. Taken a
        // token at a time, its `}` closed the PARENT rule early: the parent's
        // remaining declarations spilled out to top level, and inside @media
        // the enclosing block closed too, so every rule after it lost its
        // condition.
        if (peek().type == TokenType::LBrace) {
            skip_braced_block();
            continue;
        }
        if (peek().type != TokenType::Identifier) {
            advance();
            continue;
        }
        const size_t first_token = m_pos;
        const size_t first_decl = decls.size();
        consume_declaration(decls);
        // A bad string (a quote left open at a newline) makes its whole
        // declaration invalid, whichever value grammar read it.
        for (size_t i = first_token; i < m_pos; ++i) {
            if (m_stream.tokens[i].type == TokenType::BadString) {
                decls.erase(decls.begin() + static_cast<std::ptrdiff_t>(first_decl), decls.end());
                break;
            }
        }
    }
    return decls;
}

Property Parser::parse_property_name(std::string_view name) const {
    return PropertyRegistry::parse_property_name(name);
}

Value Parser::parse_hash_value() {
    if (peek().type == TokenType::Identifier || peek().type == TokenType::Number) {
        std::string hex;
        while (peek().type == TokenType::Identifier || peek().type == TokenType::Number) {
            hex.append(advance().lexeme);
        }
        if (auto color = Core::Utils::parse_hex_color(hex)) {
            return Value::color_value(*color);
        }
        return Value::identifier("#" + hex);
    }
    return Value::identifier("#");
}

Value Parser::parse_identifier_value() {
    std::string ident = std::string(advance().lexeme);
    if (ident == "rgb" || ident == "rgba") {
        if (auto color = parse_color_function()) {
            return Value::color_value(*color);
        }
        return Value::identifier(std::move(ident));
    }
    if (ident == "calc") {
        if (auto calc = parse_calc()) {
            return Value::calc_value(*calc);
        }
        // Unsupported calc() form (`*`, `/`, nested groups, an unknown unit):
        // `consume_declaration` drops the whole declaration on this marker, so
        // an earlier valid value of the property still applies.
        return Value::identifier(std::string(kUnsupportedCalc));
    }
    // The shared table (`Core::Utils`), not a private copy. The copy that used
    // to live here knew four names and disagreed with it about `green`
    // (T-CSS-TRANSPARENT-KEYWORD-1). NOT `parse_html_color`, which also accepts
    // bare hex and would turn any all-hex-digit keyword into a colour.
    if (auto color = Core::Utils::parse_named_color(ident)) {
        return Value::color_value(*color);
    }
    return Value::identifier(std::move(ident));
}

// Parses the argument list of rgb()/rgba(), delimiters included: since
// T-CSS-PAREN-TOKENS-1 the '(' and ')' are real tokens and must be consumed
// rather than ignored. Channels may be fractional (DDG uses rgba(137.5,...));
// alpha is 0..1 and scales to 0..255.
std::optional<Color> Parser::parse_color_function() {
    skip_whitespace_tokens();
    if (!match(TokenType::LParen)) {
        return std::nullopt;
    }
    auto read_number = [&]() -> std::optional<float> {
        skip_whitespace_tokens();
        if (peek().type != TokenType::Number) {
            return std::nullopt;
        }
        std::string text(advance().lexeme);
        float value = Core::Utils::parse_float(text).value_or(0.0f);
        if (match(TokenType::Percent)) {
            value = value * 255.0f / 100.0f;
        }
        return value;
    };
    auto expect_comma = [&]() {
        skip_whitespace_tokens();
        return match(TokenType::Comma);
    };

    auto r = read_number();
    if (!r || !expect_comma()) return std::nullopt;
    auto g = read_number();
    if (!g || !expect_comma()) return std::nullopt;
    auto b = read_number();
    if (!b) return std::nullopt;

    float alpha = 1.0f;
    skip_whitespace_tokens();
    if (match(TokenType::Comma)) {
        skip_whitespace_tokens();
        if (peek().type != TokenType::Number) {
            return std::nullopt;
        }
        std::string text(advance().lexeme);
        alpha = Core::Utils::parse_float(text).value_or(1.0f);
        if (match(TokenType::Percent)) {
            alpha /= 100.0f;
        }
    }

    auto clamp_channel = [](float value) {
        if (value < 0.0f) value = 0.0f;
        if (value > 255.0f) value = 255.0f;
        return static_cast<uint8_t>(value + 0.5f);
    };
    Color color;
    color.r = clamp_channel(*r);
    color.g = clamp_channel(*g);
    color.b = clamp_channel(*b);
    if (alpha < 0.0f) alpha = 0.0f;
    if (alpha > 1.0f) alpha = 1.0f;
    color.a = static_cast<uint8_t>(alpha * 255.0f + 0.5f);
    skip_whitespace_tokens();
    if (!match(TokenType::RParen)) {
        return std::nullopt;  // unbalanced: reject rather than guess where it ended
    }
    return color;
}

// Parses the additive subset of calc(): px and % terms joined by +/- (CSS
// requires whitespace around the operators, so `-` arrives as its own token).
// Since T-CSS-PAREN-TOKENS-1 the expression has real bounds — it ends at its
// own ')' instead of running to the end of the value — so `margin: calc(1px +
// 2px) auto` no longer swallows the `auto`. Anything outside the subset
// (multiplication, nested calc, other units, var()) fails and returns nullopt
// so the declaration is dropped. Called with the leading `calc` identifier
// already consumed.
std::optional<Value::Calc> Parser::parse_calc() {
    Value::Calc sum;
    float sign = 1.0f;
    bool expect_term = true;
    bool ok = true;
    bool any_term = false;
    skip_whitespace_tokens();
    if (!match(TokenType::LParen)) {
        return std::nullopt;
    }
    bool closed = false;
    while (!eof()) {
        TokenType type = peek().type;
        if (type == TokenType::RParen) {
            advance();
            closed = true;
            break;
        }
        // A nested group is outside the supported subset. Bail rather than
        // mis-total it — but keep consuming to the matching ')' so the caller
        // resumes at a sane place instead of mid-expression.
        if (type == TokenType::LParen) {
            ok = false;
            int depth = 0;
            do {
                if (peek().type == TokenType::LParen) ++depth;
                if (peek().type == TokenType::RParen) --depth;
                advance();
            } while (!eof() && depth > 0);
            continue;
        }
        if (type == TokenType::Semicolon || type == TokenType::RBrace || type == TokenType::Bang ||
            type == TokenType::End) {
            break;
        }
        if (type == TokenType::Whitespace) {
            advance();
            continue;
        }
        if (expect_term) {
            if (type != TokenType::Number) {
                ok = false;
                advance();
                continue;
            }
            float number = Core::Utils::parse_float(std::string(advance().lexeme)).value_or(0.0f);
            if (match(TokenType::Percent)) {
                sum.percent += sign * number;
                sum.has_percent = true;
            } else if (peek().type == TokenType::Identifier) {
                auto unit = StyleValueUtils::parse_unit_token(peek().lexeme);
                advance();
                if (unit == Unit::Px) {
                    sum.px += sign * number;
                } else if (unit && StyleValueUtils::is_resolvable_length_unit(*unit)) {
                    // em, rem and the viewport units: only the cascade knows
                    // their px value, so the term is kept per unit for it.
                    sum.relative[static_cast<std::size_t>(*unit)] += sign * number;
                } else {
                    ok = false;  // an unknown unit
                }
            } else {
                ok = false;  // a bare number is only valid as a multiplier
            }
            any_term = true;
            expect_term = false;
            continue;
        }
        if (type == TokenType::Plus) {
            advance();
            sign = 1.0f;
            expect_term = true;
            continue;
        }
        if (type == TokenType::Identifier && peek().lexeme == "-") {
            advance();
            sign = -1.0f;
            expect_term = true;
            continue;
        }
        // Any other operator (*, /) or stray token is outside the subset.
        ok = false;
        advance();
    }
    if (!ok || !any_term || expect_term || !closed) {
        return std::nullopt;
    }
    return sum;
}

Value Parser::parse_number_value() {
    std::string number_text = std::string(advance().lexeme);
    float number = Core::Utils::parse_float(number_text).value_or(0.0f);
    if (match(TokenType::Percent)) {
        return Value::length_value(number, Unit::Percent);
    }
    if (peek().type == TokenType::Identifier) {
        std::string unit_text = std::string(advance().lexeme);
        Unit unit = Unit::Unknown;
        if (auto parsed = StyleValueUtils::parse_unit_token(unit_text)) {
            unit = *parsed;
        }
        return Value::length_value(number, unit);
    }
    return Value::number_value(number);
}

std::string Parser::parse_font_family_list(bool* important) {
    std::string list;
    std::string current;

    auto push_current = [&]() {
        if (current.empty()) return;
        if (!list.empty()) {
            list.push_back(',');
        }
        list += current;
        current.clear();
    };

    while (!eof() && peek().type != TokenType::Semicolon && peek().type != TokenType::RBrace) {
        if (peek().type == TokenType::Whitespace) {
            advance();
            continue;
        }
        if (peek().type == TokenType::Bang) {
            bool flagged = consume_important_flag();
            if (important) *important |= flagged;
            continue;
        }
        if (peek().type == TokenType::Comma) {
            advance();
            push_current();
            continue;
        }
        // A quoted family is one name, kept whole: `"Font Awesome 5 Free"` used
        // to lose its `5`, a number token among the words, and with it any
        // match against the @font-face rule declaring that family.
        if (peek().type == TokenType::Identifier || peek().type == TokenType::String) {
            std::string ident = Core::Utils::to_lower(advance().lexeme);
            if (!current.empty()) {
                current.push_back(' ');
            }
            current += ident;
            continue;
        }
        advance();
    }
    push_current();
    return list;
}

// Consumes a balanced parenthesized group, assuming the cursor is on its '('.
// Used to step over function arguments this parser does not model, so the
// caller resumes at the token after the group rather than inside it.
void Parser::skip_parenthesized_group() {
    if (peek().type != TokenType::LParen) {
        return;
    }
    int depth = 0;
    do {
        if (peek().type == TokenType::LParen) ++depth;
        if (peek().type == TokenType::RParen) --depth;
        advance();
    } while (!eof() && depth > 0);
}

// Reads one grid track (a `<track-size>`) from the token stream and returns its
// canonical text: "N<unit>" | "N%" | "Nfr" | "auto". The tokenizer splits
// "100px" into Number + Identifier and "50%" into Number + Percent, so we peek
// the unit that follows a number. Unsupported sizes return empty and are skipped.
//
// `invalid` is set when the track is a length in a unit this engine cannot
// resolve; the caller drops the declaration and says so. The unit used to be
// read as `px` instead ("lenient"), for every unit but `px`, `em` and `fr` --
// so seznam.cz's `repeat(auto-fill,4.375rem)` asked for 4.375px tracks and
// `gap: 1rem` was a 1px gap, both silently. A resolvable unit is now kept by
// name; the apply hook resolves it where the font sizes and the viewport are
// known (`StyleValueUtils::parse_length_token`).
//
// `minmax_min`, when given, receives the MIN of a `minmax(min, max)`; the
// return value is still its max. `repeat(auto-fill, minmax(200px, 1fr))` is
// counted from the 200px and sized as the 1fr, so that caller needs both.
std::string Parser::read_one_grid_track(bool& invalid, std::string* minmax_min) {
    skip_whitespace_tokens();
    if (peek().type == TokenType::Identifier) {
        std::string id = Core::Utils::to_lower(std::string(advance().lexeme));
        if (id == ValueNames::Auto || id == "min-content" || id == "max-content") {
            return "auto";
        }
        // `minmax(minmax(minmax(...)))` is not valid grid syntax, but this
        // reader follows it, one call per level. Past the limit the group is
        // stepped over without recursing and the declaration is dropped.
        NestingGuard nesting(m_nesting_depth);
        if (nesting.too_deep()) {
            skip_parenthesized_group();
            invalid = true;
            return {};
        }
        // minmax(min, max): the track is at least `min` and at most `max`. This
        // engine has no track-sizing algorithm that can honour a range, so it
        // takes the MAX — which is the size the track gets whenever there is
        // room, and therefore the common case. Recorded as a deliberate
        // approximation rather than a silent one; a real implementation belongs
        // with the grid sizing algorithm, not the parser.
        if (id == "minmax" && peek().type == TokenType::LParen) {
            advance();  // "("
            std::string min_track = read_one_grid_track(invalid);
            skip_whitespace_tokens();
            match(TokenType::Comma);
            std::string max_track = read_one_grid_track(invalid);
            skip_whitespace_tokens();
            match(TokenType::RParen);
            if (minmax_min) *minmax_min = min_track;
            if (!max_track.empty()) return max_track;
            return min_track;
        }
        // fit-content(x) clamps to x when there is room; approximate as x.
        if (id == "fit-content" && peek().type == TokenType::LParen) {
            advance();  // "("
            std::string track = read_one_grid_track(invalid);
            skip_whitespace_tokens();
            match(TokenType::RParen);
            return track;
        }
        // Some other function (or an unsupported keyword): step over its whole
        // argument group so its contents are never mistaken for sibling tracks.
        if (peek().type == TokenType::LParen) {
            skip_parenthesized_group();
        }
        return {};  // unsupported -> skip
    }
    if (peek().type == TokenType::Number) {
        std::string num(advance().lexeme);
        if (peek().type == TokenType::Percent) {
            advance();
            return num + "%";
        }
        if (peek().type == TokenType::Identifier) {
            const std::string unit = Core::Utils::to_lower(std::string(advance().lexeme));
            if (unit == "fr") {
                return num + unit;
            }
            const auto length_unit = StyleValueUtils::parse_unit_token(unit);
            if (length_unit && StyleValueUtils::is_resolvable_length_unit(*length_unit)) {
                return num + unit;
            }
            invalid = true;  // `10qq`, `2ch`: not a size this engine can produce
            return {};
        }
        return num + "px";  // unitless -> px
    }
    advance();  // slash/comma/other -> skip
    return {};
}

namespace {
// Can a canonical track ("Npx", "N%", "Nfr", "auto") be counted with? A length
// or a percentage can; a flexible or intrinsic size cannot (CSS Grid 1 §7.2.3.1
// asks for a `<fixed-size>` in an auto-repeat for this reason).
bool is_definite_grid_track(std::string_view track) {
    if (track.empty() || track == ValueNames::Auto) {
        return false;
    }
    return !(track.size() > 2 && track.substr(track.size() - 2) == "fr");
}
}  // namespace

std::string Parser::parse_grid_track_list_text(bool& invalid, bool* important) {
    std::vector<std::string> tracks;
    bool has_auto_repeat = false;
    // Tracks outside an auto-repeat group; `tracks` also holds that group and
    // its two brackets. Both counts are held to `kMaxGridTracks`
    // (`style/types/GridLimits.h`): the limit is on what a value expands to,
    // not on the number written in `repeat()`.
    const auto limit = static_cast<size_t>(kMaxGridTracks);
    size_t explicit_count = 0;
    while (!eof() && peek().type != TokenType::Semicolon && peek().type != TokenType::RBrace) {
        if (peek().type == TokenType::Whitespace || peek().type == TokenType::Comma) {
            advance();
            continue;
        }
        if (peek().type == TokenType::Bang) {
            bool flagged = consume_important_flag();
            if (important) *important |= flagged;
            continue;
        }
        if (peek().type == TokenType::Identifier &&
            Core::Utils::to_lower(std::string(peek().lexeme)) == ValueNames::Repeat) {
            // repeat(<count>, <track-list>). This used to have to swallow the
            // REST of the track list, because with parens dropped there was no
            // way to see where the group ended — so `repeat(2, 1fr) 100px` lost
            // its trailing track and repeat() had to come last. Real paren
            // tokens (T-CSS-PAREN-TOKENS-1) give the group a boundary, so it can
            // now appear anywhere in the list.
            advance();  // "repeat"
            skip_whitespace_tokens();
            if (peek().type != TokenType::LParen) {
                continue;  // not a function call after all; nothing to expand
            }
            advance();  // "("
            skip_whitespace_tokens();
            // The count is a positive integer, or `auto-fill` / `auto-fit`: as
            // many repetitions as fit the container, which only layout knows.
            // Those two used to read as a count of zero, which dropped the
            // track list whole and said nothing -- seznam.cz's services panel
            // (`grid-template-columns:repeat(auto-fill,4.375rem)`) was one
            // full-width column of 25 links (T-CSS-GRID-REPEAT-AUTO-FILL-1).
            // They are passed on instead, as a bracketed group in the canonical
            // text: `auto-fill( <track>[/<count size>] ... )`.
            int count = 0;
            std::string auto_mode;
            if (peek().type == TokenType::Number) {
                // Held to one past the limit before the conversion: a float
                // too large for an int (`repeat(1e30, ...)`) has no defined
                // conversion, and anything over the limit is refused below.
                const float written = Core::Utils::parse_float(advance().lexeme).value_or(0.0f);
                count = written >= 1.0f ? static_cast<int>(std::min(written, static_cast<float>(kMaxGridTracks) + 1.0f))
                                        : 0;
            } else if (peek().type == TokenType::Identifier) {
                std::string keyword = Core::Utils::to_lower(std::string(advance().lexeme));
                if (keyword == "auto-fill" || keyword == "auto-fit") {
                    auto_mode = std::move(keyword);
                }
            }
            skip_whitespace_tokens();
            if (peek().type == TokenType::Comma) advance();
            std::vector<std::string> repeated;
            while (!eof() && peek().type != TokenType::RParen && peek().type != TokenType::Semicolon &&
                   peek().type != TokenType::RBrace) {
                if (peek().type == TokenType::Whitespace || peek().type == TokenType::Comma) {
                    advance();
                    continue;
                }
                if (peek().type == TokenType::Bang) {
                    bool flagged = consume_important_flag();
                    if (important) *important |= flagged;
                    continue;
                }
                std::string minmax_min;
                std::string track = read_one_grid_track(invalid, &minmax_min);
                if (track.empty()) {
                    continue;
                }
                if (!auto_mode.empty()) {
                    // The size the repetitions are COUNTED with: the track's
                    // max if that is definite, else its min (CSS Grid 1
                    // §7.2.3.2). A track with neither -- `repeat(auto-fill,
                    // 1fr)` -- has no count and the declaration is invalid.
                    const std::string& count_size = is_definite_grid_track(track) ? track : minmax_min;
                    if (!is_definite_grid_track(count_size)) {
                        invalid = true;
                    } else if (count_size != track) {
                        track += "/" + count_size;
                    }
                }
                if (repeated.size() >= limit) {
                    invalid = true;  // read on to the end of the group, keep nothing more
                    continue;
                }
                repeated.push_back(std::move(track));
            }
            match(TokenType::RParen);
            if (!auto_mode.empty()) {
                // One auto-repeat per track list; a second has no meaning.
                if (has_auto_repeat || repeated.empty()) {
                    invalid = true;
                }
                has_auto_repeat = true;
                tracks.push_back(auto_mode + "(");
                tracks.insert(tracks.end(), repeated.begin(), repeated.end());
                tracks.emplace_back(")");
            } else if (count > 0 && !repeated.empty() && static_cast<size_t>(count) <= limit &&
                       explicit_count + static_cast<size_t>(count) * repeated.size() <= limit) {
                for (int i = 0; i < count; ++i) {
                    tracks.insert(tracks.end(), repeated.begin(), repeated.end());
                }
                explicit_count += static_cast<size_t>(count) * repeated.size();
            } else {
                // `repeat(0, ...)`, `repeat(fill, ...)`, `repeat(3)`: not a
                // repeat this engine can expand. It used to contribute no
                // tracks and leave the rest of the list standing, silently.
                // Likewise one that would take the list past the track limit.
                invalid = true;
            }
            continue;  // tracks may follow the group
        }
        std::string track = read_one_grid_track(invalid);
        if (track.empty()) {
            continue;
        }
        if (explicit_count >= limit) {
            invalid = true;
            continue;
        }
        tracks.push_back(std::move(track));
        ++explicit_count;
    }
    std::string out;
    for (const auto& track : tracks) {
        if (!out.empty()) out.push_back(' ');
        out += track;
    }
    return out;
}

std::string Parser::parse_grid_placement_text(bool* important) {
    // Reads `<start> [ / <end> ]`, where each side is a line number, `span N`, or
    // `auto`. Canonicalized to "line/span" (line 0 = auto-place, span >= 1).
    struct Side {
        bool is_span = false;
        bool is_auto = false;
        int value = 0;  // line number, or span count when is_span
    };
    auto read_side = [&]() -> Side {
        Side side;
        while (!eof() && peek().type != TokenType::Semicolon && peek().type != TokenType::RBrace &&
               peek().type != TokenType::Slash) {
            if (peek().type == TokenType::Whitespace) {
                advance();
                continue;
            }
            if (peek().type == TokenType::Bang) {
                bool flagged = consume_important_flag();
                if (important) *important |= flagged;
                continue;
            }
            if (peek().type == TokenType::Identifier) {
                std::string id = Core::Utils::to_lower(std::string(advance().lexeme));
                if (id == ValueNames::Span) {
                    side.is_span = true;
                } else if (id == ValueNames::Auto) {
                    side.is_auto = true;
                }
                continue;
            }
            if (peek().type == TokenType::Number) {
                // Held to a range before the conversion and the subtractions
                // below: a float too large for an int (`grid-row: 99999999999`)
                // has no defined conversion, and `-2000000000 / 2000000000`
                // overflowed the difference. The range is far outside
                // `kMaxGridTracks`, so what layout clamps to is unchanged.
                constexpr float kMaxWrittenLine = 1000000.0f;
                const float written = Core::Utils::parse_float(advance().lexeme).value_or(0.0f);
                side.value = static_cast<int>(std::clamp(written, -kMaxWrittenLine, kMaxWrittenLine));
                continue;
            }
            advance();
        }
        return side;
    };

    Side start = read_side();
    Side end;
    bool has_end = false;
    if (peek().type == TokenType::Slash) {
        advance();
        end = read_side();
        has_end = true;
    }

    int line = 0;  // 0 = auto
    int span = 1;
    if (start.is_span) {
        span = std::max(1, start.value);
        if (has_end && !end.is_span && !end.is_auto && end.value != 0) {
            line = end.value - span;  // `span S / M`
        }
    } else if (!start.is_auto && start.value != 0) {
        line = start.value;
        if (has_end) {
            if (end.is_span) {
                span = std::max(1, end.value);
            } else if (!end.is_auto && end.value != 0) {
                span = std::max(1, end.value - start.value);  // `N / M`
            }
        }
    } else if (has_end && end.is_span) {
        span = std::max(1, end.value);  // `auto / span S`
    }
    if (line < 0) line = 0;
    return std::to_string(line) + "/" + std::to_string(span);
}

std::string Parser::parse_gap_text(bool& invalid, bool* important) {
    // gap: <row-gap> [<column-gap>]. Each is a length; canonicalized to
    // "<row> <col>" (one value applies to both). % is unsupported (dropped).
    std::vector<std::string> parts;
    while (!eof() && peek().type != TokenType::Semicolon && peek().type != TokenType::RBrace && parts.size() < 2) {
        if (peek().type == TokenType::Whitespace) {
            advance();
            continue;
        }
        if (peek().type == TokenType::Bang) {
            bool flagged = consume_important_flag();
            if (important) *important |= flagged;
            continue;
        }
        std::string track = read_one_grid_track(invalid);  // reuses the length reader
        if (!track.empty()) parts.push_back(std::move(track));
    }
    if (parts.empty()) return {};
    if (parts.size() == 1) return parts[0] + " " + parts[0];
    return parts[0] + " " + parts[1];
}

std::string Parser::read_raw_value_text(bool* important) {
    std::string raw;
    while (!eof() && peek().type != TokenType::Semicolon && peek().type != TokenType::RBrace) {
        if (peek().type == TokenType::Bang) {
            bool flagged = consume_important_flag();
            if (important) *important |= flagged;
            continue;
        }
        // Quotes kept: `--x: "a;b"` must substitute as a string, not as a `;`.
        append_source_text(raw, advance());
    }
    auto trimmed = Core::Utils::trim_ascii_whitespace(raw);
    return std::string(trimmed);
}

namespace {

// --- value expanders (story 10.5.4) ----------------------------------------
// These were the bodies of one 33-case switch inside `consume_declaration`,
// which measured CCN 206 / 486 NLOC - by far the worst hotspot in the tree (the
// next was 117). Every new property's value grammar meant another branch in it.
//
// They are FREE functions, not members: none of them touches the token stream
// or any parser state. They take a parsed value list and turn it into
// declarations, which is a pure transformation, and saying so in the signature
// is most of the value of the split. Anything that still needs the cursor
// (font-family, the grid trio) stays a member - see
// `consume_raw_value_declaration`.
//
// Bodies were moved VERBATIM apart from `push_decl(` -> `out.emit(`. This is a
// behaviour-preserving refactor and was kept textually traceable on purpose.

// Where an expander puts what it produces, plus the `!important` flag that
// applies to every declaration coming from this one source declaration.
struct ValueSink {
    std::vector<Declaration>& decls;
    bool important;

    void emit(Property property, Value value) const {
        Declaration decl;
        decl.property = property;
        decl.value = std::move(value);
        decl.important = important;
        decls.push_back(std::move(decl));
    }

    // The 1-4 value edge shorthand (margin/padding): one value applies to all
    // four sides, two are vertical/horizontal, three leaves left mirroring
    // right.
    void emit_edges(const std::vector<Value>& values, Property top, Property right, Property bottom,
                    Property left) const {
        if (values.empty()) {
            return;
        }
        const size_t count = values.size();
        const Value& top_value = values[0];
        const Value& right_value = count > 1 ? values[1] : values[0];
        const Value& bottom_value = count > 2 ? values[2] : values[0];
        const Value& left_value = count > 3 ? values[3] : (count > 1 ? values[1] : values[0]);
        emit(top, top_value);
        emit(right, right_value);
        emit(bottom, bottom_value);
        emit(left, left_value);
    }
};

// An expander returns true when it has fully handled the declaration. Returning
// false falls through to the default "emit the first value as-is", which is
// what every plain longhand wants.
using ValueExpander = bool (*)(Property property, std::vector<Value>& values, const ValueSink& out);

bool expand_margin(Property, std::vector<Value>& values, const ValueSink& out) {
    out.emit_edges(values, Property::MarginTop, Property::MarginRight, Property::MarginBottom, Property::MarginLeft);
    return true;
}

// `overflow: <x> <y>` — one value applies to both axes, two name them in order
// (css-overflow-3 §3). Taking only the first and applying it to both turns
// `overflow: hidden auto` — "no sideways scrollbar, vertical as needed" — into
// "this element does not scroll", and on `body` that propagates to the viewport
// and pins the whole page.
bool expand_overflow(Property, std::vector<Value>& values, const ValueSink& out) {
    if (values.empty()) {
        return true;
    }
    out.emit(Property::OverflowX, values[0]);
    out.emit(Property::OverflowY, values.size() > 1 ? values[1] : values[0]);
    return true;
}

bool expand_inset(Property, std::vector<Value>& values, const ValueSink& out) {
    out.emit_edges(values, Property::Top, Property::Right, Property::Bottom, Property::Left);
    return true;
}

bool expand_padding(Property, std::vector<Value>& values, const ValueSink& out) {
    out.emit_edges(values, Property::PaddingTop, Property::PaddingRight, Property::PaddingBottom,
                   Property::PaddingLeft);
    return true;
}

// The longhands a `border` / `border-<side>` declaration sets. A side
// shorthand sets that side ONLY: `border-right: none` emitted the one
// `border-style` for all four sides, which took the whole frame off the
// seznam.cz search field, and `border-top: 1px solid red` turned every side red
// (T-CSS-BORDER-STYLE-PER-SIDE-1).
struct BorderLonghands {
    Property width;
    std::span<const Property> styles;
    Property color;
};

BorderLonghands border_longhands_for(Property shorthand) {
    static constexpr Property kAllStyles[] = {Property::BorderTopStyle, Property::BorderRightStyle,
                                              Property::BorderBottomStyle, Property::BorderLeftStyle};
    static constexpr Property kTop[] = {Property::BorderTopStyle};
    static constexpr Property kRight[] = {Property::BorderRightStyle};
    static constexpr Property kBottom[] = {Property::BorderBottomStyle};
    static constexpr Property kLeft[] = {Property::BorderLeftStyle};
    switch (shorthand) {
        case Property::BorderTop:
            return {Property::BorderTopWidth, kTop, Property::BorderTopColor};
        case Property::BorderRight:
            return {Property::BorderRightWidth, kRight, Property::BorderRightColor};
        case Property::BorderBottom:
            return {Property::BorderBottomWidth, kBottom, Property::BorderBottomColor};
        case Property::BorderLeft:
            return {Property::BorderLeftWidth, kLeft, Property::BorderLeftColor};
        default:
            return {Property::BorderWidth, kAllStyles, Property::BorderColor};
    }
}

bool expand_border_shorthand(Property property, std::vector<Value>& values, const ValueSink& out) {
    const BorderLonghands longhands = border_longhands_for(property);
    // `border: none` (or `0 none`) removes the border entirely.
    for (const auto& value : values) {
        if (value.type == Value::Type::Identifier && value.ident == ValueNames::None) {
            out.emit(longhands.width, Value::length_value(0.0f, Unit::Px));
            for (const Property style : longhands.styles) {
                out.emit(style, Value::identifier(std::string(ValueNames::None)));
            }
            return true;
        }
    }
    // No `var()` reaches an expander: a declaration holding one is kept as
    // text until StyleEngine has substituted it, then parsed through here
    // (`consume_pending_substitution_declaration`).

    std::optional<Value> border_width;
    std::optional<Value> border_style;
    std::optional<Value> border_color;
    // Each component may appear at most once and everything must be one of the
    // three. An invalid declaration is dropped WHOLE rather than partially
    // applied: `border: 2px solid red potato` must leave the border alone, not
    // quietly keep the parts it recognised. Emitting nothing and returning
    // `true` is how this says "consumed, and invalid" — returning false would
    // make the caller emit the raw value instead.
    for (const auto& value : values) {
        if (value.type == Value::Type::Length) {
            if (border_width) return true;
            border_width = value;
            continue;
        }
        if (value.type == Value::Type::Color) {
            if (border_color) return true;
            border_color = value;
            continue;
        }
        // Every border-style keyword, from the one list. This used to name
        // five of the ten by hand, so `dashed`, `dotted`, `double` and `hidden`
        // fell through: the width was applied, the style was not, and painting
        // is gated on the style (T-CSS-BORDER-STYLE-VALUES-1).
        if (value.type == Value::Type::Identifier && ValueNames::is_border_style(value.ident)) {
            if (border_style) return true;
            border_style = value;
            continue;
        }
        // `thin`/`medium`/`thick` are border-WIDTH keywords, so they must be
        // recognised here or strict validation drops the whole declaration.
        // `border: thin solid red` is ordinary CSS, and the first cut of this
        // validation rejected it outright — caught by probing real-world border
        // values before merging rather than by a user losing every such border.
        if (value.type == Value::Type::Identifier && !border_width) {
            if (value.ident == ValueNames::Thin) {
                border_width = Value::length_value(1.0f, Unit::Px);
                continue;
            }
            if (value.ident == ValueNames::Medium) {
                border_width = Value::length_value(3.0f, Unit::Px);
                continue;
            }
            if (value.ident == ValueNames::Thick) {
                border_width = Value::length_value(5.0f, Unit::Px);
                continue;
            }
        }
        // A bare `0` is a width.
        if (value.type == Value::Type::Number && value.number == 0.0f && !border_width) {
            border_width = value;
            continue;
        }
        // A colour that the tokenizer did not type as a Color arrives as an
        // Identifier — `currentColor`, and any named colour it does not know.
        // Tolerated rather than rejected: dropping a border because we failed
        // to recognise its colour would be the strictness working against the
        // author, which is the opposite of the point.
        if (value.type == Value::Type::Identifier && !border_color) {
            border_color = value;
            continue;
        }
        return true;
    }
    if (border_width) {
        out.emit(longhands.width, *border_width);
    }
    if (border_style) {
        for (const Property style : longhands.styles) {
            out.emit(style, *border_style);
        }
    }
    if (border_color) out.emit(longhands.color, *border_color);
    return true;
}

// `border-style: <top> [<right> [<bottom> [<left>]]]`, the edge pattern of
// `margin`. Every value must be a border style, or the declaration is dropped
// whole; a lone CSS-wide keyword goes to all four sides.
bool expand_border_style_shorthand(Property, std::vector<Value>& values, const ValueSink& out) {
    if (values.empty() || values.size() > 4) {
        return true;
    }
    const bool lone_inherit =
        values.size() == 1 && values[0].type == Value::Type::Identifier && values[0].ident == "inherit";
    if (!lone_inherit) {
        for (const auto& value : values) {
            if (value.type != Value::Type::Identifier || !ValueNames::is_border_style(value.ident)) {
                return true;
            }
        }
    }
    out.emit_edges(values, Property::BorderTopStyle, Property::BorderRightStyle, Property::BorderBottomStyle,
                   Property::BorderLeftStyle);
    return true;
}

bool expand_border_radius(Property, std::vector<Value>& values, const ValueSink& out) {
    // `border-radius` shorthand: 1-4 lengths mapped to the four corners.
    // (The elliptical `/ <vertical>` syntax is not supported; DDG's
    // controls use circular radii only.) Vendor-prefixed shorthands
    // resolve to this same property, so they land here too.
    std::vector<Value> radii;
    for (const auto& value : values) {
        if (value.type == Value::Type::Length || value.type == Value::Type::Number) {
            radii.push_back(value);
        }
        if (radii.size() == 4) {
            break;
        }
    }
    // Corners take the 1-4 value pattern of the edge shorthands, clockwise from
    // top-left, so the one helper serves both.
    out.emit_edges(radii, Property::BorderTopLeftRadius, Property::BorderTopRightRadius,
                   Property::BorderBottomRightRadius, Property::BorderBottomLeftRadius);
    return true;
}

bool expand_font_shorthand(Property, std::vector<Value>& values, const ValueSink& out) {
    std::optional<Value> font_style;
    std::optional<Value> font_weight;
    std::optional<Value> font_size;
    std::optional<Value> line_height;
    std::vector<Value> font_family_tokens;

    bool after_size = false;
    for (const auto& value : values) {
        // The `/` between font-size and line-height is a separator, not
        // a family token.
        if (value.type == Value::Type::Identifier && value.ident == "/") {
            continue;
        }
        if (!after_size) {
            if (value.type == Value::Type::Identifier &&
                (value.ident == ValueNames::Italic || value.ident == ValueNames::Normal)) {
                font_style = value;
                continue;
            }
            if ((value.type == Value::Type::Identifier &&
                 (value.ident == ValueNames::Bold || value.ident == ValueNames::Normal)) ||
                value.type == Value::Type::Number) {
                font_weight = value;
                continue;
            }
            if (value.type == Value::Type::Length) {
                font_size = value;
                after_size = true;
                continue;
            }
        } else if (!line_height && (value.type == Value::Type::Length || value.type == Value::Type::Number)) {
            line_height = value;
            continue;
        }

        if (after_size) {
            font_family_tokens.push_back(value);
        }
    }

    if (font_style) {
        out.emit(Property::FontStyle, *font_style);
    }
    if (font_weight) {
        out.emit(Property::FontWeight, *font_weight);
    }
    if (font_size) {
        out.emit(Property::FontSize, *font_size);
    }
    if (line_height) {
        out.emit(Property::LineHeight, *line_height);
    }
    if (!font_family_tokens.empty()) {
        std::string family = join_value_list(font_family_tokens);
        if (!family.empty()) {
            out.emit(Property::FontFamily, Value::identifier(std::move(family)));
        }
    }
    return true;
}

bool expand_background_image(Property, std::vector<Value>& values, const ValueSink& out) {
    for (const auto& value : values) {
        if (value.type == Value::Type::Url) {
            out.emit(Property::BackgroundImage, value);
            return true;
        }
        if (value.type == Value::Type::Identifier && value.ident == ValueNames::None) {
            out.emit(Property::BackgroundImage, value);
            return true;
        }
    }
    return true;
}

// background-repeat/position/size, list-style and transform all keep their value
// as text for the applier to decode.
bool expand_joined_text(Property property, std::vector<Value>& values, const ValueSink& out) {
    std::string text = join_value_list(values);
    if (!text.empty()) {
        out.emit(property, Value::identifier(std::move(text)));
    }
    return true;
}

// Recognized-but-inert properties (e.g. transition, transform-origin): consume
// the whole value so it is not reported as unsupported. The applier ignores it
// (static application, T-ANIM-1).
bool expand_passthrough(Property property, std::vector<Value>& values, const ValueSink& out) {
    out.emit(property, Value::identifier(join_value_list(values)));
    return true;
}

bool expand_outline_shorthand(Property, std::vector<Value>& values, const ValueSink& out) {
    std::optional<Value> outline_width;
    std::optional<Value> outline_color;
    for (const auto& value : values) {
        if (!outline_width && value.type == Value::Type::Length) {
            outline_width = value;
            continue;
        }
        if (!outline_color && value.type == Value::Type::Color) {
            outline_color = value;
            continue;
        }
    }
    if (outline_width) {
        out.emit(Property::OutlineWidth, *outline_width);
    }
    if (outline_color) {
        out.emit(Property::OutlineColor, *outline_color);
    }
    if (!outline_width && !outline_color) {
        std::string text = join_value_list(values);
        if (!text.empty()) {
            out.emit(Property::Outline, Value::identifier(std::move(text)));
        }
    }
    return true;
}

bool expand_clip(Property property, std::vector<Value>& values, const ValueSink& out) {
    // Legacy `clip: rect(top, right, bottom, left)`. The value list drops
    // the parens and commas, so a rect arrives as [ident "rect"] followed
    // by four edge tokens. `clip: auto` (or any non-rect) leaves it
    // unclipped; emit the identifier so apply resets a prior clip.
    if (values.empty()) {
        return true;
    }
    if (values[0].type != Value::Type::Identifier || values[0].ident != "rect") {
        out.emit(property, values[0]);
        return true;
    }
    Value::Clip clip;
    std::optional<Length>* edges[4] = {&clip.top, &clip.right, &clip.bottom, &clip.left};
    size_t edge_index = 0;
    for (size_t i = 1; i < values.size() && edge_index < 4; ++i) {
        const Value& edge = values[i];
        if (edge.type == Value::Type::Identifier && edge.ident == ValueNames::Auto) {
            *edges[edge_index++] = std::nullopt;
        } else if (edge.type == Value::Type::Length) {
            *edges[edge_index++] = edge.length;
        } else if (edge.type == Value::Type::Number) {
            *edges[edge_index++] = Length{edge.number, Unit::Px};
        }
    }
    if (edge_index == 4) {
        out.emit(property, Value::clip_value(clip));
    }
    return true;
}

bool expand_box_shadow(Property property, std::vector<Value>& values, const ValueSink& out) {
    if (values.size() == 1 && values[0].type == Value::Type::Identifier && values[0].ident == ValueNames::None) {
        out.emit(property, values[0]);
        return true;
    }

    std::vector<Length> lengths;
    std::optional<Color> color;
    for (const auto& value : values) {
        if (value.type == Value::Type::Color && !color) {
            color = value.color;
            continue;
        }
        if (value.type == Value::Type::Length) {
            lengths.push_back(value.length);
            continue;
        }
        if (value.type == Value::Type::Number) {
            Length length;
            length.value = value.number;
            length.unit = Unit::Px;
            lengths.push_back(length);
        }
    }

    if (lengths.size() < 2) {
        return true;
    }

    Value::Shadow shadow;
    shadow.offset_x = lengths[0];
    shadow.offset_y = lengths[1];
    if (lengths.size() >= 3) {
        shadow.blur = lengths[2];
    }
    if (color) {
        shadow.color = *color;
    }

    out.emit(property, Value::shadow_value(shadow));
    return true;
}

bool expand_background_shorthand(Property, std::vector<Value>& values, const ValueSink& out) {
    std::vector<Value> position_values;
    std::vector<Value> size_values;
    // In `<position> / <size>`, everything after the slash is the size.
    bool after_slash = false;
    for (const auto& value : values) {
        if (value.type == Value::Type::Identifier && value.ident == "/") {
            after_slash = true;
            continue;
        }
        // A colour is a COLOUR LAYER only and must never clear an image from the
        // same shorthand: `url(x), linear-gradient(transparent, transparent)`
        // keeps the url layer. `transparent` used to need its own branch here to
        // get that treatment, because it did not parse as a colour; now it does,
        // and this is the branch it lands in.
        if (value.type == Value::Type::Color) {
            out.emit(Property::BackgroundColor, value);
            continue;
        }
        if (value.type == Value::Type::Url) {
            out.emit(Property::BackgroundImage, value);
            continue;
        }
        if (value.type == Value::Type::Identifier) {
            if (value.ident == ValueNames::None) {
                // `background: none` clears both color and image.
                out.emit(Property::BackgroundColor, value);
                out.emit(Property::BackgroundImage, Value::identifier(std::string(ValueNames::None)));
                continue;
            }
            if (value.ident == ValueNames::Repeat || value.ident == ValueNames::NoRepeat ||
                value.ident == ValueNames::RepeatX || value.ident == ValueNames::RepeatY) {
                out.emit(Property::BackgroundRepeat, value);
                continue;
            }
            if (value.ident == ValueNames::Cover || value.ident == ValueNames::Contain) {
                out.emit(Property::BackgroundSize, value);
                continue;
            }
            if (value.ident == ValueNames::Auto) {
                (after_slash ? size_values : position_values).push_back(value);
                continue;
            }
            if (value.ident == ValueNames::Left || value.ident == ValueNames::Right ||
                value.ident == ValueNames::Center || value.ident == ValueNames::Top ||
                value.ident == ValueNames::Bottom) {
                (after_slash ? size_values : position_values).push_back(value);
                continue;
            }
        }
        if (value.type == Value::Type::Length || value.type == Value::Type::Number) {
            (after_slash ? size_values : position_values).push_back(value);
        }
    }
    if (!position_values.empty()) {
        std::string position_text = join_value_list(position_values);
        if (!position_text.empty()) {
            out.emit(Property::BackgroundPosition, Value::identifier(std::move(position_text)));
        }
    }
    if (!size_values.empty()) {
        std::string size_text = join_value_list(size_values);
        if (!size_text.empty()) {
            out.emit(Property::BackgroundSize, Value::identifier(std::move(size_text)));
        }
    }
    return true;
}

// `flex-flow: <flex-direction> || <flex-wrap>` — either order, either omitted.
// A shorthand RESETS what it does not mention, so an omitted component emits
// its initial value rather than being left alone; `flex-flow: wrap` after an
// earlier `flex-direction: column` must give a wrapping ROW.
bool expand_flex_flow_shorthand(Property, std::vector<Value>& values, const ValueSink& out) {
    auto is_direction = [](std::string_view ident) {
        return ident == ValueNames::Row || ident == ValueNames::RowReverse || ident == ValueNames::Column ||
               ident == ValueNames::ColumnReverse;
    };
    auto is_wrap = [](std::string_view ident) {
        return ident == ValueNames::NoWrap || ident == ValueNames::Wrap || ident == ValueNames::WrapReverse;
    };

    // No `var()` reaches an expander: a declaration holding one is kept as
    // text until StyleEngine has substituted it, then parsed through here
    // (`consume_pending_substitution_declaration`).

    std::optional<Value> direction;
    std::optional<Value> wrap;
    // An INVALID declaration is dropped whole — it does not get partially
    // applied. `flex-flow: column potato` must leave both longhands alone, not
    // set the direction and reset the wrap. Emitting nothing and returning
    // `true` is how this expander says "consumed, and the declaration is
    // invalid": the caller only falls back to a raw emit when we return false.
    //
    // This is the same defect the branch exists to remove, one level down: a
    // shorthand meeting something it does not recognise and quietly keeping
    // the half it liked.
    for (const auto& value : values) {
        if (value.type != Value::Type::Identifier) {
            return true;
        }
        if (is_direction(value.ident)) {
            if (direction) return true;  // `flex-flow: row column`
            direction = value;
            continue;
        }
        if (is_wrap(value.ident)) {
            if (wrap) return true;  // `flex-flow: wrap nowrap`
            wrap = value;
            continue;
        }
        return true;  // an identifier belonging to neither component
    }
    if (!direction && !wrap) {
        return true;
    }
    out.emit(Property::FlexDirection, direction ? *direction : Value::identifier(std::string(ValueNames::Row)));
    out.emit(Property::FlexWrap, wrap ? *wrap : Value::identifier(std::string(ValueNames::NoWrap)));
    return true;
}

bool expand_flex_shorthand(Property, std::vector<Value>& values, const ValueSink& out) {
    // flex: none | auto | <grow> <shrink>? <basis>?
    std::optional<Value> grow;
    std::optional<Value> shrink;
    std::optional<Value> basis;
    if (values.size() == 1 && values[0].type == Value::Type::Identifier) {
        if (values[0].ident == ValueNames::None) {
            grow = Value::number_value(0.0f);
            shrink = Value::number_value(0.0f);
            basis = Value::identifier(std::string(ValueNames::Auto));
        } else if (values[0].ident == ValueNames::Auto) {
            grow = Value::number_value(1.0f);
            shrink = Value::number_value(1.0f);
            basis = Value::identifier(std::string(ValueNames::Auto));
        }
    }
    if (!grow && !shrink && !basis) {
        for (const auto& value : values) {
            if (value.type == Value::Type::Number) {
                if (!grow) {
                    grow = value;
                    continue;
                }
                if (!shrink) {
                    shrink = value;
                    continue;
                }
            } else if (!basis && (value.type == Value::Type::Length ||
                                  (value.type == Value::Type::Identifier && value.ident == ValueNames::Auto))) {
                basis = value;
            }
        }
        // Unitless single-value form (`flex: 1`) implies basis 0.
        if (grow && !basis) {
            basis = Value::length_value(0.0f, Unit::Px);
        }
    }
    if (grow) out.emit(Property::FlexGrow, *grow);
    if (shrink) out.emit(Property::FlexShrink, *shrink);
    if (basis) out.emit(Property::FlexBasis, *basis);
    return true;
}

// The dispatch table. Adding a property's value grammar is now: write an
// expander above, add one line here.
//
// Deliberately a switch rather than an array indexed by the enum, so -Wswitch
// exhaustiveness applies: a new ParserHook cannot be added without the compiler
// pointing at this function. That safety is worth more than an array lookup,
// and the edit is one line either way.
ValueExpander expander_for(PropertyRegistry::ParserHook hook) {
    switch (hook) {
        case PropertyRegistry::ParserHook::parse_margin_shorthand:
            return expand_margin;
        case PropertyRegistry::ParserHook::parse_overflow_shorthand:
            return expand_overflow;
        case PropertyRegistry::ParserHook::parse_inset_shorthand:
            return expand_inset;
        case PropertyRegistry::ParserHook::parse_padding_shorthand:
            return expand_padding;
        case PropertyRegistry::ParserHook::parse_border_shorthand:
            return expand_border_shorthand;
        case PropertyRegistry::ParserHook::parse_flex_flow_shorthand:
            return expand_flex_flow_shorthand;
        case PropertyRegistry::ParserHook::parse_border_style_shorthand:
            return expand_border_style_shorthand;
        case PropertyRegistry::ParserHook::parse_border_radius:
            return expand_border_radius;
        case PropertyRegistry::ParserHook::parse_font_shorthand:
            return expand_font_shorthand;
        case PropertyRegistry::ParserHook::parse_background_image:
            return expand_background_image;
        case PropertyRegistry::ParserHook::parse_background_repeat:
        case PropertyRegistry::ParserHook::parse_background_position:
        case PropertyRegistry::ParserHook::parse_background_size:
        case PropertyRegistry::ParserHook::parse_list_style_shorthand:
        case PropertyRegistry::ParserHook::parse_transform:
            return expand_joined_text;
        case PropertyRegistry::ParserHook::parse_passthrough:
            return expand_passthrough;
        case PropertyRegistry::ParserHook::parse_outline_shorthand:
            return expand_outline_shorthand;
        case PropertyRegistry::ParserHook::parse_clip:
            return expand_clip;
        case PropertyRegistry::ParserHook::parse_box_shadow:
            return expand_box_shadow;
        case PropertyRegistry::ParserHook::parse_background_shorthand:
            return expand_background_shorthand;
        case PropertyRegistry::ParserHook::parse_flex_shorthand:
            return expand_flex_shorthand;
        // No expander: the parsed value is emitted as-is. The grid trio and
        // font-family never reach here at all - they read raw tokens and are
        // intercepted before the value list is built.
        case PropertyRegistry::ParserHook::Unknown:
        case PropertyRegistry::ParserHook::parse_identifier:
        case PropertyRegistry::ParserHook::parse_font_size:
        case PropertyRegistry::ParserHook::parse_length_number:
        case PropertyRegistry::ParserHook::parse_length_auto:
        case PropertyRegistry::ParserHook::parse_length:
        case PropertyRegistry::ParserHook::parse_number_auto:
        case PropertyRegistry::ParserHook::parse_text_decoration:
        case PropertyRegistry::ParserHook::parse_font_family:
        case PropertyRegistry::ParserHook::parse_font_weight:
        case PropertyRegistry::ParserHook::parse_color:
        case PropertyRegistry::ParserHook::parse_opacity:
        case PropertyRegistry::ParserHook::parse_grid_track_list:
        case PropertyRegistry::ParserHook::parse_grid_placement:
        case PropertyRegistry::ParserHook::parse_gap:
        case PropertyRegistry::ParserHook::parse_content:
        case PropertyRegistry::ParserHook::Count:
            return nullptr;
    }
    return nullptr;
}

}  // namespace

std::vector<Property> substitution_targets(Property property) {
    using P = Property;
    switch (PropertyRegistry::parser_hook(property)) {
        case PropertyRegistry::ParserHook::parse_margin_shorthand:
            return {P::MarginTop, P::MarginRight, P::MarginBottom, P::MarginLeft};
        case PropertyRegistry::ParserHook::parse_padding_shorthand:
            return {P::PaddingTop, P::PaddingRight, P::PaddingBottom, P::PaddingLeft};
        case PropertyRegistry::ParserHook::parse_inset_shorthand:
            return {P::Top, P::Right, P::Bottom, P::Left};
        case PropertyRegistry::ParserHook::parse_overflow_shorthand:
            return {P::OverflowX, P::OverflowY};
        case PropertyRegistry::ParserHook::parse_border_shorthand: {
            const BorderLonghands longhands = border_longhands_for(property);
            std::vector<Property> targets{longhands.width, longhands.color};
            targets.insert(targets.end(), longhands.styles.begin(), longhands.styles.end());
            return targets;
        }
        case PropertyRegistry::ParserHook::parse_border_style_shorthand:
            return {P::BorderTopStyle, P::BorderRightStyle, P::BorderBottomStyle, P::BorderLeftStyle};
        case PropertyRegistry::ParserHook::parse_flex_flow_shorthand:
            return {P::FlexDirection, P::FlexWrap};
        case PropertyRegistry::ParserHook::parse_border_radius:
            return {P::BorderTopLeftRadius, P::BorderTopRightRadius, P::BorderBottomRightRadius,
                    P::BorderBottomLeftRadius};
        case PropertyRegistry::ParserHook::parse_font_shorthand:
            return {P::FontStyle, P::FontWeight, P::FontSize, P::LineHeight, P::FontFamily};
        case PropertyRegistry::ParserHook::parse_outline_shorthand:
            return {P::OutlineWidth, P::OutlineColor, P::Outline};
        case PropertyRegistry::ParserHook::parse_background_shorthand:
            return {P::BackgroundColor, P::BackgroundImage, P::BackgroundRepeat, P::BackgroundSize,
                    P::BackgroundPosition};
        case PropertyRegistry::ParserHook::parse_flex_shorthand:
            return {P::FlexGrow, P::FlexShrink, P::FlexBasis};
        default:
            // Every other expander emits the property itself
            // (`CSSParserTest.EveryExpansionLandsOnASubstitutionTarget`).
            return {property};
    }
}

// Reads the value of a property whose grammar needs the RAW TOKEN STREAM rather
// than a parsed value list - font-family's comma list, and the grid trio, whose
// repeat()/fr/span forms need control the generic list cannot give. Returns
// true when it consumed the declaration.
bool Parser::consume_raw_value_declaration(PropertyRegistry::ParserHook hook, Property property,
                                           std::vector<Declaration>& decls) {
    bool important = false;
    if (hook == PropertyRegistry::ParserHook::parse_font_family) {
        // A family list holding a `var()` never gets here: it is kept as text
        // and read by this same list parser after substitution
        // (`consume_pending_substitution_declaration`).
        std::string text = parse_font_family_list(&important);
        match(TokenType::Semicolon);  // consume if present
        if (!text.empty()) {
            ValueSink{decls, important}.emit(property, Value::identifier(std::move(text)));
        }
        return true;
    }

    if (hook == PropertyRegistry::ParserHook::parse_content) {
        return consume_content_declaration(property, decls);
    }

    // Grid values read raw tokens and canonicalize to a string the apply hook
    // decodes.
    std::string canonical;
    bool invalid = false;
    const size_t value_start = m_pos;
    if (hook == PropertyRegistry::ParserHook::parse_grid_track_list) {
        canonical = parse_grid_track_list_text(invalid, &important);
    } else if (hook == PropertyRegistry::ParserHook::parse_grid_placement) {
        canonical = parse_grid_placement_text(&important);
    } else if (hook == PropertyRegistry::ParserHook::parse_gap) {
        canonical = parse_gap_text(invalid, &important);
    } else {
        return false;  // not a raw-token grammar
    }
    const size_t value_end = m_pos;
    match(TokenType::Semicolon);  // consume if present
    if (invalid) {
        // The same rule, and the same line, as `drops_unusable_value`: an
        // invalid declaration is dropped so the valid one before it stands,
        // and it is named once so that the drop is not silent.
        const std::string text = std::string(PropertyRegistry::canonical_property_name(property)) + ": " +
                                 excerpt_for_log(source_between(value_start, value_end));
        if (m_unsupported_values.should_log(text)) {
            HB_LOG_WARN("[parser] Unsupported CSS value, declaration dropped: " << text);
        }
        return true;
    }
    if (!canonical.empty()) {
        ValueSink{decls, important}.emit(property, Value::identifier(std::move(canonical)));
    }
    return true;
}

// `--name: <anything>`. Custom properties keep their value as raw text; it is
// substituted at apply time, so nothing here may interpret it.
bool Parser::consume_custom_property_declaration(std::string_view property_name, std::vector<Declaration>& decls) {
    bool important = false;
    std::string raw_value = read_raw_value_text(&important);
    match(TokenType::Semicolon);  // consume if present
    if (raw_value.empty()) {
        return true;
    }
    Declaration decl;
    decl.property = Property::Custom;
    decl.custom_property = std::string(property_name);
    decl.value = Value::identifier(std::move(raw_value));
    decl.important = important;
    decls.push_back(std::move(decl));
    return true;
}

bool Parser::value_references_var() const {
    for (size_t i = m_pos; i < m_stream.tokens.size(); ++i) {
        const Token& token = m_stream.tokens[i];
        if (token.type == TokenType::Semicolon || token.type == TokenType::RBrace || token.type == TokenType::End) {
            return false;
        }
        // A `{` first means this is a nested rule read as a declaration
        // (`a:hover { ... }`), which `consume_declaration` steps over.
        if (token.type == TokenType::LBrace) {
            return false;
        }
        if (token.type == TokenType::Identifier && Core::Utils::equals_ignore_case(token.lexeme, "var") &&
            i + 1 < m_stream.tokens.size() && m_stream.tokens[i + 1].type == TokenType::LParen) {
            return true;
        }
    }
    return false;
}

// A declaration whose value holds `var()` anywhere: `border: 1px solid
// var(--c)`, `margin: 0 var(--gap)`, `width: calc(var(--w) - 2px)`.
//
// Its value does not exist until the cascade has chosen the custom properties,
// so nothing about it can be checked here (css-variables-1 §3). It is kept as
// TEXT, under every property the declaration would set, and StyleEngine
// substitutes the custom properties into the text and parses
// `<property>: <result>` through this same parser.
//
// This replaced a value-list model in which each `var(...)` was one opaque
// component. That worked only where an expander knew to pass the component
// through; everywhere else the declaration was lost. A `border` shorthand
// with a `var()` in it emitted its first value and nothing else, which on
// seznam.cz alone was 367 declarations: dividers, pill borders, the search
// field's frame.
bool Parser::consume_pending_substitution_declaration(Property property, std::string_view property_name,
                                                      std::vector<Declaration>& decls) {
    bool important = false;
    std::string text = read_raw_value_text(&important);
    match(TokenType::Semicolon);  // consume if present
    if (property == Property::Unknown) {
        report_unknown_property(property_name);
        return true;
    }
    if (text.empty()) {
        return false;
    }
    if (PropertyRegistry::has_legacy_keywords(property_name)) {
        // The substituted text is re-read as the STANDARD property, which does
        // not know the legacy keywords, so `-webkit-box-orient: var(--o)`
        // could only ever fail. Dropped here, where it can be named.
        const std::string dropped = std::string(property_name) + ": " + excerpt_for_log(text);
        if (m_unsupported_values.should_log(dropped)) {
            HB_LOG_WARN("[parser] Unsupported CSS value, declaration dropped: " << dropped);
        }
        return true;
    }
    const ValueSink out{decls, important};
    for (const Property target : substitution_targets(property)) {
        out.emit(target, Value::pending_substitution(property, text));
    }
    return true;
}

// Unrecognized vendor-prefixed properties are non-standard; drop them silently
// (T-CSS-COMPAT-ALIAS-1) so legacy CSS does not flood the log. Unknown standard
// properties still warn, keeping real gaps visible.
void Parser::report_unknown_property(std::string_view property_name) {
    if (property_name.empty()) {
        return;
    }
    if (!PropertyRegistry::is_vendor_prefixed_name(property_name) && m_unknown_properties.should_log(property_name)) {
        HB_LOG_WARN("[parser] Unsupported CSS property encountered: " << property_name);
    }
}

// Reads one `property: value` pair and appends the declarations it expands to.
//
// This used to carry every property's value grammar inline (CCN 206 / 486 NLOC,
// the worst function in the tree). Story 10.5.4 moved that out: the shorthand
// grammars are free functions above, reached through `expander_for`, and the
// two grammars that need the raw token stream are the helpers just above. What
// is left here is the shape shared by all of them - name, colon, value, var()
// packaging - and the dispatch.
// A declaration whose value holds a length in a unit this engine does not
// know (`10qq`, `1dvh`), or a calc() it cannot evaluate, is INVALID and is
// dropped here, at parse time, as css-syntax requires. Kept, it won the cascade
// over the earlier valid declaration it was written to follow and then set
// nothing: `.ribbon{width:100%;width:100vw}` left the fixed header with no
// width at all, so it shrank to its content on novinky.cz and
// seznamzpravy.cz (T-CSS-VIEWPORT-UNITS-1). Writing a fallback before a
// newer value is exactly what such stylesheets do on purpose.
//
// Says so once per value text, for the reason AGENTS.md gives: an unsupported
// VALUE looks handled unless something says otherwise.
bool Parser::drops_unusable_value(std::string_view property_name, const std::vector<Value>& values, size_t value_start,
                                  size_t value_end) {
    const bool unusable = std::any_of(values.begin(), values.end(), [](const Value& value) {
        return (value.type == Value::Type::Length && value.length.unit == Unit::Unknown) ||
               (value.type == Value::Type::Identifier && value.ident == kUnsupportedCalc);
    });
    if (!unusable) {
        return false;
    }
    const std::string text = std::string(property_name) + ": " + source_between(value_start, value_end);
    if (m_unsupported_values.should_log(text)) {
        HB_LOG_WARN("[parser] Unsupported CSS value, declaration dropped: " << text);
    }
    return true;
}

// A `-webkit-box-*` property the Compatibility Standard maps onto a flex
// property (`-webkit-box-orient` onto `flex-direction`) writes its value in
// the 2009 keywords. The property name already resolved to the flex property;
// this turns the keyword into that property's own (`vertical` to `column`), so
// the cascade and the appliers only ever see the standard pair. A keyword the
// legacy property does not have makes the declaration invalid: dropped, named
// once, and the declaration before it stands.
bool Parser::drops_unknown_legacy_keyword(std::string_view property_name, std::vector<Value>& values,
                                          size_t value_start, size_t value_end) {
    if (!PropertyRegistry::has_legacy_keywords(property_name)) {
        return false;
    }
    if (values.size() == 1 && values.front().type == Value::Type::Identifier) {
        if (const auto standard = PropertyRegistry::legacy_keyword(property_name, values.front().ident)) {
            values.front().ident = std::string(*standard);
            return false;
        }
    }
    const std::string text = std::string(property_name) + ": " + source_between(value_start, value_end);
    if (m_unsupported_values.should_log(text)) {
        HB_LOG_WARN("[parser] Unsupported CSS value, declaration dropped: " << text);
    }
    return true;
}

// A colour property (`color`, `background-color`, `border-*-color`,
// `outline-color`) whose value is not a colour this engine can read: a name
// outside the table (`color: grayy`), a system colour (`canvastext`) or a colour
// function other than rgb()/rgba() (`hsl(...)`, `rgb(0 0 0 / 50%)`). The value
// reaches here as an identifier and applying it set nothing, silently, which
// is how `.f_hJ{color:gray}` went unnoticed while the table had five names
// (T-CSS-NAMED-COLORS-1). Kept, it also replaced the valid declaration written
// before it as a fallback (`color:#c00;color:hsl(...)` computed to the
// inherited colour, not to #c00). Such a declaration is invalid, so it is
// dropped at parse time, as css-syntax asks, and named once.
//
// Kept: the CSS-wide keywords, and `currentcolor`. On `color` itself
// `currentcolor` IS `inherit` (CSS Color 4 §6.4) and is rewritten to it. On the
// other properties it is valid but this engine cannot resolve it yet, so the
// declaration is kept (it sets nothing, as before) and says so once
// (T-CSS-CURRENTCOLOR-1).
//
// ORDER: this treats every identifier on a colour longhand as "not a colour",
// which is only true because `consume_declaration` calls it after the values
// are built: by then a named colour and `var(...)` are value types of their
// own and no longer identifiers. Called on the raw identifiers it would drop
// every `color: gray` and every `color: var(--x)`.
bool Parser::drops_unknown_color(Property property, std::string_view property_name, std::vector<Value>& values,
                                 size_t value_start, size_t value_end) {
    if (PropertyRegistry::parser_hook(property) != PropertyRegistry::ParserHook::parse_color ||
        values.front().type != Value::Type::Identifier) {
        return false;
    }
    const std::string_view ident = values.front().ident;
    const bool single = values.size() == 1;
    if (single) {
        for (const std::string_view keyword : {"inherit", "initial", "unset", "revert", "revert-layer"}) {
            if (Core::Utils::equals_ignore_case(ident, keyword)) {
                return false;
            }
        }
    }
    const std::string text = std::string(property_name) + ": " + source_between(value_start, value_end);
    if (single && Core::Utils::equals_ignore_case(ident, "currentcolor")) {
        if (property == Property::Color) {
            values.front() = Value::identifier("inherit");
        } else if (m_unsupported_values.should_log(text)) {
            HB_LOG_WARN("[parser] Unsupported CSS colour value, declaration sets nothing: " << text);
        }
        return false;
    }
    if (m_unsupported_values.should_log(text)) {
        HB_LOG_WARN("[parser] Unsupported CSS colour value, declaration dropped: " << text);
    }
    return true;
}

bool Parser::consume_declaration(std::vector<Declaration>& decls) {
    std::string_view property_name;
    if (peek().type == TokenType::Identifier) {
        property_name = peek().lexeme;
    }
    Property property = parse_property();
    const bool is_custom_property = !property_name.empty() && property_name.starts_with("--");
    if (is_custom_property) {
        property = Property::Custom;
    }
    skip_whitespace_tokens();
    if (!match(TokenType::Colon)) {
        // Not a declaration. If a `{` turns up first it is a nested rule
        // (`.b { ... }`), which ends with its block, not at a `;`.
        while (!eof() && peek().type != TokenType::Semicolon && peek().type != TokenType::RBrace &&
               peek().type != TokenType::LBrace) {
            advance();
        }
        skip_braced_block();
        match(TokenType::Semicolon);
        return false;
    }
    skip_whitespace_tokens();

    if (property == Property::Custom) {
        return consume_custom_property_declaration(property_name, decls);
    }
    if (value_references_var()) {
        return consume_pending_substitution_declaration(property, property_name, decls);
    }

    const PropertyRegistry::ParserHook parser_hook = PropertyRegistry::parser_hook(property);
    if (consume_raw_value_declaration(parser_hook, property, decls)) {
        return true;
    }

    bool important = false;
    const size_t value_start = m_pos;
    std::vector<Value> values = parse_value_list(&important);
    const size_t value_end = m_pos;
    if (peek().type == TokenType::LBrace) {
        // A nested rule whose selector reads like a declaration
        // (`div:first-child { margin: 0 }`). Its block is skipped whole and
        // nothing is emitted; reading on would apply ITS declarations to the
        // parent rule.
        skip_braced_block();
        return false;
    }
    match(TokenType::Semicolon);  // consume if present
    if (values.empty()) {
        return false;
    }

    if (property == Property::Unknown && !property_name.empty()) {
        report_unknown_property(property_name);
        return true;
    }
    if (drops_unusable_value(property_name, values, value_start, value_end)) {
        return true;
    }
    if (drops_unknown_color(property, property_name, values, value_start, value_end)) {
        return true;
    }
    if (drops_unknown_legacy_keyword(property_name, values, value_start, value_end)) {
        return true;
    }

    const ValueSink out{decls, important};
    if (ValueExpander expand = expander_for(parser_hook); expand && expand(property, values, out)) {
        return true;
    }
    out.emit(property, values.empty() ? Value::identifier("") : values.front());
    return true;
}

// `content` keeps its value as SOURCE TEXT, strings re-quoted, because `Value`
// carries a string as a bare identifier and `content: ""` must not read as
// `content: none` or as an identifier nobody wrote. The apply hook turns the
// text into the computed value (`parse_content_value`); this only decides
// what to warn about. Strings, `none`, `normal` and a `var()` are handled.
// Everything else is `attr()`, a counter, an image or quotes, none of which
// this engine renders, so it says so once per value, naming it: the
// declaration is kept (it must still win the cascade over an earlier
// `content: ""`), but the pseudo-element it styles generates no box.
bool Parser::consume_content_declaration(Property property, std::vector<Declaration>& decls) {
    bool important = false;
    skip_whitespace_tokens();
    const size_t start = m_pos;
    size_t end = m_pos;
    while (!eof() && peek().type != TokenType::Semicolon && peek().type != TokenType::RBrace &&
           peek().type != TokenType::LBrace) {
        if (peek().type == TokenType::Bang) {
            important |= consume_important_flag();
            continue;
        }
        if (peek().type == TokenType::LParen) {
            skip_parenthesized_group();
            end = m_pos;
            continue;
        }
        const bool whitespace = peek().type == TokenType::Whitespace;
        advance();
        if (!whitespace) {
            end = m_pos;
        }
    }
    if (peek().type == TokenType::LBrace) {
        skip_braced_block();
        return false;
    }
    match(TokenType::Semicolon);
    std::string text = source_between(start, end);
    if (text.empty()) {
        return true;
    }
    if (parse_content_value(text).kind == ComputedStyle::Content::Unsupported && !text.starts_with("var(") &&
        m_unsupported_values.should_log(text)) {
        HB_LOG_WARN("[parser] Unsupported CSS value, its ::before/::after generates no box: content: " << text);
    }
    ValueSink{decls, important}.emit(property, Value::identifier(std::move(text)));
    return true;
}

// The font size `em` and `rem` resolve against inside a media query: the
// initial value of `font-size` (`medium`), which is 16px here as in every
// browser's default settings.
constexpr float kMediaQueryInitialFontSizePx = 16.0f;

// Parses a @media prelude (tokens up to '{') into a width/height condition, in
// px. Returns nullopt for anything we cannot evaluate (print, not, comma lists,
// units other than px/em/rem, unknown features) so the caller skips the block
// conservatively.
std::optional<MediaCondition> Parser::parse_media_prelude() {
    MediaCondition condition;
    while (!eof() && peek().type != TokenType::LBrace && peek().type != TokenType::Semicolon) {
        if (peek().type == TokenType::Whitespace) {
            advance();
            continue;
        }
        // `@media (min-width: 768px)` — the parens group a media feature and
        // carry no meaning of their own here. They arrive as real tokens since
        // T-CSS-PAREN-TOKENS-1; before that the tokenizer dropped them, so this
        // loop never saw one. Skipping them is not cosmetic: every unhandled
        // token below returns nullopt, which SKIPS THE WHOLE BLOCK — so without
        // this, every responsive stylesheet on the web would silently lose all
        // of its media rules.
        if (peek().type == TokenType::LParen || peek().type == TokenType::RParen) {
            advance();
            continue;
        }
        if (peek().type == TokenType::Identifier) {
            std::string_view word = peek().lexeme;
            if (word == "only" || word == "screen" || word == "all" || word == "and") {
                advance();
                continue;
            }
            const bool is_min_width = word == "min-width";
            const bool is_max_width = word == "max-width";
            const bool is_min_height = word == "min-height";
            const bool is_max_height = word == "max-height";
            if (is_min_width || is_max_width || is_min_height || is_max_height) {
                advance();
                skip_whitespace_tokens();
                if (!match(TokenType::Colon)) {
                    return std::nullopt;
                }
                skip_whitespace_tokens();
                if (peek().type != TokenType::Number) {
                    return std::nullopt;
                }
                float value = 0.0f;
                {
                    std::string number_text(advance().lexeme);
                    value = std::strtof(number_text.c_str(), nullptr);
                }
                if (peek().type == TokenType::Identifier) {
                    // In a media query `em` and `rem` are the INITIAL font size
                    // (Media Queries 4, on relative units), never the
                    // page's: the query is evaluated before any element exists
                    // to have one, and an `html { font-size }` rule must not
                    // move a breakpoint. Skipping them lost every responsive
                    // rule on seznam.cz, whose 648 `@media` blocks are all rem.
                    const std::string unit = Core::Utils::to_lower(std::string(peek().lexeme));
                    if (unit == ValueNames::Em || unit == ValueNames::Rem) {
                        value *= kMediaQueryInitialFontSizePx;
                    } else if (unit != ValueNames::Px) {
                        return std::nullopt;  // vw, ch, ex, ... are not evaluated.
                    }
                    advance();
                }
                if (is_min_width) condition.min_width = value;
                if (is_max_width) condition.max_width = value;
                if (is_min_height) condition.min_height = value;
                if (is_max_height) condition.max_height = value;
                continue;
            }
            return std::nullopt;  // not/print/orientation/prefers-*/...
        }
        return std::nullopt;  // comma lists and anything else
    }
    return condition;
}

// Drops the rule the cursor is in: the rest of its prelude, then its `{}` block
// whole or its terminating `;`. Used for at-rules this parser skips and for
// qualified rules whose selector it could not read to the end.
//
// It stops SHORT of a `}`, because a `}` met in a prelude closes the ENCLOSING
// block (`@media ... { a[x] }`), and eating it would pull every rule after
// that block inside it.
void Parser::skip_rule_remainder() {
    while (!eof() && peek().type != TokenType::LBrace && peek().type != TokenType::Semicolon &&
           peek().type != TokenType::RBrace) {
        advance();
    }
    if (match(TokenType::Semicolon)) {
        return;  // Statement form (@import/@charset).
    }
    // The whole block with balanced braces, so nested rules never leak out as
    // unconditional top-level rules.
    skip_braced_block();
}

// Consumes a balanced `{...}` block, assuming the cursor is on its `{`.
void Parser::skip_braced_block() {
    if (peek().type != TokenType::LBrace) {
        return;
    }
    int depth = 0;
    do {
        if (peek().type == TokenType::LBrace) ++depth;
        if (peek().type == TokenType::RBrace) --depth;
        advance();
    } while (!eof() && depth > 0);
}

void Parser::handle_at_rule(Stylesheet& sheet, const std::optional<MediaCondition>& enclosing_media) {
    advance();  // consume '@'
    std::string_view name;
    if (peek().type == TokenType::Identifier) {
        name = peek().lexeme;
    }

    // `@media { @media { ... } }`: each level parses its rules through
    // `parse_one_rule`, which comes back here. Past the limit the block is
    // skipped whole, as an at-rule this engine cannot evaluate would be.
    NestingGuard nesting(m_nesting_depth);
    if (nesting.too_deep()) {
        static Core::Utils::WarnOnce too_deep;
        if (too_deep.should_log("@")) {
            HB_LOG_WARN("[parser] At-rules nested deeper than " << kMaxNestingDepth << " levels, inner rules dropped: @"
                                                                << name);
        }
        skip_rule_remainder();
        return;
    }

    if (name == "media") {
        advance();  // consume "media"
        const size_t prelude_start = m_pos;
        auto condition = parse_media_prelude();
        if (condition && match(TokenType::LBrace)) {
            // Intersect with any enclosing @media condition (nested blocks).
            if (enclosing_media) {
                auto tighten_min = [](std::optional<float>& into, const std::optional<float>& from) {
                    if (from && (!into || *from > *into)) into = *from;
                };
                auto tighten_max = [](std::optional<float>& into, const std::optional<float>& from) {
                    if (from && (!into || *from < *into)) into = *from;
                };
                tighten_min(condition->min_width, enclosing_media->min_width);
                tighten_max(condition->max_width, enclosing_media->max_width);
                tighten_min(condition->min_height, enclosing_media->min_height);
                tighten_max(condition->max_height, enclosing_media->max_height);
            }
            while (!eof() && peek().type != TokenType::RBrace) {
                if (!parse_one_rule(sheet, condition)) {
                    break;
                }
            }
            match(TokenType::RBrace);
            return;
        }
        // Unevaluable prelude: rewind to it and skip the block conservatively.
        m_pos = prelude_start;
        skip_rule_remainder();
        return;
    }

    if (name == "font-face") {
        advance();  // consume "font-face"
        skip_whitespace_tokens();
        if (match(TokenType::LBrace)) {
            parse_font_face(sheet);
        } else {
            skip_rule_remainder();
        }
        return;
    }

    // Deduped process-wide; kept separate from m_unknown_properties so at-rule
    // names do not pollute the stylesheet's unknown-property diagnostics.
    static Core::Utils::WarnOnce skipped_at_rules;
    if (skipped_at_rules.should_log(name.empty() ? "@" : name)) {
        HB_LOG_WARN("[parser] Skipping unsupported at-rule: @" << name);
    }
    skip_rule_remainder();
}

namespace {
// Lowercased format hint inferred from a font url's file extension. Mirrors the
// `format(...)` keywords so both paths feed the same loadability check.
std::string infer_font_format(std::string_view url) {
    // Trim query/fragment before looking at the extension.
    size_t cut = url.find_first_of("?#");
    if (cut != std::string_view::npos) {
        url = url.substr(0, cut);
    }
    size_t dot = url.rfind('.');
    if (dot == std::string_view::npos) {
        return {};
    }
    std::string ext = Core::Utils::to_lower(std::string(url.substr(dot + 1)));
    if (ext == "ttf" || ext == "ttc") return "truetype";
    if (ext == "otf") return "opentype";
    if (ext == "woff") return "woff";
    if (ext == "woff2") return "woff2";
    return ext;
}
}  // namespace

// Parses the body of an `@font-face { ... }` block (the opening brace is already
// consumed) and appends a FontFaceRule to the sheet. Only `font-family` and
// `src` are captured; other descriptors are skipped. `src` collects each url()
// with its format hint (explicit `format(...)` preferred, else inferred from the
// extension) so a later loadability check can pick a raw TTF/OTF over WOFF2.
void Parser::parse_font_face(Stylesheet& sheet) {
    FontFaceRule rule;
    while (!eof() && peek().type != TokenType::RBrace) {
        skip_whitespace_tokens();
        if (eof() || peek().type == TokenType::RBrace) {
            break;
        }
        if (peek().type != TokenType::Identifier) {
            advance();
            continue;
        }
        std::string descriptor = Core::Utils::to_lower(std::string(advance().lexeme));
        skip_whitespace_tokens();
        if (!match(TokenType::Colon)) {
            while (!eof() && peek().type != TokenType::Semicolon && peek().type != TokenType::RBrace) {
                advance();
            }
            match(TokenType::Semicolon);
            continue;
        }
        if (descriptor == "font-family") {
            // The same reader as the `font-family` property, so the name this
            // rule registers is spelled exactly as the lookups that must find
            // it, quoted or not.
            rule.family = parse_font_family_list();
        } else if (descriptor == "src") {
            while (!eof() && peek().type != TokenType::Semicolon && peek().type != TokenType::RBrace) {
                if (peek().type == TokenType::Url) {
                    FontFaceSource source;
                    source.url = std::string(advance().lexeme);
                    source.format = infer_font_format(source.url);
                    rule.sources.push_back(std::move(source));
                } else if (peek().type == TokenType::Identifier &&
                           Core::Utils::to_lower(std::string(peek().lexeme)) == "format") {
                    advance();  // consume "format"
                    skip_whitespace_tokens();
                    // `format("woff2")`, or the legacy unquoted `format(woff2)`.
                    // The parens are real tokens since T-CSS-PAREN-TOKENS-1 and
                    // must be stepped over — the hint is attributed to the last
                    // url seen.
                    match(TokenType::LParen);
                    skip_whitespace_tokens();
                    if ((peek().type == TokenType::String || peek().type == TokenType::Identifier) &&
                        !rule.sources.empty()) {
                        rule.sources.back().format = Core::Utils::to_lower(std::string(advance().lexeme));
                    }
                    skip_whitespace_tokens();
                    match(TokenType::RParen);
                } else {
                    advance();
                }
            }
        } else {
            while (!eof() && peek().type != TokenType::Semicolon && peek().type != TokenType::RBrace) {
                advance();
            }
        }
        match(TokenType::Semicolon);
    }
    match(TokenType::RBrace);
    if (!rule.family.empty() && !rule.sources.empty()) {
        sheet.font_faces.push_back(std::move(rule));
    }
}

bool Parser::parse_one_rule(Stylesheet& sheet, const std::optional<MediaCondition>& media) {
    skip_whitespace_tokens();
    if (eof() || peek().type == TokenType::RBrace) {
        return false;
    }
    if (peek().type == TokenType::At) {
        handle_at_rule(sheet, media);
        return true;
    }
    auto selectors = parse_selectors();
    if (!match(TokenType::LBrace)) {
        // The selector list stopped short of the `{`, so part of the prelude
        // was not understood, and the RULE is invalid (css-syntax-3: a
        // qualified rule's prelude is everything up to its block). Recovery
        // used to step over ONE token and parse the remainder as a fresh rule,
        // which is how a fragment of a selector got applied on its own:
        // `.a:foo(x) .b`'s tail, or anything after a token the selector parser
        // does not know, became a standalone `.b` rule styling every `.b`.
        //
        // One deliberate leniency over the spec: a `;` also ends the skip, so
        // a stray declaration at top level (`div color: red; p { }`) costs
        // only itself rather than the rule after it.
        skip_rule_remainder();
        return true;
    }
    auto declarations = parse_declarations();
    match(TokenType::RBrace);
    if (!selectors.empty()) {
        sheet.rules.push_back({std::move(selectors), std::move(declarations), media});
    }
    return true;
}

Stylesheet Parser::parse() {
    Stylesheet sheet;
    while (!eof()) {
        if (!parse_one_rule(sheet, std::nullopt)) {
            // Stray closing brace at top level; consume and continue.
            if (peek().type == TokenType::RBrace) {
                advance();
                continue;
            }
            break;
        }
    }
    sheet.unknown_properties = m_unknown_properties.seen();
    return sheet;
}

}  // namespace Hummingbird::Css
