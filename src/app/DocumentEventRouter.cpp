#include "app/DocumentEventRouter.h"

#include "app/BrowserApp.h"
#include "app/BrowserChrome.h"
#include "app/RenderCoordinator.h"
#include "core/platform_api/IWindow.h"
#include "core/platform_api/InputEvent.h"
#include "core/utils/Log.h"
#include "core/utils/Url.h"
#include "engine/forms/FormSubmission.h"
#include "engine/tab/Tab.h"

namespace Hummingbird::App {

bool DocumentEventRouter::handle_text_input(const Hummingbird::InputEvent& event) {
    if (app_.active_tab().handle_text_input(event.text.text)) {
        render_.set_controls_dirty();
        return true;
    }
    return false;
}

void DocumentEventRouter::rebuild_after_script_mutation() {
    if (!graphics_ || !window_) {
        return;
    }
    auto [win_w, win_h] = window_->get_size();
    const auto viewport = chrome_.content_viewport(win_w, win_h);
    if (app_.active_tab().refresh_styles_for_interaction(*graphics_, viewport)) {
        render_.set_document_and_controls_dirty();
    }
}

bool DocumentEventRouter::submit_or_navigate(const Hummingbird::Engine::FormSubmission& submission) {
    // Fire the DOM `submit` first; a listener may cancel the default navigation.
    auto submit = app_.active_tab().dispatch_submit(submission.form_element);
    if (submit.mutated) {
        rebuild_after_script_mutation();
    }
    if (submit.default_prevented) {
        return false;
    }
    app_.navigate_and_reflect_submission(submission);
    return true;
}

bool DocumentEventRouter::handle_key_down(const Hummingbird::InputEvent& event) {
    auto tab_result = app_.active_tab().handle_key_down(event);
    // A JS keydown listener may have mutated the DOM (e.g. TodoMVC's Enter-to-add).
    if (tab_result.mutated) {
        rebuild_after_script_mutation();
    }
    if (tab_result.submitted_form) {
        submit_or_navigate(*tab_result.submitted_form);
    }
    if (tab_result.needs_repaint) {
        render_.set_controls_dirty();
    }
    // Keyboard scrolling, for a key the document did not CLAIM. A focused text
    // field takes Home/End for its caret and a listener that called
    // `preventDefault()` takes anything, and both report `handled`; a listener
    // that merely changed the DOM has claimed nothing, which is why the rebuild
    // above comes first and the scroll still follows. The order every browser
    // resolves the conflict in.
    //
    // The wheel was the only way to move a long page until now, and on a
    // portal that runs to 40000px that is a great many notches; asked for by
    // name after the third such page in a row.
    if (!tab_result.handled && scroll_for_key(event)) {
        render_.set_document_dirty();
        return true;
    }
    return tab_result.handled || tab_result.mutated;
}

bool DocumentEventRouter::handle_key_up(const Hummingbird::InputEvent& event) {
    auto tab_result = app_.active_tab().handle_key_up(event);
    if (tab_result.mutated) {
        rebuild_after_script_mutation();
    }
    return tab_result.mutated;
}

void DocumentEventRouter::handle_mouse_down(const Hummingbird::InputEvent& event) {
    chrome_.url_bar().set_active(false, window_, nullptr);
    render_.set_chrome_dirty();

    if (!graphics_ || !window_) {
        return;
    }

    auto [win_w, win_h] = window_->get_size();
    const auto viewport = chrome_.content_viewport(win_w, win_h);
    Hummingbird::Layout::Point point{static_cast<float>(event.mouse_button.x),
                                     static_cast<float>(event.mouse_button.y)};
    HB_LOG_DEBUG("[input] mouse click at (" << point.x << "," << point.y << ") viewport=(" << viewport.x << ","
                                            << viewport.y << "," << viewport.width << "," << viewport.height << ")");
    auto& tab = app_.active_tab();
    // F1 debug mode: log the element under the cursor to the console instead of
    // cluttering the render (T-DEBUG-INSPECT-1).
    if (render_.debug_outlines()) {
        if (auto info = tab.inspect_at(point, viewport)) {
            HB_LOG_INFO("[inspect] " << *info);
        }
    }
    auto click_result = tab.dispatch_click(point, viewport, *graphics_, event.mouse_button.clicks);
    if (click_result.mutated) {
        render_.set_document_dirty();
    }
    bool interaction_changed = tab.set_control_interaction_at(point, viewport);
    bool was_focused = tab.has_focused_input();
    bool now_focused = tab.focus_input_at(point, viewport);
    HB_LOG_DEBUG("[input] focus probe was=" << was_focused << " now=" << now_focused);
    // URL bar deactivation stops platform text input. Re-enable it here whenever
    // a document input is focused, even if focus state did not transition.
    if (window_) {
        if (now_focused) {
            window_->start_text_input();
        } else {
            window_->stop_text_input();
        }
    }
    if (app_.tab_text_input_active() != now_focused || was_focused != now_focused) {
        app_.set_tab_text_input_active(now_focused);
        render_.set_controls_dirty();
    }
    if (interaction_changed || was_focused || now_focused) {
        if (tab.refresh_styles_for_interaction(*graphics_, viewport)) {
            render_.set_document_and_controls_dirty();
        }
    }
    if (now_focused) {
        return;
    }
    // A JS click listener that called preventDefault suppresses the default
    // action (link navigation / form submit).
    if (click_result.default_prevented) {
        return;
    }
    (void)handle_document_hit_navigation(point, viewport);
}

bool DocumentEventRouter::scroll_for_key(const Hummingbird::InputEvent& event) {
    auto [win_w, win_h] = window_->get_size();
    const auto viewport = chrome_.content_viewport(win_w, win_h);
    auto& tab = app_.active_tab();
    // A page keeps a strip of the previous screen in view so the reader does
    // not lose their place — the fraction every browser has settled on.
    const float page = viewport.height * 0.9f;
    // Through the page-scroll entry points and never `scroll_by` directly: a
    // pinned viewport (`overflow: hidden` on `html`) refuses them, as it does
    // the wheel, and a modal's backdrop stays put under PageDown.
    switch (event.key.key) {
        case Hummingbird::Key::Home:
            return tab.scroll_page_to(0.0f, viewport.height);
        case Hummingbird::Key::End:
            // Past any content; the clamp lands it on the last screen.
            return tab.scroll_page_to(tab.content_height(), viewport.height);
        case Hummingbird::Key::PageUp:
            return tab.scroll_page_by(page, viewport.height);
        case Hummingbird::Key::PageDown:
            return tab.scroll_page_by(-page, viewport.height);
        default:
            return false;
    }
}

void DocumentEventRouter::handle_mouse_wheel(const Hummingbird::InputEvent& event) {
    const float delta = static_cast<float>(event.wheel.dy) * 32.0f;

    auto [win_w, win_h] = window_->get_size();
    const auto viewport = chrome_.content_viewport(win_w, win_h);
    // Route to whatever is under the pointer rather than always to the document
    // (story 10.2.1.4). Window-space coordinates, exactly as clicks pass them —
    // the viewport rect carries the chrome offset, so subtracting it here would
    // correct for it twice.
    const Hummingbird::Layout::Point point{static_cast<float>(event.wheel.x), static_cast<float>(event.wheel.y)};
    app_.active_tab().scroll_at(point, delta, viewport);

    render_.set_document_dirty();
}

bool DocumentEventRouter::handle_document_hit_navigation(const Hummingbird::Layout::Point& point,
                                                         const Hummingbird::Layout::Rect& viewport) {
    auto& tab = app_.active_tab();
    auto submit = tab.submit_form_at(point, viewport);
    if (submit) {
        HB_LOG_DEBUG("[input] submit hit method="
                     << (submit->method == Hummingbird::Engine::FormSubmitMethod::Post ? "POST" : "GET")
                     << " url=" << submit->url);
        submit_or_navigate(*submit);
        return true;
    }

    auto link = tab.hit_test_link(point, viewport);
    if (!link) {
        return false;
    }

    // A `javascript:` link never navigates (a real browser runs the script;
    // `javascript:void(0)` is a no-op). The click's JS handler already ran during
    // dispatch — clicking here must not fetch the bogus URL. hn.js's collapse
    // toggle is exactly this: `<a href="javascript:void(0)">`.
    if (Core::is_javascript_url(*link)) {
        return true;
    }

    // A fragment-only change within the current document (e.g. TodoMVC's
    // #/active filter): fire hashchange in place instead of reloading (7.2.5).
    const std::string_view current = tab.requested_url();
    if (Core::url_without_fragment(*link) == Core::url_without_fragment(current)) {
        if (Core::url_fragment(*link) == Core::url_fragment(current)) {
            // Same document, same fragment: a real browser no-ops (no reload,
            // no hashchange refire).
            return true;
        }
        auto result = tab.navigate_fragment(*link, *graphics_, viewport);
        chrome_.url_bar().set_text(*link);
        render_.set_chrome_dirty();
        if (result.mutated) {
            render_.set_document_dirty();
        }
        return true;
    }

    // A link click: the loaded document is the initiator, which is what lets
    // SameSite treat a cross-site link as cross-site.
    app_.navigate_and_reflect_url(*link, Hummingbird::Engine::NavigationSource::Document);
    return true;
}

}  // namespace Hummingbird::App
