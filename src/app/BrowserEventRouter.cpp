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
    if (chrome_.handle_key_down(event)) return;
    if (const auto tab = app_.active_tab_id()) {
        keys_down_on_pages_[event.key.key] = *tab;
    }
    (void)document_.handle_key_down(event);
}

void BrowserEventRouter::handle_key_up(const InputEvent& event) {
    const auto pressed = keys_down_on_pages_.find(event.key.key);
    if (pressed == keys_down_on_pages_.end()) return;
    const bool same_tab = app_.active_tab_id() == pressed->second;
    keys_down_on_pages_.erase(pressed);
    if (same_tab) {
        (void)document_.handle_key_up(event);
    }
}

}  // namespace Hummingbird::App
