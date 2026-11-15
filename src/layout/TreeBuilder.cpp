#include "layout/TreeBuilder.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "core/ArenaAllocator.h"
#include "core/dom/Element.h"
#include "core/dom/Text.h"
#include "html/HtmlTagNames.h"
#include "layout/RenderFactory.h"
#include "layout/TagRenderMap.h"
#include "layout/flow/InlineBox.h"
#include "layout/geometry/PositioningUtils.h"
#include "layout/table/RenderTable.h"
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
        case Css::ComputedStyle::Display::InlineFlex:
            return RenderFactory::create_inline_flex_box(element);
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

// Does this child force the inline around it to break?
//
// Only an IN-FLOW block-level box does. Two exclusions, and both matter:
//
//   * An inline-level child (text, another inline, an atomic inline-block)
//     belongs on the line and never splits anything.
//   * An out-of-flow child does not participate in the inline formatting
//     context at all, so `position: absolute` inside an `<a>` must NOT break
//     the link in two. `RenderObject::Inline()` deliberately answers "not
//     inline" for those, which is the right answer for line building and the
//     wrong one here — hence `is_inline_level()`, which describes the box, plus
//     a separate out-of-flow test.
//   * A FLOAT, for the same reason. §9.5 takes a float out of the normal flow,
//     so it is exactly as ineligible as an absolute — and `is_out_of_flow` does
//     not cover it, because that predicate answers a different question
//     (whether positioning places the box) and is used by the positioning pass.
//
// This function shipped testing only `is_out_of_flow` while its own comment
// said "in-flow", and seznam.cz caught the difference: every news headline has
// a floated summary badge inside a `<span>`, so every headline was broken in
// two and grew a line (T-STYLE-SEZNAM-POPOVER-WRAPPER-1). The prose was right
// and the code did not implement it.
bool splits_the_inline(const RenderObject& child) {
    if (child.is_inline_level()) {
        return false;
    }
    const auto* style = child.get_computed_style();
    if (style && style->float_type != Css::ComputedStyle::Float::None) {
        return false;
    }
    return !Positioning::is_out_of_flow(style);
}

// The `::before` (`::after`) box of `element`, or null when it generates
// none. Whether it does is the cascade's decision, recorded as a non-null
// `before_style` (`after_style`); see the contract on those fields in
// `ComputedStyle.h`. The box is built from the pseudo-element's `display` by
// the same mapping as an element's box, and it never has children: this slice
// generates no text (`content: ""` only).
std::unique_ptr<RenderObject> create_generated_box(const DOM::Element& element, RenderObject::GeneratedBox which) {
    const auto style = element.get_computed_style();
    if (!style) {
        return nullptr;
    }
    const auto& pseudo_style = which == RenderObject::GeneratedBox::Before ? style->before_style : style->after_style;
    if (!pseudo_style) {
        return nullptr;
    }
    auto box = create_render_for_display(nullptr, pseudo_style->display);
    if (box) {
        box->make_generated_box(&element, which);
    }
    return box;
}

// A box whose children the layout code picks by TYPE, so a generated block
// would sit in its child list and never be laid out. CSS wraps such a child in
// anonymous table boxes (CSS 2.1 §17.2.1); this engine builds none yet, so a
// table, row group or row generates no `::before` / `::after` box. A CELL is
// an ordinary block container and does.
bool lays_out_children_by_type(const RenderObject& box) {
    return dynamic_cast<const RenderTable*>(&box) || dynamic_cast<const RenderTableSection*>(&box) ||
           dynamic_cast<const RenderTableRow*>(&box);
}

RenderSequence build_recursive(const DOM::Node* node);

