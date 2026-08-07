#include "engine/document/DocumentInteraction.h"

#include <sstream>

#include "core/dom/Element.h"
#include "engine/document/DocumentModel.h"
#include "engine/document/HitTestUtils.h"
#include "html/HtmlAttributeNames.h"
#include "layout/RenderObject.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Engine {

namespace {
const char* display_name(Css::ComputedStyle::Display display) {
    switch (display) {
        case Css::ComputedStyle::Display::Block:
            return "block";
        case Css::ComputedStyle::Display::Inline:
            return "inline";
        case Css::ComputedStyle::Display::InlineBlock:
            return "inline-block";
        case Css::ComputedStyle::Display::ListItem:
            return "list-item";
        case Css::ComputedStyle::Display::Flex:
            return "flex";
        case Css::ComputedStyle::Display::Grid:
            return "grid";
        case Css::ComputedStyle::Display::None:
            return "none";
    }
    return "?";
}

const char* position_name(Css::ComputedStyle::Position position) {
    switch (position) {
        case Css::ComputedStyle::Position::Static:
            return "static";
        case Css::ComputedStyle::Position::Relative:
            return "relative";
        case Css::ComputedStyle::Position::Fixed:
            return "fixed";
        case Css::ComputedStyle::Position::Sticky:
            return "sticky";
        case Css::ComputedStyle::Position::Absolute:
            return "absolute";
    }
    return "?";
}

const char* overflow_name(Css::ComputedStyle::Overflow overflow) {
    switch (overflow) {
        case Css::ComputedStyle::Overflow::Visible:
            return "visible";
        case Css::ComputedStyle::Overflow::Hidden:
            return "hidden";
        case Css::ComputedStyle::Overflow::Scroll:
            return "scroll";
        case Css::ComputedStyle::Overflow::Auto:
            return "auto";
    }
    return "?";
}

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
        os << " display=" << display_name(style->display) << " position=" << position_name(style->position);
        os << " width=" << format_optional_length(style->width) << " height=" << format_optional_length(style->height);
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
        os << " overflow=" << overflow_name(style->overflow_x) << "/" << overflow_name(style->overflow_y);
        os << " opacity=" << style->opacity
           << " visibility=" << (style->visibility == Css::ComputedStyle::Visibility::Visible ? "visible" : "hidden");
    }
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
