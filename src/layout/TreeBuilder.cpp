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
#include "layout/flex/FlexBox.h"
#include "layout/flow/InlineBox.h"
#include "layout/flow/TextBox.h"
#include "layout/geometry/PositioningUtils.h"
#include "layout/grid/GridBox.h"
#include "layout/table/RenderTable.h"
#include "style/types/ComputedStyle.h"
#include "style/types/ComputedStyleNames.h"
#include "style/types/UnsupportedDisplay.h"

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

// THE display-to-box decision: every element that is not an HTML table tag or
// another tag-built box (`TagRenderMap`), and every generated box, gets its box
// here and nowhere else. `generated` names the pseudo-element when the box is
// one; it then has no DOM node of its own and `element` is its originating
// element.
//
// Every value is named and there is no `default:`, so a display added later has
// to be placed on purpose. A value that silently became a block box is the trap
// AGENTS.md describes ("an unsupported VALUE is more dangerous than an
// unsupported PROPERTY"), and the table family arrived in exactly that state.
//
// The table family (T-CSS-DISPLAY-TABLE-VALUE-1). The cascade computes each of
// these as itself; until the table layout serves them, they get:
//   * `table`        -- a block-level box with a new block formatting context
//                       and a shrink-to-fit width, which is what CSS 2.1
//                       §17.2.1's table wrapper amounts to for a table whose only
//                       content is one anonymous cell;
//   * `inline-table` -- the same box inline-level: an atomic inline;
//   * the table-internal values -- the block box they had, with a warning that
//                       says so.
// T-LAYOUT-DISPLAY-TABLE-FAMILY-1 swaps the `Table*` cases below to the table
// renderers (`RenderTable` and its section/row/cell, plus the anonymous boxes
// §17.2.1 requires) and changes nothing else in this function.
std::unique_ptr<RenderObject> create_render_for_display(const DOM::Element& element,
                                                        Css::ComputedStyle::Display display,
                                                        RenderObject::GeneratedBox generated) {
    using Display = Css::ComputedStyle::Display;
    const DOM::Element* node = generated == RenderObject::GeneratedBox::None ? &element : nullptr;
    std::unique_ptr<RenderObject> box;
    switch (display) {
        case Display::Block:
            box = RenderFactory::create_block_box(node);
            break;
        case Display::Inline:
            box = RenderFactory::create_inline_box(node);
            break;
        case Display::InlineBlock:
            box = RenderFactory::create_inline_block_box(node);
            break;
        case Display::ListItem:
            box = RenderFactory::create_list_item(node);
            break;
        case Display::Flex:
            box = RenderFactory::create_flex_box(node);
            break;
        case Display::InlineFlex:
            box = RenderFactory::create_inline_flex_box(node);
            break;
        case Display::Grid:
            box = RenderFactory::create_grid_box(node);
            break;
        case Display::Table:
            box = RenderFactory::create_shrink_to_fit_block_box(node);
            break;
        case Display::InlineTable:
            box = RenderFactory::create_inline_block_box(node);
            break;
        case Display::TableRowGroup:
        case Display::TableHeaderGroup:
        case Display::TableFooterGroup:
        case Display::TableRow:
        case Display::TableCell:
        case Display::TableColumnGroup:
        case Display::TableColumn:
        case Display::TableCaption: {
            std::string value = Css::Names::display(display);
            if (generated != RenderObject::GeneratedBox::None) {
                value += generated == RenderObject::GeneratedBox::Before ? " (::before)" : " (::after)";
            }
            Css::warn_unsupported_display("layout", value, &element,
                                          "laid out as a block box until T-LAYOUT-DISPLAY-TABLE-FAMILY-1");
            box = RenderFactory::create_block_box(node);
            break;
        }
        case Display::None:
            return nullptr;
    }
    if (box && generated != RenderObject::GeneratedBox::None) {
        box->make_generated_box(&element, generated);
    }
    return box;
}

bool should_skip_text_node(const DOM::Text* text_node) {
    return !text_node || text_node->get_text().empty();
}

// A float or an absolutely positioned box: in the child list, but not on the
// line. Text is always on the line, whatever style its node carries.
bool takes_no_place_on_the_line(const RenderObject& box) {
    if (dynamic_cast<const TextBox*>(&box)) {
        return false;
    }
    const auto* style = box.get_computed_style();
    return style && (style->float_type != Css::ComputedStyle::Float::None || Positioning::is_out_of_flow(style));
}

