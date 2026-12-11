#pragma once

#include <optional>
#include <string_view>

#include "engine/forms/FormSubmission.h"

namespace Hummingbird::DOM {
class Element;
class Node;
}  // namespace Hummingbird::DOM

namespace Hummingbird::Engine {

// Builds the request a form submission makes (HTML 4.10.21.3 "form submission
// algorithm" and 4.10.21.4 "constructing the entry list"), as
// application/x-www-form-urlencoded.
//
// `trigger` is what the user acted on. A submit button (HTML's definition:
// Forms::is_submit_button) is the SUBMITTER: its name and value join the
// data set and its formaction/formmethod apply. Any other control means
// implicit submission (Enter in a field), where the form's default button
// stands in as the submitter. Returns nothing when there is no form to
// submit, when the submitter is disabled, or when implicit submission is not
// allowed for this form.
//
// The data set, in tree order over the form's controls including those
// associated by `form=`: no disabled control, no button but the submitter,
// no unchecked checkbox or radio (a checked one sends its value, "on" when
// it has none), the selected enabled options of a select, nothing without a
// name.
std::optional<FormSubmission> build_form_submission_from_dom(const DOM::Node* dom_tree, const DOM::Element& trigger,
                                                             std::string_view base_url);

}  // namespace Hummingbird::Engine