// The boxes `node`'s principal box `box` contains, in order: its `::before`
// box, the boxes of its DOM children, its `::after` box (CSS 2.1 §12.1:
// "before and after the content of an element"). The generated boxes join the
// sequence BEFORE an inline parent decides whether to split, so a block-level
// `::before` inside an `<a>` splits the link like any block child would, and
// the inline fragments keep the generated boxes at their ends.
RenderSequence build_children(const DOM::Node* node, const RenderObject& box) {
    RenderSequence children;
    const auto* element = dynamic_cast<const DOM::Element*>(node);
    const bool generates = element && !lays_out_children_by_type(box);
    if (generates) {
        if (auto before = create_generated_box(*element, RenderObject::GeneratedBox::Before)) {
            children.push_back(std::move(before));
        }
    }
    for (const auto& child_dom : node->get_children()) {
        for (auto& child_render_object : build_recursive(child_dom.get())) {
            children.push_back(std::move(child_render_object));
        }
    }
    if (generates) {
        if (auto after = create_generated_box(*element, RenderObject::GeneratedBox::After)) {
            children.push_back(std::move(after));
        }
    }
    return children;
}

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

    // Built into a local list rather than appended straight onto the parent,
    // because whether this box keeps them depends on what they turn out to be.
    RenderSequence children = build_children(node, *render_object);

    // Only a `display: inline` box splits. An INLINE-BLOCK does not: it
    // establishes a block formatting context, so a block-level child is
    // ordinary content that `BlockBox::layout_impl` already segments. Testing
    // the produced box rather than the declaration keeps the two in step —
    // `create_render_for_display` owns that mapping.
    const bool is_splittable_inline = dynamic_cast<InlineBox*>(render_object.get()) != nullptr;
    const bool has_block_child =
        is_splittable_inline &&
        std::any_of(children.begin(), children.end(), [](const auto& child) { return splits_the_inline(*child); });

    if (!has_block_child) {
        for (auto& child_render_object : children) {
            render_object->append_child(std::move(child_render_object));
        }
        out.push_back(std::move(render_object));
        return out;
    }

    // CSS 2.1 §9.2.1.1. `<a>before<div>x</div>after</a>` becomes three boxes:
    // the block is hoisted out and the inline is broken into a fragment on
    // either side of it, each keeping the original element's identity and
    // therefore its style — `get_computed_style()` reads through to the DOM
    // node, so a fragment needs nothing copied into it.
    //
    // The spec wraps the fragments in ANONYMOUS BLOCK BOXES. This engine does
    // not need them: `BlockBox::layout_impl` already segments a mixed child
    // list into inline groups and block children, so emitting the sequence flat
    // produces the same boxes the anonymous wrappers would have. If a block
    // container is ever added that cannot segment, this is the place that has
    // to start materialising them.
    //
    // An inline PARENT of this one receives the sequence and splits in turn, so
    // a block nested several inlines deep rises until it reaches a block
    // container without any of them special-casing depth.
    const auto* element = dynamic_cast<const DOM::Element*>(node);
    std::unique_ptr<RenderObject> fragment = std::move(render_object);
    const auto close_fragment = [&] {
        // An empty fragment is not a box. `<a><div>x</div></a>` is a div and
        // nothing else — emitting the zero-width inlines that flank it would
        // put two boxes on the page that the spec never creates, and they would
        // be reported by the collapse invariant, correctly.
        if (fragment && !fragment->get_children().empty()) {
            out.push_back(std::move(fragment));
        }
        fragment.reset();
    };

    for (auto& child_render_object : children) {
        if (splits_the_inline(*child_render_object)) {
            close_fragment();
            out.push_back(std::move(child_render_object));
            continue;
        }
        if (!fragment) {
            fragment = RenderFactory::create_inline_box(element);
        }
        fragment->append_child(std::move(child_render_object));
    }
    close_fragment();
    return out;
}

std::unique_ptr<RenderObject> TreeBuilder::build_impl(const DOM::Node* dom_root) {
    if (!dom_root) return nullptr;

    // Always return a render root to host visible children, even if the root DOM node itself is non-visual.
    auto render_root = create_render_object(dom_root);
    if (!render_root) {
        render_root = RenderFactory::create_block_box(dom_root);
    }

    // The document CONTAINER, whichever of the two shapes it arrives in: the
    // parser's synthetic `<root>` element, whose child is the real root element
    // (`SelectorMatcher` identifies `:root` by exactly this test), or a DOM root
    // that produced no box of its own and got the stand-in above.
    //
    // Either way it is not a CSS box. It stands in for the INITIAL CONTAINING
    // BLOCK, so it states no size and establishes no containing block: it hands
    // `<html>` the viewport it was given, which is the first rung of
    // `html, body, #app { height: 100% }` and therefore all of them
    // (story 10.4.2). Marked here because this is the only place that knows
    // which box that is; a tree rooted at a real `<body>` -- as several tests
    // are -- gets no mark and behaves as the CSS box it is, auto height and all.
    const auto* root_element = dynamic_cast<const DOM::Element*>(dom_root);
    if (!root_element || root_element->get_tag_name() == Hummingbird::Html::TagNames::Root) {
        render_root->mark_as_initial_containing_block();
    }

    for (auto& child_render_object : build_children(dom_root, *render_root)) {
        render_root->append_child(std::move(child_render_object));
    }

    return render_root;
}

}  // namespace Hummingbird::Layout
