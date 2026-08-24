#include "engine/document/DocumentInteraction.h"

#include <sstream>

#include "core/dom/Element.h"
#include "engine/document/DocumentModel.h"
#include "engine/document/HitTestUtils.h"
#include "html/HtmlAttributeNames.h"
#include "layout/RenderObject.h"
#include "style/types/ComputedStyle.h"
#include "style/types/ComputedStyleNames.h"

namespace Hummingbird::Engine {

namespace {
std::string format_color(const Color& color) {
    std::ostringstream os;
    os << "rgba(" << static_cast<int>(color.r) << "," << static_cast<int>(color.g) << "," << static_cast<int>(color.b)
       << "," << static_cast<int>(color.a) << ")";
    return os.str();
}

std::string format_optional_length(const std::optional<Css::ComputedStyle::LengthValue>& length) {
    if (!length) {
        return "auto";
    }
    std::ostringstream os;
    if (length->has_percent) {
        os << length->percent << "%";
        if (length->px != 0.0f) {
            os << (length->px < 0.0f ? "" : "+") << length->px << "px";
        }
    } else {
        os << length->px << "px";
    }
    return os.str();
}

// The ancestors, innermost first, with the three declarations that decide where
// a box ends up: display, position, and the width it was given.
//
// The inspector reports the box the CLICK lands on, which is the deepest one —
// and that is often not the box that put it there. Chasing a seznam.cz headline
// that had grown by 18px, four rounds of clicking produced the `<button>` and
// the `<svg>` inside it and could never produce the `<div>` wrapping them,
// because a wrapper is never the topmost thing at a point. The question an
// inspector is really being asked is "why is this here", and that is an
// ancestor question (T-STYLE-SEZNAM-POPOVER-WRAPPER-1).
//
// Deliberately terse: one line, no rects. The full detail of any single
// ancestor is one more click away, and a chain that wraps the terminal is a
// chain nobody reads.
std::string describe_ancestors(const Layout::RenderObject& node) {
    std::ostringstream os;
    int depth = 0;
    for (const auto* ancestor = node.get_parent(); ancestor != nullptr; ancestor = ancestor->get_parent()) {
        // Deep trees are ordinary on real pages — seznam nests twenty-odd divs
        // before reaching content — and the boxes that explain a layout are the
        // near ones.
        // Ten, not six. The chain is how a reader finds the box that actually
        // decided the geometry, and on a component-framework page six links
        // does not leave the neighbourhood: a seznam.cz services panel ran
        // slideable-content > position-relative > slideable-content > pt-2 >
        // gadget__content > gadget and hit the cap still inside its own widget,
        // with the flex container that placed it one link further out.
        if (++depth > 10) {
            os << " < …";
            break;
        }
        const auto* element = dynamic_cast<const DOM::Element*>(ancestor->get_dom_node());
        os << " < " << (element ? element->get_tag_name() : std::string("#anon"));
        if (element) {
            if (const auto* classes = element->find_attribute(Hummingbird::Html::AttributeNames::Class);
                classes && !classes->empty()) {
                std::string first(*classes);
                const size_t space = first.find(' ');
                if (space != std::string::npos) first = first.substr(0, space);
                os << "." << first;
            }
        }
        if (const auto* style = ancestor->get_computed_style()) {
            os << "[" << Css::Names::display(style->display) << "," << Css::Names::position(style->position);
            // Float belongs in this triple as much as display and position do:
            // it takes a box out of normal flow and makes it shrink-to-fit, and
            // its absence here cost a round of inference. The seznam.cz wrapper
            // read `[block,static,70]` — a 70px static block inside a 253px
            // parent — and float had to be DEDUCED from the width rather than
            // read. Printed only when set, so the common case stays terse.
            if (style->float_type != Css::ComputedStyle::Float::None) {
                os << "," << (style->float_type == Css::ComputedStyle::Float::Left ? "float-left" : "float-right");
            }
            // z-index on the ANCESTORS, because stacking is an ancestor question
            // before it is an element one: a positioned box with a z-index forms
            // a stacking context, and everything inside it is then confined
            // beneath whatever that context sorts to. A backdrop with
            // `z-index: 1` painting over an article says nothing on its own —
            // the answer is which ancestor context each of them lands in.
            //
            // Printed only when set, so the common case stays terse; `auto` is
            // the absence, and `auto` is not `0` (story 10.3.1).
            if (style->z_index) {
                os << ",z" << *style->z_index;
            }
            // Which WAY a flex container lays its children out. `[flex,static,952]`
            // says an ancestor is a flex container and leaves the one thing that
            // decides whether its children sit side by side or stacked to be
            // guessed — and "this should be a box on the right, it is a row" is
            // exactly that question. A seznam.cz services panel reported
            // `div.d-flex[flex,static,952]` above a full-width child, which is
            // consistent with a column container AND with a row whose siblings
            // collapsed, and the line could not separate them.
            if (style->display == Css::ComputedStyle::Display::Flex ||
                style->display == Css::ComputedStyle::Display::InlineFlex) {
                os << "," << Css::Names::flex_direction(style->flex_direction);
                if (style->flex_wrap != Css::ComputedStyle::FlexWrap::NoWrap) {
                    os << ",wrap";
                }
            }
            // What each ancestor asked for as an ITEM, when it asked for
            // anything. The used width is already here; these say why it is
            // that — and a box that wrapped onto its own line inside a
            // `row wrap` container looks identical to one that was given the
            // full width, unless its basis is visible.
            if (style->flex_grow != 0.0f) {
                os << ",grow" << style->flex_grow;
            }
            if (style->flex_basis) {
                os << ",basis" << format_optional_length(style->flex_basis);
            }
            if (style->width) {
                os << ",w" << format_optional_length(style->width);
            }
            os << "," << ancestor->get_rect().width << "]";
        }
    }
    return os.str();
}

std::string describe(const Layout::RenderObject& node, const Layout::Rect& absolute) {
    std::ostringstream os;
    const auto* element = dynamic_cast<const DOM::Element*>(node.get_dom_node());
    os << "<" << (element ? element->get_tag_name() : std::string("#text")) << ">";
    if (element) {
        if (const auto* id = element->find_attribute(Hummingbird::Html::AttributeNames::Id); id && !id->empty()) {
            os << " #" << *id;
        }
        if (const auto* classes = element->find_attribute(Hummingbird::Html::AttributeNames::Class);
            classes && !classes->empty()) {
            os << " class='" << *classes << "'";
        }
    }
    os << " rect=(" << absolute.x << "," << absolute.y << " " << absolute.width << "x" << absolute.height << ")";
    if (const auto* style = node.get_computed_style()) {
        os << " display=" << Css::Names::display(style->display)
           << " position=" << Css::Names::position(style->position);
        os << " width=" << format_optional_length(style->width) << " height=" << format_optional_length(style->height);
        // The min/max pair, because "why is this box that width" has them as
        // answers as often as `width` does — and a flex item's automatic minimum
        // is now a real floor, so `min-width: auto` versus `min-width: 0` is the
        // difference between a row that overflows and one that crushes.
        os << " min-w=" << format_optional_length(style->min_width)
           << " max-w=" << format_optional_length(style->max_width);
        // How this box takes part in a flex layout, as a CONTAINER and as an
        // ITEM. Both halves are needed and they are different boxes' business:
        // the container decides the axis and the distribution, the item decides
        // its own share.
        //
        // Absent entirely until now, on a line whose whole purpose is "why is
        // this box here" — and the pages this engine is being pointed at lay
        // themselves out with flex. A seznam.cz services panel reported
        // `display=flex` with no direction and no grow, which is the two facts
        // that decide whether it is a right-hand box or a full-width row
        // (T-DIAG-FLEX-PROPERTIES-1).
        if (style->display == Css::ComputedStyle::Display::Flex ||
            style->display == Css::ComputedStyle::Display::InlineFlex) {
            os << " flex-flow=" << Css::Names::flex_direction(style->flex_direction) << "/"
               << Css::Names::flex_wrap(style->flex_wrap)
               << " justify=" << Css::Names::justify_content(style->justify_content)
               << " align-items=" << Css::Names::align_items(style->align_items);
            if (style->row_gap != 0.0f || style->column_gap != 0.0f) {
                os << " gap=" << style->row_gap << "/" << style->column_gap;
            }
        }
        // Printed unconditionally rather than only inside a flex parent: the
        // reader is looking at ONE box and cannot see what its parent is, and
        // `flex: 0 1 auto` is exactly as informative as `flex: 1`.
        os << " flex=" << style->flex_grow << " " << style->flex_shrink << " "
           << (style->flex_basis ? format_optional_length(style->flex_basis) : std::string("auto"));
        os << " margin=(" << style->margin.top << " " << style->margin.right << " " << style->margin.bottom << " "
           << style->margin.left << ")";
        os << " padding=(" << style->padding.top << " " << style->padding.right << " " << style->padding.bottom << " "
           << style->padding.left << ")";
        // Why a box looks the way it does, not just where it is. Added 2026-08-07
        // after two rounds of guessing from a screenshot why a control appeared
        // blank: "it is invisible" has at least four causes — no background, a
        // colour matching the one behind it, a clip, or nothing painted at all —
        // and the inspector could not tell them apart.
        os << " color=" << format_color(style->color);
        os << " background=" << (style->background ? format_color(*style->background) : std::string("none"));
        os << " border=(" << style->border_width.top << " " << style->border_width.right << " "
           << style->border_width.bottom << " " << style->border_width.left << ")";
        os << " overflow=" << Css::Names::overflow(style->overflow_x) << "/" << Css::Names::overflow(style->overflow_y);
        os << " opacity=" << style->opacity
           << " visibility=" << (style->visibility == Css::ComputedStyle::Visibility::Visible ? "visible" : "hidden");
        // WHAT IT PAINTS OVER, which is a different question from where it is
        // and was not answerable from this line at all. A positioned box paints
        // above in-flow content in the same stacking context unless its z-index
        // says otherwise, so "why is this covering the article" needs the
        // z-index — and `auto` is not `0`, which is exactly the distinction
        // story 10.3.1 was about.
        //
        // Added while chasing a full-screen `position: fixed` image on super.cz
        // that the reference paints BEHIND the text as a blurred backdrop and we
        // paint over it. Whether that is a z-index we are dropping or a stacking
        // context we are not forming, this line is where the answer has to show
        // up.
        os << " z-index=" << (style->z_index ? std::to_string(*style->z_index) : std::string("auto"));
    }
    os << describe_ancestors(node);
    return os.str();
}
}  // namespace

DocumentInteraction::DocumentInteraction(DocumentModel& model) : model_(model), navigation_(model) {}

std::optional<std::string> DocumentInteraction::inspect_at(const HitTestContext& context) const {
    // The inspector must report the box the user is pointing at, which is the
    // box the CLICK would land on — so it shares the hit-test rather than
    // walking the tree its own way. It used to walk separately, and paid for it:
    // it subtracted `scroll_y` from the offset on top of the scroll the tree
    // already carries (story 10.2.1.1), so on a scrolled page it named a box
    // twice the scroll distance away from the cursor.
    return HitTest::hit_test_z_order<std::string>(
        model_.render_tree(), context.point, context.viewport,
        [&](const Layout::RenderObject& node, const Layout::Rect& absolute) -> std::optional<std::string> {
            if (!dynamic_cast<const DOM::Element*>(node.get_dom_node())) {
                return std::nullopt;
            }
            return describe(node, absolute);
        });
}

void DocumentInteraction::reset() {
    input_controller_.reset();
}

std::optional<std::string> DocumentInteraction::hit_test_link(const HitTestContext& context) const {
    return navigation_.hit_test_link(model_.render_tree(), context.point, context.viewport, context.scroll_y,
                                     context.base_url);
}

std::optional<FormSubmission> DocumentInteraction::submit_form_at(const HitTestContext& context) const {
    return navigation_.submit_form_at(model_.render_tree(), context.point, context.viewport, context.scroll_y,
                                      context.base_url);
}

bool DocumentInteraction::focus_input_at(const Layout::RenderObject* render_tree, const HitTestContext& context) {
    return input_controller_.focus_input_at(render_tree, context.point, context.viewport, context.scroll_y);
}

bool DocumentInteraction::focus_autofocus_input(const Layout::RenderObject* render_tree) {
    return input_controller_.focus_autofocus_input(render_tree);
}

bool DocumentInteraction::clear_input_focus() {
    return input_controller_.clear_focus();
}

bool DocumentInteraction::apply_script_focus(DOM::Element* element, bool focused) {
    return focused ? input_controller_.focus_element(element) : input_controller_.blur_element(element);
}

bool DocumentInteraction::set_control_interaction_at(const Layout::RenderObject* render_tree,
                                                     const HitTestContext& context) {
    return input_controller_.set_control_interaction_at(render_tree, context.point, context.viewport, context.scroll_y);
}

bool DocumentInteraction::clear_control_interaction() {
    return input_controller_.clear_control_interaction();
}

DocumentInteraction::InputEditResult DocumentInteraction::handle_text_input(std::string_view text) {
    auto result = input_controller_.handle_text_input(text);
    return {result.handled, result.needs_repaint, std::nullopt};
}

DocumentInteraction::InputEditResult DocumentInteraction::handle_key_down(const InputEvent& event,
                                                                          std::string_view base_url) {
    auto result = input_controller_.handle_key_down(event);
    InputEditResult output{result.handled, result.needs_repaint, std::nullopt};

    if (event.key.key == Key::Enter && input_controller_.has_focus() && !input_controller_.focused_is_multiline()) {
        const auto* focused = input_controller_.focused_element();
        if (focused) {
            output.submitted_form = model_.build_form_submission(*focused, base_url);
        }
        output.handled = true;
    }

    return output;
}

void DocumentInteraction::paint_controls(const Layout::RenderObject* render_tree, IGraphicsContext& graphics,
                                         const Layout::Rect& viewport, float scroll_y, bool repaint_background) const {
    input_controller_.paint_controls(render_tree, graphics, viewport, scroll_y, repaint_background);
}

}  // namespace Hummingbird::Engine
