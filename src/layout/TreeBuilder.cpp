#include "layout/TreeBuilder.h"

#include <string>
#include <utility>
#include <vector>

#include "core/ArenaAllocator.h"
#include "core/dom/Element.h"
#include "core/dom/Text.h"
#include "layout/RenderFactory.h"
#include "layout/TagRenderMap.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Layout {

namespace {
bool is_whitespace_only(const std::string& text) {
    for (char c : text) {
        if (c != ' ' && c != '\n' && c != '\r' && c != '\t') {
            return false;
        }
    }
    return true;
}

std::unique_ptr<RenderObject> create_render_for_display(const DOM::Element* element,
                                                        Css::ComputedStyle::Display display) {
    switch (display) {
        case Css::ComputedStyle::Display::Inline:
            return RenderFactory::create_inline_box(element);
        case Css::ComputedStyle::Display::InlineBlock:
            return RenderFactory::create_inline_block_box(element);
        case Css::ComputedStyle::Display::ListItem:
            return RenderFactory::create_list_item(element);
        case Css::ComputedStyle::Display::Flex:
            return RenderFactory::create_flex_box(element);
        case Css::ComputedStyle::Display::Grid:
            return RenderFactory::create_grid_box(element);
        case Css::ComputedStyle::Display::None:
            return nullptr;
        case Css::ComputedStyle::Display::Block:
        default:
            return RenderFactory::create_block_box(element);
    }
}

bool should_skip_text_node(const DOM::Text* text_node) {
    if (!text_node || text_node->get_text().empty()) {
        return true;
    }
    const auto& text = text_node->get_text();
    if (!is_whitespace_only(text)) {
        return false;
    }
    auto style = text_node->get_computed_style();
    return !style || style->whitespace != Css::ComputedStyle::WhiteSpace::Preserve;
}
}  // namespace

std::unique_ptr<RenderObject> create_render_object(const DOM::Node* node) {
    if (auto element_node = dynamic_cast<const DOM::Element*>(node)) {
        // Skip non-visual elements for now.
        const auto& tag = element_node->get_tag_name();
        if (TagRenderMap::is_non_visual_tag(tag)) {
            return nullptr;
        }
        if (TagRenderMap::is_special_tag(tag)) {
            return TagRenderMap::create_special_render_object(element_node);
        }
        auto style = element_node->get_computed_style();
        if (style) {
            return create_render_for_display(element_node, style->display);
        }
        return RenderFactory::create_block_box(element_node);
    } else if (auto text_node = dynamic_cast<const DOM::Text*>(node)) {
        if (!should_skip_text_node(text_node)) {
            return RenderFactory::create_text_box(text_node);
        }
    }
    return nullptr;
}

bool is_display_none(const DOM::Node* node) {
    if (!node) return false;
    auto style = node->get_computed_style();
    return style && style->display == Css::ComputedStyle::Display::None;
}

// One DOM node can produce MORE than one render box.
//
// That is not an optimisation, it is CSS 2.1 §9.2.1.1: an inline box containing
// a block-level box is SPLIT around it, and `<a>before<div/>after</a>` becomes
// three boxes rather than one. Building a single box per node is why a block
// child of an inline was never laid out at all (T-LAYOUT-BLOCK-IN-INLINE-1) —
// the inline path walks its children asking each `Inline()`, and a block-level
// child simply answered no and was skipped.
//
// So the recursion returns a SEQUENCE. A block-level parent absorbs it; an
// inline parent splits again, which is how nesting resolves itself without a
// special case.
using RenderSequence = std::vector<std::unique_ptr<RenderObject>>;

RenderSequence build_recursive(const DOM::Node* node) {
    RenderSequence out;
    if (!node || is_display_none(node)) {
        return out;
    }

    auto render_object = create_render_object(node);

    // If the current DOM node doesn't produce a render object (e.g., whitespace text node),
    // we skip this node entirely.
    if (!render_object) {
        return out;
    }

    for (const auto& child_dom : node->get_children()) {
        for (auto& child_render_object : build_recursive(child_dom.get())) {
            render_object->append_child(std::move(child_render_object));
        }
    }

    out.push_back(std::move(render_object));
    return out;
}

std::unique_ptr<RenderObject> TreeBuilder::build_impl(const DOM::Node* dom_root) {
    if (!dom_root) return nullptr;

    // Always return a render root to host visible children, even if the root DOM node itself is non-visual.
    auto render_root = create_render_object(dom_root);
    if (!render_root) {
        render_root = RenderFactory::create_block_box(dom_root);
    }

    for (const auto& child_dom : dom_root->get_children()) {
        if (is_display_none(child_dom.get())) {
            continue;
        }
        for (auto& child_render_object : build_recursive(child_dom.get())) {
            render_root->append_child(std::move(child_render_object));
        }
    }

    return render_root;
}

}  // namespace Hummingbird::Layout
