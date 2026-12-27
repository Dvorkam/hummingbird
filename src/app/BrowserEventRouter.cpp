#include "app/BrowserEventRouter.h"

#include "app/BrowserApp.h"
#include "app/ChromeEventRouter.h"
#include "app/DocumentEventRouter.h"
#include "app/RenderCoordinator.h"

namespace Hummingbird::App {

void BrowserEventRouter::handle_event(const InputEvent& event) {
    switch (event.type) {
        case EventType::Quit:
            app_.shutdown();
            return;
        case EventType::TextInput:
            if (!chrome_.handle_text_input(event)) {
                (void)document_.handle_text_input(event);
            }
            return;
        case EventType::KeyDown:
            handle_key_down(event);
            return;
        case EventType::KeyUp:
            handle_key_up(event);
            return;
        case EventType::MouseDown:
            if (!chrome_.handle_mouse_down(event)) {
                document_.handle_mouse_down(event);
            }
            return;
        case EventType::MouseWheel:
            document_.handle_mouse_wheel(event);
            return;
        case EventType::Resize:
            render_.invalidate_document_cache();
            return;
        default:
            return;
    }
}

void BrowserEventRouter::handle_key_down(const InputEvent& event) {
    const PhysicalKey key = physical_key(event);
    if (chrome_.handle_key_down(event)) {
        // A new press, so an older one of this key is over even if its release was lost.
        if (!event.key.repeat) keys_down_on_pages_.erase(key);
        return;
    }
    const auto tab = app_.active_tab_id();
    if (!tab) return;
    if (event.key.repeat) {
        // The repeats of a press go where the press went, or nowhere: Enter held in the
        // address bar must not submit a form of the page it opened.
        const auto pressed = keys_down_on_pages_.find(key);
        if (pressed == keys_down_on_pages_.end() || pressed->second != *tab) return;
    } else {
        keys_down_on_pages_[key] = *tab;
    }
    (void)document_.handle_key_down(event);
}

void BrowserEventRouter::handle_key_up(const InputEvent& event) {
    const auto pressed = keys_down_on_pages_.find(physical_key(event));
    if (pressed == keys_down_on_pages_.end()) return;
    const bool same_tab = app_.active_tab_id() == pressed->second;
    keys_down_on_pages_.erase(pressed);
    if (same_tab) {
        (void)document_.handle_key_up(event);
    }
}

BrowserEventRouter::PhysicalKey BrowserEventRouter::physical_key(const InputEvent& event) {
    return {event.key.scancode, event.key.scancode != 0 ? Key::Unknown : event.key.key};
}

}  // namespace Hummingbird::App
