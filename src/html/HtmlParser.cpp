#include "html/HtmlParser.h"

#include <stddef.h>

#include <memory>
#include <ostream>
#include <utility>
#include <variant>

#include "core/dom/DomDepthLimit.h"
#include "core/dom/DomFactory.h"
#include "core/dom/Element.h"
#include "core/dom/Text.h"
#include "core/utils/Log.h"
#include "core/utils/StringUtils.h"
#include "html/HtmlAttributeNames.h"
#include "html/HtmlEntityDecoder.h"
#include "html/HtmlStringUtils.h"
#include "html/HtmlTagMetadata.h"
#include "html/HtmlTagNames.h"
#include "html/HtmlToken.h"

namespace Hummingbird::Html {

Parser::Parser(Core::ArenaAllocator& arena, std::string_view html, Mode mode)
    : m_tokenizer(html), m_arena(arena), m_mode(mode) {}

Parser::Result Parser::parse() {
    m_style_blocks.clear();
    m_stylesheet_links.clear();
    m_image_links.clear();
    m_unsupported_tags.clear();
    m_semantic_tags.clear();
    m_failed = false;
    m_warned_depth_limit = false;
    auto root = DOM::DomFactory::create_element(m_arena, Hummingbird::Html::TagNames::Root);
    if (!root) {
        m_failed = true;
        return {};
    }
    ParseState state;
    state.open_elements.push_back(root.get());
    if (m_mode == Mode::Document) {
        build_skeleton(root.get(), state);
        if (m_failed) {
            return {};
        }
    }

    while (true) {
        if (m_failed) break;
        Token token = m_tokenizer.next_token();

        if (token.type == TokenType::EndOfFile || token.type == TokenType::Error) {
            break;
        }

        if (!state.ignored_elements.empty()) {
            if (token.type == TokenType::StartTag) {
                const auto& tag = std::get<StartTagToken>(token.data);
                std::string name = Core::Utils::to_lower(tag.name);
                if (!TagMetadata::is_void_tag(name) && !tag.self_closing) {
                    state.ignored_elements.push_back(std::move(name));
                }
            } else if (token.type == TokenType::EndTag) {
                const std::string name = Core::Utils::to_lower(std::get<EndTagToken>(token.data).name);
                bool closed_ignored = false;
                for (size_t i = state.ignored_elements.size(); i-- > 0;) {
                    if (state.ignored_elements[i] == name) {
                        state.ignored_elements.resize(i);
                        closed_ignored = true;
                        break;
                    }
                }
                if (!closed_ignored) {
                    // Malformed markup may close an accepted ancestor before
                    // closing the omitted start tag. Resume at that ancestor
                    // instead of discarding every later sibling to EOF.
                    for (DOM::Node* open : state.open_elements) {
                        auto* element = dynamic_cast<DOM::Element*>(open);
                        if (element && element->get_tag_name() == name) {
                            state.ignored_elements.clear();
                            handle_end_tag(std::get<EndTagToken>(token.data), state);
                            break;
                        }
                    }
                }
            }
            continue;
        }

        switch (token.type) {
            case TokenType::StartTag: {
                auto& tag_data = std::get<StartTagToken>(token.data);
                handle_start_tag(tag_data, state);
                break;
            }
            case TokenType::EndTag: {
                auto& end_data = std::get<EndTagToken>(token.data);
                handle_end_tag(end_data, state);
                break;
            }
            case TokenType::CharacterData: {
                auto& char_data = std::get<CharacterDataToken>(token.data);
                handle_character_data(char_data, state);
                break;
            }
            default:
                break;
        }
    }

    if (m_failed) {
        return {};
    }

    Result result;
    result.dom = Core::ArenaPtr<DOM::Node>(root.release());
    result.style_blocks = std::move(m_style_blocks);
    result.stylesheet_links = std::move(m_stylesheet_links);
    result.image_links = std::move(m_image_links);
    result.unsupported_tags = m_unsupported_tags.seen();
    return result;
}

void Parser::handle_start_tag(const StartTagToken& tag_data, ParseState& state) {
    std::string lowered_name = Core::Utils::to_lower(tag_data.name);
    // <html>/<head>/<body> merge into the skeleton instead of being appended.
    if (handle_skeleton_start_tag(tag_data, lowered_name, state)) {
        return;
    }
    // A frameset document has NO body — the spec's "in frameset" mode replaces
    // it. Leaving the synthesized body in place would make `document.body`
    // return an empty body instead of the frameset, which reads as "this
    // document has nothing in it" rather than "this is a different kind of
    // document". Only valid while the body is still empty, which is exactly
    // when a frameset is legal.
    if (lowered_name == "frameset" && state.body_element && state.body_element->get_children().empty() &&
        state.html_element) {
        state.html_element->remove_child_node(state.body_element);
        state.body_element = nullptr;
        state.in_head_phase = false;
        state.open_elements.resize(2);  // {root, html}
    }
    // Head-only content written before anything body-ish goes to head; anything
    // else ends the head phase. This stands in for the spec's
    // before-head/in-head/after-head insertion modes. Note the limit, since it
    // IS a deviation: a <meta> written half-way down the body stays in the body,
    // where the spec would also keep it, but a <title> there stays in the body
    // too, where the spec would move it to head. Nothing reads title out of the
    // tree (the parser collects it separately), so the divergence is inert —
    // recorded rather than silently accepted.
    //
    // The insertion point is the body OR the head here: once a head-only tag
    // has moved it into the head, the next ordinary start tag must move it back
    // (the spec's "in head" -> "anything else": pop the head, insert the body,
    // reprocess). Checking only the body case left every later element of a
    // page that never writes <body> inside the display:none head, so the page
    // painted nothing (T-HTML-IMPLIED-BODY-1).
    const bool at_skeleton =
        state.open_elements.back() == state.body_element || state.open_elements.back() == state.head_element;
    if (state.in_head_phase && at_skeleton) {
        if (TagMetadata::is_head_only_tag(lowered_name)) {
            state.open_elements.back() = state.head_element;
        } else {
            state.in_head_phase = false;
            state.open_elements.back() = state.body_element;
        }
    }
    maybe_close_list_item(state, lowered_name);
    maybe_close_option(state, lowered_name);
    maybe_close_paragraph(state, lowered_name);

    // HTML parsers treat SVG content as "foreign content". We currently do not build a full SVG DOM/render tree
    // (we decode/paint <svg> as a replaced element), so avoid emitting "unsupported HTML tag" warnings for SVG
    // element names like <rect>/<circle> within an <svg> subtree.
    const bool in_svg_subtree = [&]() -> bool {
        for (auto* node : state.open_elements) {
            auto* element = dynamic_cast<DOM::Element*>(node);
            if (element && element->get_tag_name() == Hummingbird::Html::TagNames::Svg) {
                return true;
            }
        }
        return false;
    }();

    DOM::Node* parent = select_parent(state, lowered_name);
    if (!DOM::can_append_leaf_at_depth(parent)) {
        warn_depth_limit();
        if (!TagMetadata::is_void_tag(lowered_name) && !tag_data.self_closing) {
            state.ignored_elements.push_back(lowered_name);
        }
        return;
    }

    auto new_element = DOM::DomFactory::create_element(m_arena, lowered_name);
    if (!new_element) {
        m_failed = true;
        return;
    }
    apply_attributes(*new_element, tag_data);

    parent->append_child(std::move(new_element));

    DOM::Node* appended = parent->get_children().back().get();
    if (!in_svg_subtree) {
        track_unsupported_tag(lowered_name);
    }
    track_semantic_tag(lowered_name);
    // Resource links are read back off the ELEMENT, not out of the raw token
    // (T-HTML-ATTR-ENTITY-DECODE-1). `apply_attributes` decoded the character
    // references on the way in, and these lists are what the loader actually
    // fetches — reading the token instead left the DOM correct while every
    // fetched URL kept its `&amp;`, so a link navigated fine and the identical
    // URL as an <img> src 404'd. One decoded source of truth, no second decode.
    const auto* appended_element = dynamic_cast<const DOM::Element*>(appended);
    const auto attribute_of = [appended_element](std::string_view name) -> std::string_view {
        if (!appended_element) return {};
        const auto* value = appended_element->find_attribute(name);
        return value ? std::string_view{*value} : std::string_view{};
    };
    if (lowered_name == Hummingbird::Html::TagNames::Link) {
        auto rel = Core::Utils::to_lower(attribute_of(Hummingbird::Html::AttributeNames::Rel));
        auto href = attribute_of(Hummingbird::Html::AttributeNames::Href);
        if (rel == "stylesheet" && !href.empty()) {
            m_stylesheet_links.emplace_back(href);
        }
    }
    if (lowered_name == Hummingbird::Html::TagNames::Img) {
        auto src = attribute_of(Hummingbird::Html::AttributeNames::Src);
        if (!src.empty()) {
            m_image_links.emplace_back(src);
        }
    }

    bool should_push = !TagMetadata::is_void_tag(lowered_name) && !tag_data.self_closing;
    if (should_push) {
        state.open_elements.push_back(appended);
    }
    if (lowered_name == Hummingbird::Html::TagNames::Style && should_push) {
        m_style_blocks.emplace_back();
        state.in_style = true;
    }
    if (lowered_name == Hummingbird::Html::TagNames::Textarea && should_push) {
        state.textarea_has_value = false;
    }
}

void Parser::handle_end_tag(const EndTagToken& end_data, ParseState& state) {
    std::string lowered_end = Core::Utils::to_lower(end_data.name);
    if (lowered_end == Hummingbird::Html::TagNames::Style) {
        state.in_style = false;
    }
    // The skeleton elements are never popped — they must outlive any `</body>`
    // the document happens to contain, and a stray one must not unwind the
    // stack past them. `</head>` moves the insertion point to the body, which
    // is what the following content wants.
    if (m_mode == Mode::Document && lowered_end == Hummingbird::Html::TagNames::Head) {
        state.in_head_phase = false;
        if (state.open_elements.back() == state.head_element) {
            state.open_elements.back() = state.body_element;
        }
        return;
    }
    if (m_mode == Mode::Document &&
        (lowered_end == Hummingbird::Html::TagNames::Body || lowered_end == Hummingbird::Html::TagNames::Html)) {
        return;
    }
    pop_to_matching_ancestor(state, lowered_end);
}

void Parser::handle_character_data(const CharacterDataToken& char_data, ParseState& state) {
    if (char_data.data.empty()) return;
    if (state.in_style && !m_style_blocks.empty()) {
        if (!DOM::can_append_leaf_at_depth(state.open_elements.back())) {
            warn_depth_limit();
            return;
        }
        m_style_blocks.back().append(char_data.data);
        return;
    }
    // Text ends the head phase — but only real text. Inter-tag whitespace is
    // everywhere in formatted markup, and treating it as content would put the
    // insertion point in the body before `<title>` had a chance to reach head.
    if (state.in_head_phase && !Core::Utils::trim_ascii_whitespace(char_data.data).empty() &&
        state.open_elements.back() == state.head_element) {
        state.in_head_phase = false;
        state.open_elements.back() = state.body_element;
    }
    DOM::Node* parent = state.open_elements.back();
    auto* parent_element = dynamic_cast<DOM::Element*>(parent);
    const std::string_view parent_tag = parent_element ? std::string_view{parent_element->get_tag_name()} : "";

    // Raw text (script) is literal: expanding `&amp;` here would rewrite the
    // source the JS engine later executes.
    if (TagMetadata::is_raw_text_tag(parent_tag)) {
        append_text_node(parent, char_data.data);
        return;
    }

    auto decoded = Utils::decode_named_entities(char_data.data);

    // A textarea's content IS its default value, not child text. Folding it into
    // the `value` attribute at parse time gives the control exactly one owner —
    // the same attribute <input> already uses — so focus, editing, painting, and
    // form submission all reuse the existing single-value path unchanged, and no
    // stray text node renders underneath the control.
    if (parent_element && parent_tag == Hummingbird::Html::TagNames::Textarea) {
        // Per the HTML spec a single newline directly after the start tag is a
        // serialization artifact and is dropped.
        std::string_view value{decoded};
        if (!state.textarea_has_value) {
            if (value.starts_with("\r\n")) {
                value.remove_prefix(2);
            } else if (value.starts_with("\n")) {
                value.remove_prefix(1);
            }
        }
        std::string combined;
        if (const auto* existing = parent_element->find_attribute(Hummingbird::Html::AttributeNames::Value)) {
            combined = *existing;
        }
        combined.append(value);
        parent_element->set_attribute(Hummingbird::Html::AttributeNames::Value, combined);
        state.textarea_has_value = true;
        return;
    }

    append_text_node(parent, decoded);
}

// The HTML spec's tree construction guarantees every document has an `html`
// element containing a `head` and a `body`, whether or not the author wrote the
// tags — `<p>hi</p>` yields `html > head + body > p` in every real browser.
// This parser used to append whatever tags appeared under its synthetic `root`
// wrapper and nothing else, so such a document had NO html/head/body at all
// (T-HTML-TREE-SKELETON-1). Two things broke because of it: `document.body` was
// null, and a `body { }` rule — author or UA — matched nothing.
//
// Building them eagerly means the question is never "is there a body" but only
// "where does this tag belong", which is the whole simplification.
void Parser::build_skeleton(DOM::Node* root, ParseState& state) {
    auto html = DOM::DomFactory::create_element(m_arena, Hummingbird::Html::TagNames::Html);
    auto head = DOM::DomFactory::create_element(m_arena, Hummingbird::Html::TagNames::Head);
    auto body = DOM::DomFactory::create_element(m_arena, Hummingbird::Html::TagNames::Body);
    if (!html || !head || !body) {
        m_failed = true;
        return;
    }
    root->append_child(std::move(html));
    state.html_element = dynamic_cast<DOM::Element*>(root->get_children().back().get());
    if (!state.html_element) {
        m_failed = true;
        return;
    }
    state.html_element->append_child(std::move(head));
    state.head_element = dynamic_cast<DOM::Element*>(state.html_element->get_children().back().get());
    state.html_element->append_child(std::move(body));
    state.body_element = dynamic_cast<DOM::Element*>(state.html_element->get_children().back().get());
    if (!state.head_element || !state.body_element) {
        m_failed = true;
        return;
    }
    // The default insertion point is the body: that is where all ordinary
    // content goes, and head content is redirected to head by the phase check
    // in handle_start_tag rather than the other way round.
    state.open_elements.push_back(state.html_element);
    state.open_elements.push_back(state.body_element);
}

// An explicit <html>/<head>/<body> must not create a SECOND element — the
// skeleton already has one. Per the spec such a tag merges its attributes into
// the existing element (that is how `<body class="x">` reaches the body a UA
// stylesheet already matched) and moves the insertion point.
bool Parser::handle_skeleton_start_tag(const StartTagToken& tag_data, std::string_view lowered_name,
                                       ParseState& state) {
    DOM::Element* target = nullptr;
    if (lowered_name == Hummingbird::Html::TagNames::Html) {
        target = state.html_element;
    } else if (lowered_name == Hummingbird::Html::TagNames::Head) {
        target = state.head_element;
    } else if (lowered_name == Hummingbird::Html::TagNames::Body) {
        target = state.body_element;
    } else {
        return false;
    }
    if (!target) {
        return false;
    }
    apply_attributes(*target, tag_data);
    if (lowered_name == Hummingbird::Html::TagNames::Head) {
        state.in_head_phase = true;
        if (state.open_elements.back() == state.body_element) {
            state.open_elements.back() = state.head_element;
        }
    } else if (lowered_name == Hummingbird::Html::TagNames::Body) {
        state.in_head_phase = false;
        if (state.open_elements.back() == state.head_element) {
            state.open_elements.back() = state.body_element;
        }
    }
    return true;
}

DOM::Node* Parser::select_parent(const ParseState& state, std::string_view tag_name) const {
    DOM::Node* parent = state.open_elements.back();
    if (auto parent_el = dynamic_cast<DOM::Element*>(parent)) {
        if (parent_el->get_tag_name() == Hummingbird::Html::TagNames::Head &&
            tag_name == Hummingbird::Html::TagNames::Body && state.open_elements.size() >= 2) {
            return state.open_elements[state.open_elements.size() - 2];
        }
    }
    return parent;
}

void Parser::apply_attributes(DOM::Element& element, const StartTagToken& tag_data) {
    for (const auto& attr : tag_data.attributes) {
        // Character references are decoded in attribute values, not only in text
        // (T-HTML-ATTR-ENTITY-DECODE-1). HTML *requires* a literal `&` to be
        // written `&amp;` inside an attribute, so skipping this made every URL
        // with an ampersand wrong: `href="/wiki/Sam_&amp;_Max"` requested the
        // entity verbatim and 404'd on a real article.
        //
        // The context argument is load-bearing and used to be free. While the
        // table held only semicolon-terminated names, the ambiguous-ampersand
        // rule was satisfied by ACCIDENT: `?a=1&copy=2` kept its literal `&copy`
        // because there was no `;` to terminate it. Story 10.0.2 added the 106
        // legacy semicolon-less names, so `&copy` now matches on its own and
        // that protection has to be asked for on purpose — otherwise every
        // legacy query string in the document is silently rewritten.
        element.set_attribute(attr.name,
                              Utils::decode_named_entities(attr.value, Utils::EntityContext::AttributeValue));
    }
}

void Parser::append_text_node(DOM::Node* parent, std::string_view text) {
    auto& children = parent->get_children();
    if (!children.empty()) {
        if (auto* last_text = dynamic_cast<DOM::Text*>(children.back().get())) {
            last_text->append(text);
            return;
        }
    }
    if (!DOM::can_append_leaf_at_depth(parent)) {
        warn_depth_limit();
        return;
    }
    auto new_text = DOM::DomFactory::create_text(m_arena, text);
    if (!new_text) {
        m_failed = true;
        return;
    }
    parent->append_child(std::move(new_text));
}

void Parser::warn_depth_limit() {
    if (m_warned_depth_limit) return;
    m_warned_depth_limit = true;
    HB_LOG_WARN("[parser] DOM depth limit of " << DOM::kMaxDomDepth << " reached; omitting deeper content");
}

void Parser::track_unsupported_tag(std::string_view tag_name) {
    if (TagMetadata::is_supported_tag(tag_name)) return;
    if (m_unsupported_tags.should_log(tag_name)) {
        HB_LOG_WARN("[parser] Unsupported HTML Tag encountered: <" << tag_name << ">");
    }
}

void Parser::track_semantic_tag(std::string_view tag_name) {
    if (!TagMetadata::is_semantic_block_tag(tag_name)) return;
    std::string name(tag_name);
    if (m_semantic_tags.insert(name).second) {
        HB_LOG_DEBUG("[parser] Semantic tag mapped to block layout (semantics not implemented): <" << name << ">");
    }
}

void Parser::maybe_close_paragraph(ParseState& state, std::string_view tag_name) {
    if (!TagMetadata::closes_paragraph_on_start(tag_name)) return;
    if (state.open_elements.size() <= 1) return;
    for (size_t i = state.open_elements.size(); i-- > 1;) {
        auto* element = dynamic_cast<DOM::Element*>(state.open_elements[i]);
        if (element && element->get_tag_name() == Hummingbird::Html::TagNames::P) {
            state.open_elements.resize(i);
            break;
        }
    }
}

void Parser::pop_to_matching_ancestor(ParseState& state, std::string_view tag_name) {
    if (state.open_elements.size() <= 1) return;
    size_t match_index = 0;
    bool found = false;
    for (size_t i = state.open_elements.size(); i-- > 1;) {  // skip root at 0
        auto* element = dynamic_cast<DOM::Element*>(state.open_elements[i]);
        if (element && element->get_tag_name() == tag_name) {
            match_index = i;
            found = true;
            break;
        }
    }
    if (found) {
        state.open_elements.resize(match_index);
    }
}

// Spec "in body", start tag option/optgroup: "If the current node is an option
// element, pop the current node off the stack of open elements." Without it the
// common unclosed form `<option>A<option selected>B` nested B inside A, and a
// `<select>` — which reads its direct option children — never saw B at all.
void Parser::maybe_close_option(ParseState& state, std::string_view tag_name) {
    if (tag_name != Hummingbird::Html::TagNames::Option && tag_name != Hummingbird::Html::TagNames::OptGroup) return;
    if (state.open_elements.size() <= 1) return;
    if (auto* top_el = dynamic_cast<DOM::Element*>(state.open_elements.back())) {
        if (top_el->get_tag_name() == Hummingbird::Html::TagNames::Option) {
            state.open_elements.pop_back();
        }
    }
}

void Parser::maybe_close_list_item(ParseState& state, std::string_view tag_name) {
    if (tag_name != Hummingbird::Html::TagNames::Li || state.open_elements.empty()) return;
    if (auto* top_el = dynamic_cast<DOM::Element*>(state.open_elements.back())) {
        if (top_el->get_tag_name() == Hummingbird::Html::TagNames::Li) {
            state.open_elements.pop_back();
        }
    }
}

}  // namespace Hummingbird::Html
