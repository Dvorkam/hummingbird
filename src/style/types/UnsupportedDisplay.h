#pragma once

#include <string>
#include <string_view>

#include "core/dom/Element.h"
#include "core/utils/Log.h"
#include "core/utils/WarnOnce.h"
#include "html/HtmlAttributeNames.h"

namespace Hummingbird::Css {

// The warning for a `display` this engine cannot honour, in ONE place for the
// two sides that meet one:
//
//   * the CASCADE, for a value it does not parse at all (`flow-root`,
//     `contents`, `-ms-flexbox`): `StyleEngine`, which keeps such a declaration
//     out of the cascade and names the element it would have styled, and
//     `apply_display_value` for one that arrives through a `var()`;
//   * LAYOUT, for a value it parses but has no box of its own for yet (the
//     table-internal values until T-LAYOUT-DISPLAY-TABLE-FAMILY-1):
//     `TreeBuilder`'s display-to-box decision.
//
// An unrecognised `display` used to be dropped in SILENCE, leaving the element
// at whatever its tag defaults to — and a `<div>` defaults to `block`, which is
// the single most consequential wrong answer this engine can give. `display:
// contents` means the box does not exist at all and its children participate
// in the parent's formatting context; treating it as `block` is the opposite.
// `inline-flex`, `table` and `flow-root` were the same shape of mistake (the
// first two are values now; `flow-root` is still one).
//
// Unsupported PROPERTIES have warned since T-CSS-COMPAT-ALIAS-1; an
// unsupported VALUE of a supported property was invisible, which is worse,
// because the property looks handled. Chasing an 18px gap on seznam.cz cost
// several rounds partly because nothing anywhere said "there is a display here
// I do not understand". Keyed on value AND element, because "which box has it"
// is the half of the question a deduplicated value alone cannot answer.
//
// `what_happens` says what the engine does instead, which is the half of the
// line a reader acts on. One `WarnOnce` for both sides: a value is either
// unparsed or parsed, never both, so the two cannot collide on a key.
inline void warn_unsupported_display(std::string_view source, std::string_view value, const DOM::Element* element,
                                     std::string_view what_happens) {
    static Core::Utils::WarnOnce warned;
    std::string subject(value);
    if (element) {
        subject += " on <" + std::string(element->get_tag_name()) + ">";
        if (const auto* classes = element->find_attribute(Hummingbird::Html::AttributeNames::Class);
            classes && !classes->empty()) {
            subject += " class='" + std::string(*classes) + "'";
        }
    }
    if (warned.should_log(subject)) {
        HB_LOG_WARN("[" << source << "] Unsupported CSS display value, " << what_happens << ": " << subject);
    }
}

}  // namespace Hummingbird::Css
