#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace Hummingbird::DOM {
class Element;
class Node;
}  // namespace Hummingbird::DOM

// What HTML says about form controls, independent of how they are laid out or
// painted: which form a control belongs to, whether it is disabled, which
// controls are buttons, which option of a select is chosen. One place, because
// submission, activation and the script surface all have to give the same
// answers (T-FORM-DATA-SET-1).
namespace Hummingbird::Engine::Forms {

// The state of an <input>'s `type` attribute, lower-cased; "text" when the
// attribute is missing or empty. An unknown value is returned as written
// (lower-cased): every caller compares against the types it knows, and an
// unknown type then behaves as a text field, which is what HTML specifies.
std::string input_type(const DOM::Element& input);

// <input type=checkbox|radio>.
bool is_checkbox(const DOM::Element& element);
bool is_radio(const DOM::Element& element);
bool is_checkable(const DOM::Element& element);

// HTML "submit button": <button> whose type is submit (which is also the
// missing-value and invalid-value default, so `<button type="foo">` submits),
// and <input type=submit>. <input type=image> is a submit button in HTML too;
// it is not one here yet because nothing carries the click coordinates it
// submits (T-FORM-IMAGE-BUTTON-1).
bool is_submit_button(const DOM::Element& element);
// HTML "button": any <button>, and <input type=submit|reset|button|image>.
// A button is in the form data set only when it is the submitter.
bool is_button(const DOM::Element& element);

// HTML "disabled" for a form control: its own `disabled` attribute, or an
// ancestor <fieldset disabled> unless the control sits in that fieldset's
// first <legend> child.
bool is_disabled(const DOM::Element& control);

// HTML "form owner": the form named by a non-empty `form=` attribute (none
// when no form has that id), else the nearest ancestor <form>. `document` is
// the tree the `form=` id is looked up in.
const DOM::Element* form_owner(const DOM::Node* document, const DOM::Element& control);

// The submittable elements (button, input, select, textarea) whose form owner
// is `form`, in tree order over the whole document: a control associated by
// `form=` takes its place where it stands in the document, not after the
// form's descendants.
std::vector<const DOM::Element*> form_controls(const DOM::Node* document, const DOM::Element& form);

// Is this checkbox or radio ticked? Its checkedness STATE (DOM::Element::
// checkedness), which follows the `checked` attribute only until the user or
// a script changes it. False for anything that is not a checkbox or radio.
bool is_checked(const DOM::Element& element);

// Sets a checkbox's or radio's checkedness. Checking a radio unchecks every
// other radio of its group (HTML 4.10.5.1.16: same form owner, or none for
// all of them, and the same non-empty name, in the same tree). Returns true
// when any element's checkedness changed.
bool set_checkedness(DOM::Element& control, bool checked);
// The checked radio of `radio`'s group other than `radio` itself, if any.
DOM::Element* checked_radio_in_group(DOM::Element& radio);

// HTML "labeled control" of a <label>: the element whose id its `for`
// attribute names, when that element is labelable (and nothing when it is
// not, or no element has the id); without `for`, the label's first labelable
// descendant in tree order. Labelable: button, input (not hidden), select,
// textarea, meter, output, progress.
DOM::Element* labeled_control(DOM::Element& label);

// The element whose activation behaviour a click on `target` runs (DOM
// "activation target"): `target` itself or its nearest ancestor that has one:
// a link, a button, an input that is not hidden, a select, a textarea, a
// label. A click on an <img> inside a <label> therefore activates the label;
// a click on a link or a field inside a label activates that and NOT the
// label, which is how a label avoids toggling its checkbox twice.
DOM::Element* activation_target(DOM::Node* target);

// The options of a <select> in tree order (direct children and children of
// its <optgroup>s), and the ones whose selectedness is true. Selectedness is
// derived from the `selected` attributes as HTML's "selectedness setting
// algorithm" leaves it for a freshly parsed select: with `multiple`, every
// option carrying the attribute; without it, the LAST one carrying it, and
// when none does, the first option that is not disabled.
std::vector<const DOM::Element*> select_options(const DOM::Element& select);
std::vector<const DOM::Element*> selected_options(const DOM::Element& select);
// An option is disabled by its own attribute or by its <optgroup>'s.
bool is_option_disabled(const DOM::Element& option);
// HTML option "value": the `value` attribute, else the option's text with
// ASCII whitespace stripped and collapsed.
std::string option_value(const DOM::Element& option);

}  // namespace Hummingbird::Engine::Forms
