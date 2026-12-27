#pragma once

#include <map>

#include "core/platform_api/InputEvent.h"
#include "engine/tab/TabManager.h"

namespace Hummingbird::App {

class BrowserApp;
class ChromeEventRouter;
class DocumentEventRouter;
class RenderCoordinator;

// Routes platform input events: chrome (URL bar, tab strip, shortcuts) gets the
// first chance to consume an event; unconsumed events fall through to the document.
class BrowserEventRouter {
public:
    BrowserEventRouter(BrowserApp& app, ChromeEventRouter& chrome, DocumentEventRouter& document,
                       RenderCoordinator& render)
        : app_(app), chrome_(chrome), document_(document), render_(render) {}

    void handle_event(const InputEvent& event);

private:
    void handle_key_down(const InputEvent& event);
    void handle_key_up(const InputEvent& event);

    BrowserApp& app_;
    ChromeEventRouter& chrome_;
    DocumentEventRouter& document_;
    RenderCoordinator& render_;
    // The keys whose press a page was told of, with that page's tab. Only it hears of
    // the release. Asking who has the keyboard at release time would be wrong both
    // ways: Enter and Escape take it from the address bar while they are still down,
    // and a key held on the page may come up after the bar was clicked.
    std::map<Key, Hummingbird::Engine::TabId> keys_down_on_pages_;
};

}  // namespace Hummingbird::App
