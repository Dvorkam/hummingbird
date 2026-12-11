#pragma once

#include <string>
#include <string_view>

namespace Hummingbird::DOM {
class Element;
}

namespace Hummingbird::Engine {

bool is_input_element(const DOM::Element* element);
bool is_textarea_element(const DOM::Element* element);
// <input> or <textarea>: the controls the engine paints as a native overlay.
bool is_text_control_element(const DOM::Element* element);
bool is_button_element(const DOM::Element* element);
bool is_interactive_control_element(const DOM::Element* element);
bool is_editable_input_element(const DOM::Element* element);
// A control that can hold keyboard focus: an editable text control, or a
// checkbox or radio that is not disabled (Space toggles it, Enter submits its
// form). Buttons and links are not focusable yet.
bool is_focusable_control_element(const DOM::Element* element);
bool is_autofocus_input_element(const DOM::Element* element);
std::string input_value(const DOM::Element& element);
std::string describe_input_target(const DOM::Element* element);
void set_input_value(DOM::Element& element, std::string_view value);

}  // namespace Hummingbird::Engine