// Whitespace-only text whose `white-space` collapses it. Whether it makes a
// box depends on its NEIGHBOURS, which only `build_children` sees; see
// `drop_unrendered_whitespace`.
bool is_collapsible_whitespace(const RenderObject& box) {
    // `source_text()`, not the DOM node: the text of a `::before` / `::after`
    // box has no node. (That text is the one child of its generated box and is
    // never a sibling in the list this is asked about, so the answer for it
    // decides nothing today; it is asked the same way so the two cannot drift.)
    const auto* text_box = dynamic_cast<const TextBox*>(&box);
    if (!text_box || !is_whitespace_only(text_box->source_text())) {
        return false;
    }
    const auto* style = text_box->get_computed_style();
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
            return create_render_for_display(*element_node, style->display, RenderObject::GeneratedBox::None);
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
// the same mapping as an element's box.
//
// Its children: none for `content: ""`; for a string, ONE text box
// (T-CSS-GENERATED-CONTENT-TEXT-1). That text box is an ordinary `TextBox`
// whose source is the pseudo style's `content_text` instead of a DOM text
// node, so white-space processing, `text-transform`, letter-spacing, wrapping
// and its place on the line are the code every text run goes through, not a
// second copy of it. A string that is only collapsible white space reaches
// here in a `display: inline` box alone (the cascade turns it into the empty
// box everywhere else) and is a word space on the parent's line.
std::unique_ptr<RenderObject> create_generated_box(const DOM::Element& element, RenderObject::GeneratedBox which) {
    const auto style = element.get_computed_style();
    if (!style) {
        return nullptr;
    }
    const bool is_before = which == RenderObject::GeneratedBox::Before;
    const auto& pseudo_style = is_before ? style->before_style : style->after_style;
    if (!pseudo_style) {
        return nullptr;
    }
    auto box = create_render_for_display(element, pseudo_style->display, which);
    if (!box || pseudo_style->content != Css::ComputedStyle::Content::String) {
        return box;
    }
    auto text = RenderFactory::create_text_box(nullptr);
    text->make_generated_box(
        &element, is_before ? RenderObject::GeneratedBox::BeforeText : RenderObject::GeneratedBox::AfterText);
    box->append_child(std::move(text));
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

// Does this box sit on a line, where a word space beside it would show?
bool sits_on_the_line(const RenderObject& box) {
    return box.is_inline_level() && !takes_no_place_on_the_line(box);
}

// Containers whose children are not laid out in lines: a flex or grid
// container ignores whitespace-only text (CSS Flexbox §4, CSS Grid §6.1: "is
// not rendered, just as if its text nodes were display:none"), and a table,
// row group or row places its children by type.
bool children_form_lines(const RenderObject& box) {
    return !dynamic_cast<const FlexBox*>(&box) && !dynamic_cast<const GridBox*>(&box) &&
           !lays_out_children_by_type(box);
}

// Whitespace-only text between two boxes that sit on a line is a word space
// (CSS Text 3 §4.1.1: it collapses to one space, it does not disappear):
// `<b>počasí</b> <b>Praha</b>` reads "počasí Praha". The tree used to drop every
// whitespace-only node and painted "počasíPraha" in search.seznam.cz's result
// titles (T-TEXT-MISSING-SPACES-1, cause (a)).
//
// A whitespace node makes a box only when the nearest sibling on EACH side
// sits on a line. "Nearest" looks past floats and absolutely positioned boxes,
// which take no place on the line (`a <img float> b` has a space), and past
// other whitespace nodes (two of them with a comment or a `display: none`
// element between are still one space; the first is kept). Everywhere else it
// makes no box, as before: next to a block, at either end of its parent, in a
// flex or grid container, in a table, row group or row.
//
// NOT covered, and still dropped: a whitespace node at the edge of an inline
// parent (`<a>x</a><span> <b>y</b></span>`), which CSS also keeps. Keeping it
// needs the last line of a block to drop its trailing space first, or every
// pretty-printed link (`<a>`, newline, `<span>Home</span>`, newline, `</a>`)
// grows by a space (T-TEXT-INLINE-EDGE-SPACE-1, after
// T-TEXT-LINE-END-SPACE-LAST-LINE-1).
//
// A kept space is an ordinary collapsible-space run, so the line builder
// removes one at the start of a line or after another space, and lets one at a
// wrap hang (T-TEXT-WRAP-LEADING-SPACE-1).
void drop_unrendered_whitespace(const RenderObject& parent, RenderSequence& children) {
    const bool lines = children_form_lines(parent);
    // Whether the nearest sibling AFTER `index` that takes a place is on a line.
    //
    // The answer belongs to that sibling, not to `index`: every node before it
    // gets the same one. So it is found once and kept until the walk below
    // passes the sibling it came from. Asking afresh for each whitespace node
    // rescanned the rest of the list whenever the answer was "nothing on a line
    // follows" - an inline and then N whitespace nodes separated by
    // `display: none` elements (a filterable list, a row of templates) cost
    // N^2/2 sibling visits, 37 s of tree building at N = 40 000
    // (T-LAYOUT-WHITESPACE-SCAN-QUADRATIC-1).
    size_t answered_before = 0;  // the cached answer holds for every index below this
    bool inline_follows = false;
    const auto followed_by_inline = [&](size_t index) {
        if (index < answered_before) {
            return inline_follows;
        }
        size_t next = index + 1;
        for (; next < children.size(); ++next) {
            TreeBuilder::count_whitespace_sibling_visit();
            const RenderObject& sibling = *children[next];
            if (!is_collapsible_whitespace(sibling) && !takes_no_place_on_the_line(sibling)) {
                break;
            }
        }
        answered_before = next;
        inline_follows = next < children.size() && sits_on_the_line(*children[next]);
        return inline_follows;
    };

    RenderSequence kept;
    kept.reserve(children.size());
    // The nearest kept sibling that takes a place, and whether it is a box on a
    // line that a space may follow (not itself a space).
    bool after_inline = false;
    for (size_t i = 0; i < children.size(); ++i) {
        if (is_collapsible_whitespace(*children[i])) {
            if (!lines || !after_inline || !followed_by_inline(i)) {
                continue;
            }
            after_inline = false;  // a second space here would be a double space
        } else if (!takes_no_place_on_the_line(*children[i])) {
            after_inline = sits_on_the_line(*children[i]);
        }
        kept.push_back(std::move(children[i]));
    }
    children = std::move(kept);
}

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
    drop_unrendered_whitespace(box, children);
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
    //
    // A replaced element has none: what is inside an `<svg>` is the picture,
    // drawn by the rasteriser from the DOM, not CSS boxes. Building them made
    // every `<path>` a zero-size inline box and every nested `<svg>` a second
    // replaced element that nothing ever laid out.
    RenderSequence children = render_object->is_replaced() ? RenderSequence{} : build_children(node, *render_object);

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
