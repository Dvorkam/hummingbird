#include "engine/forms/FormActivation.h"

#include "core/dom/Element.h"
#include "core/dom/Node.h"
#include "engine/forms/FormControls.h"
#include "html/HtmlTagNames.h"

namespace Hummingbird::Engine::Forms {

ClickActivation::ClickActivation(DOM::Node* click_target) : target_(activation_target(click_target)) {
    // A disabled control has no activation behaviour (HTML 4.10.18.5).
    if (!target_ || is_disabled(*target_)) {
        target_ = nullptr;
        return;
    }
    if (is_checkbox(*target_)) {
        kind_ = Kind::Checkbox;
        was_checked_ = target_->checkedness();
        target_->set_checkedness(!was_checked_);
    } else if (is_radio(*target_)) {
        kind_ = Kind::Radio;
        was_checked_ = target_->checkedness();
        previously_checked_radio_ = checked_radio_in_group(*target_);
        set_checkedness(*target_, true);
    } else if (target_->get_tag_name() == Hummingbird::Html::TagNames::Label) {
        kind_ = Kind::Label;
    }
}

bool ClickActivation::finish(bool cancelled, const Dispatch& dispatch) {
    if (!target_ || kind_ == Kind::None) {
        return false;
    }
    if (kind_ == Kind::Label) {
        if (cancelled) {
            return false;
        }
        DOM::Element* control = labeled_control(*target_);
        if (!control || is_disabled(*control)) {
            return false;
        }
        activated_control_ = control;
        return click(*control, dispatch);
    }

    if (cancelled) {
        // legacy-canceled-activation: as if the click had never happened.
        if (kind_ == Kind::Checkbox) {
            target_->set_checkedness(was_checked_);
        } else if (previously_checked_radio_) {
            set_checkedness(*previously_checked_radio_, true);
        } else {
            target_->set_checkedness(was_checked_);
        }
        return false;
    }

    activated_control_ = target_;
    // Clicking the radio that is already chosen changes nothing and fires
    // nothing, as in every browser.
    const bool changed = kind_ == Kind::Checkbox || !was_checked_;
    if (changed && dispatch) {
        dispatch(*target_, "input", /*bubbles*/ true, /*cancelable*/ false);
        dispatch(*target_, "change", /*bubbles*/ true, /*cancelable*/ false);
    }
    return changed;
}

bool ClickActivation::click(DOM::Element& control, const Dispatch& dispatch) {
    ClickActivation activation(&control);
    const bool cancelled = dispatch ? dispatch(control, "click", /*bubbles*/ true, /*cancelable*/ true) : false;
    return activation.finish(cancelled, dispatch);
}

}  // namespace Hummingbird::Engine::Forms
