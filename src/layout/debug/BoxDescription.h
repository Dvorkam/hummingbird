#pragma once

#include <string>
#include <string_view>

#include "core/dom/Element.h"
#include "layout/RenderObject.h"

// How a diagnostic names a box: `<div> id='main' class='wrap wide'`.
//
// One function because there were four, each a little different (class before
// id, id left out, the tag inside or outside the brackets), in the layout
// invariants (twice), the table-column trace and the flex trace. A log line is
// read next to other log lines, and grepped for; the same box has to read the
// same way in all of them.
namespace Hummingbird::Layout::Debug {

// What to call a box with no element of its own: a generated box names its
// pseudo-element, so a line about `.wrap::before` does not read as some
// anonymous box nobody can find in the markup.
inline std::string unnamed_box_label(const RenderObject& box, std::string_view fallback) {
    switch (box.generated_box()) {
        case RenderObject::GeneratedBox::Before:
            return "::before";
        case RenderObject::GeneratedBox::After:
            return "::after";
        case RenderObject::GeneratedBox::BeforeText:
            return "::before text";
        case RenderObject::GeneratedBox::AfterText:
            return "::after text";
        case RenderObject::GeneratedBox::None:
        default:
            return std::string(fallback);
    }
}

// `<tag> id='...' class='...'`, each attribute only when the element has it.
// A box without an element is `<::before>`, or `<` + `unnamed` + `>`.
inline std::string describe_box_identity(const RenderObject& box, std::string_view unnamed = "anonymous") {
    const auto* element = dynamic_cast<const DOM::Element*>(box.get_dom_node());
    if (!element) {
        return "<" + unnamed_box_label(box, unnamed) + ">";
    }
    std::string out = "<" + std::string(element->get_tag_name()) + ">";
    if (const auto* id = element->find_attribute("id")) {
        out += " id='" + std::string(*id) + "'";
    }
    if (const auto* classes = element->find_attribute("class")) {
        out += " class='" + std::string(*classes) + "'";
    }
    return out;
}

}  // namespace Hummingbird::Layout::Debug
