#pragma once

#include <functional>
#include <string_view>

namespace Hummingbird::DOM {
class Element;
class Node;
}  // namespace Hummingbird::DOM

// What a click DOES to a form control, as DOM and HTML order it (DOM 2.9
// "dispatch", HTML 4.10.5.5 and 4.10.4):
//
//   1. legacy-pre-activation: a checkbox flips, a radio becomes checked,
//      BEFORE the click event is dispatched, so listeners see the new state;
//   2. the click event is dispatched;
//   3. cancelled (preventDefault): legacy-canceled-activation puts the old
//      state back. Otherwise the activation behaviour runs: a checkbox or
//      radio whose state changed fires `input` then `change`; a label fires a
//      click at its labeled control, which runs these three steps again for
//      that control.
//
// It lives here, below the script layer, because a page without a line of
// script must still tick its boxes: this used to be done inside the script
// controller, for checkboxes only, and only when the click landed on the
// checkbox itself. DuckDuckGo's bot-check tiles are checkboxes hidden with
// `display: none` inside their labels; nothing could tick them.
namespace Hummingbird::Engine::Forms {

class ClickActivation {
public:
    // Dispatches a DOM event at `target`; returns true when a listener
    // cancelled it. May be empty (no script engine): events are then not
    // fired and nothing is ever cancelled.
    using Dispatch = std::function<bool(DOM::Element& target, std::string_view type, bool bubbles, bool cancelable)>;

    // Step 1, for a click whose target is `click_target`. Call before the
    // click event is dispatched.
    explicit ClickActivation(DOM::Node* click_target);

    // Step 3. `cancelled`: the click event's default was prevented. Returns
    // true when some control's checkedness is different from before step 1,
    // i.e. when the document needs restyling.
    bool finish(bool cancelled, const Dispatch& dispatch);

    // The element whose activation behaviour runs, or nullptr.
    DOM::Element* target() const { return target_; }
    // After finish(): the control a label handed the click on to (the element
    // to focus), or the activated control itself; nullptr when there is none
    // or the click was cancelled.
    DOM::Element* activated_control() const { return activated_control_; }

    // A whole synthetic click at `control` (steps 1-3 with the event
    // dispatched through `dispatch`): what a label does to its control and
    // what the Space key does to a focused checkbox. Returns as finish().
    static bool click(DOM::Element& control, const Dispatch& dispatch);

private:
    enum class Kind { None, Checkbox, Radio, Label };

    DOM::Element* target_ = nullptr;
    DOM::Element* activated_control_ = nullptr;
    Kind kind_ = Kind::None;
    bool was_checked_ = false;
    DOM::Element* previously_checked_radio_ = nullptr;
};

}  // namespace Hummingbird::Engine::Forms
