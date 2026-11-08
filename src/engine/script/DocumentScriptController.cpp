#include "engine/script/DocumentScriptController.h"

#include <optional>
#include <utility>

#include "core/ArenaAllocator.h"
#include "core/dom/Element.h"
#include "core/dom/Node.h"
#include "core/utils/Log.h"
#include "engine/document/DocumentInputUtils.h"
#include "engine/document/HitTestUtils.h"
#include "html/HtmlTagNames.h"
#include "layout/RenderObject.h"
#include "layout/geometry/GeometryUtils.h"
#include "layout/geometry/PositioningUtils.h"

namespace Hummingbird::Engine {

namespace {
// RAII: brackets one script dispatch. Nested dispatches (a host callback that
// re-enters the controller) share the outer dispatch's mutation epoch, so the
// inner bind_host's reset does not wipe the outer's accumulated mutated flag
// and only the outermost dispatch consumes it (T-DISPATCH-REENTRANT-1, 7.7.1).
class DispatchScope {
public:
    explicit DispatchScope(DocumentScriptHost& host) : host_(host) { host_.begin_dispatch(); }
    ~DispatchScope() { host_.end_dispatch(); }
    DispatchScope(const DispatchScope&) = delete;
    DispatchScope& operator=(const DispatchScope&) = delete;

private:
    DocumentScriptHost& host_;
};

std::optional<std::string> resolve_onclick_handler(const DOM::Node* node) {
    const DOM::Node* current = node;
    while (current) {
        auto* element = dynamic_cast<const DOM::Element*>(current);
        if (element) {
            const auto* handler = element->find_attribute("onclick");
            if (handler && !handler->empty()) {
                return *handler;
            }
        }
        current = current->get_parent();
    }
    return std::nullopt;
}

const DOM::Element* find_body_element(const DOM::Node* node) {
    if (!node) return nullptr;
    if (auto* element = dynamic_cast<const DOM::Element*>(node)) {
        if (element->get_tag_name() == Hummingbird::Html::TagNames::Body) {
            return element;
        }
    }
    for (const auto& child : node->get_children()) {
        if (auto* match = find_body_element(child.get())) {
            return match;
        }
    }
    return nullptr;
}

std::optional<std::string> resolve_onload_handler(const DOM::Node* node) {
    const DOM::Element* body = find_body_element(node);
    if (!body) {
        return std::nullopt;
    }
    const auto* handler = body->find_attribute("onload");
    if (!handler || handler->empty()) {
        return std::nullopt;
    }
    return *handler;
}
}  // namespace

DocumentScriptController::DocumentScriptController(ScriptEnginePtr engine) : script_engine_(std::move(engine)) {}

void DocumentScriptController::set_render_tree(Layout::RenderObject* root) {
    script_host_.set_render_tree(root);
}

void DocumentScriptController::set_viewport_scroll_sink(std::function<void(Layout::Point)> sink) {
    script_host_.set_viewport_scroll_sink(std::move(sink));
}

void DocumentScriptController::set_focus_sink(std::function<void(DOM::Element*, bool)> sink) {
    script_host_.set_focus_sink(std::move(sink));
}

void DocumentScriptController::set_cookie_accessors(std::function<std::string()> reader,
                                                    std::function<void(std::string_view)> writer) {
    script_host_.set_cookie_accessors(std::move(reader), std::move(writer));
}

void DocumentScriptController::set_storage_accessor(std::function<Core::StorageArea*()> accessor) {
    script_host_.set_storage_accessor(std::move(accessor));
}

void DocumentScriptController::set_session_storage_accessor(std::function<Core::StorageArea*()> accessor) {
    script_host_.set_session_storage_accessor(std::move(accessor));
}

void DocumentScriptController::set_location(std::string_view url) {
    if (script_engine_) {
        script_engine_->set_location(url);
    }
}

DocumentScriptController::ScriptDispatchResult DocumentScriptController::navigate_fragment(DOM::Node* dom_root,
                                                                                           Core::ArenaAllocator* arena,
                                                                                           std::string_view url) {
    DispatchScope scope(script_host_);
    // Bind the host so a hashchange listener's DOM mutations are captured.
    if (!bind_host(dom_root, arena) || !script_engine_) {
        return {};
    }
    const bool hash_changed = script_engine_->navigate_fragment(url);
    return {hash_changed, script_host_.consume_mutations(), false};
}

bool DocumentScriptController::scroll_fragment_into_view(DOM::Node* dom_root, Core::ArenaAllocator* arena,
                                                         std::string_view fragment) {
    if (fragment.empty()) return false;
    if (!bind_host(dom_root, arena)) return false;
    auto* target = script_host_.get_element_by_id(fragment);
    if (!target) return false;
    script_host_.scroll_into_view(target);
    return true;
}

// Story 10.2.2. The scroll event is throttled to one per frame per container,
// and this is where that is enforced — by DIFFING positions once a frame rather
// than by counting events at each place a scroll can originate.
//
// That choice is deliberate. Scrolling has several sources (the wheel, a script
// write, scrollIntoView, a fragment link, a reflow that re-clamps an offset),
// and a per-source notification would have to be added to each of them and kept
// in step forever. A diff catches all of them by construction and cannot fire
// twice for one frame no matter how many of them ran.
//
// Positions are keyed by DOM node, not by render object: the render tree is
// rebuilt wholesale on mutation, so box pointers do not survive between frames
// while the nodes they came from do.
DocumentScriptController::ScrollDiff DocumentScriptController::diff_scroll_positions(
    const Layout::RenderObject* render_tree) const {
    ScrollDiff diff;
    std::function<void(const Layout::RenderObject*, bool)> visit = [&](const Layout::RenderObject* box, bool is_root) {
        if (!box) return;
        if (is_root || box->is_scroll_container()) {
            // The page reports as a null target; a pane reports as its element.
            DOM::Node* node = is_root ? nullptr : const_cast<DOM::Node*>(box->get_dom_node());
            if (is_root || node) {
                const Layout::Point position = box->scroll_offset();
                const DOM::Node* key = node;
                diff.positions[key] = position;
                const auto previous = last_scroll_positions_.find(key);
                const bool changed = previous == last_scroll_positions_.end()
                                         ? (position.x != 0.0f || position.y != 0.0f)
                                         : (previous->second.x != position.x || previous->second.y != position.y);
                if (changed) {
                    diff.moved.push_back({node, position});
                }
            }
        }
        for (const auto& child : box->get_children()) {
            visit(child.get(), false);
        }
    };
    visit(render_tree, true);
    return diff;
}

DocumentScriptController::ScriptDispatchResult DocumentScriptController::dispatch_scroll_events(
    DOM::Node* dom_root, Core::ArenaAllocator* arena, Layout::RenderObject* render_tree) {
    if (!render_tree || !script_engine_) {
        return {};
    }

    // Collect first, dispatch second. A listener may mutate the DOM and force a
    // render-tree rebuild, which would invalidate a walk still in progress.
    auto diff = diff_scroll_positions(render_tree);

    // Record BEFORE dispatching: a listener that scrolls something else must
    // fire on the NEXT frame, not recursively on this one.
    last_scroll_positions_ = std::move(diff.positions);
    if (diff.moved.empty()) {
        return {};
    }

    DispatchScope scope(script_host_);
    if (!bind_host(dom_root, arena)) {
        return {};
    }
    for (const auto& entry : diff.moved) {
        script_engine_->dispatch_scroll_event(entry.target);
    }
    return {true, script_host_.consume_mutations(), false};
}

// The same guard as the flush, so the answer is exactly "the next flush would
// fire": without a script engine the flush fires nothing, so nothing is
// unflushed. Read-only by construction (const): it can be called any number of
// times between flushes without changing which events the next one fires.
bool DocumentScriptController::has_unflushed_scroll(const Layout::RenderObject* render_tree) const {
    if (!render_tree || !script_engine_) {
        return false;
    }
    return !diff_scroll_positions(render_tree).moved.empty();
}

void DocumentScriptController::clear() {
    // Drop cached node wrappers before the host forgets the document: their
    // opaque pointers become dangling once the DOM arena is reset on navigation.
    if (script_engine_) {
        script_engine_->reset_bindings();
    }
    script_host_.clear();
    // DOM pointers are document-local keys. Keeping them across navigation can
    // both synthesize a page-scroll event for the next document and alias a new
    // pane whose arena allocation happens to reuse an old address.
    last_scroll_positions_.clear();
}

bool DocumentScriptController::run_scripts(const std::vector<ScriptSource>& scripts, DOM::Node* dom_root,
                                           Core::ArenaAllocator* arena) {
    if (!script_engine_) {
        return false;
    }
    if (scripts.empty()) {
        return false;
    }
    DispatchScope scope(script_host_);
    if (!bind_host(dom_root, arena)) {
        return false;
    }

    for (const auto& script : scripts) {
        if (script.text.empty()) {
            continue;
        }
        auto result = script_engine_->eval(script.text, script.context_name);
        if (!result.ok) {
            HB_LOG_WARN("[script] eval failed (" << script.context_name << "): " << result.error);
        }
    }

    return script_host_.consume_mutations();
}

DocumentScriptController::ScriptDispatchResult DocumentScriptController::dispatch_click(
    DOM::Node* dom_root, Core::ArenaAllocator* arena, const Layout::RenderObject* render_tree,
    const Layout::Rect& viewport, const Layout::Point& point, float scroll_y, int click_count) {
    DispatchScope scope(script_host_);
    if (!bind_host(dom_root, arena)) {
        return {};
    }

    // The event target is the topmost DOM node under the cursor.
    auto target = HitTest::hit_test_z_order<DOM::Node*>(
        render_tree, point, viewport,
        [](const Layout::RenderObject& node, const Layout::Rect&) -> std::optional<DOM::Node*> {
            if (const auto* dom = node.get_dom_node()) {
                return const_cast<DOM::Node*>(dom);
            }
            return std::nullopt;
        });

    bool default_prevented = false;
    if (target && script_engine_) {
        // Checkbox pre-click activation: flip checkedness before the click event
        // fires, so listeners observe the post-toggle state (matches real UAs).
        // If the click is cancelled, the toggle is reverted below.
        bool is_checkbox = is_checkbox_input_element(dynamic_cast<DOM::Element*>(*target));
        bool checked_before_click = is_checkbox && script_host_.get_checked(*target);
        if (is_checkbox) {
            script_host_.set_checked(*target, !checked_before_click);
        }

        // A real DOM click (bubbling, cancelable): addEventListener('click') runs
        // through the full capture/target/bubble pipeline; preventDefault cancels
        // the default action (link navigation, handled by the caller).
        if (!script_engine_->dispatch_dom_event(*target, ScriptDomEvent{"click", true, true, "", ""})) {
            default_prevented = true;
        }
        if (click_count >= 2) {
            script_engine_->dispatch_dom_event(*target, ScriptDomEvent{"dblclick", true, true, "", ""});
        }

        if (is_checkbox) {
            if (default_prevented) {
                script_host_.set_checked(*target, checked_before_click);
            } else {
                script_engine_->dispatch_dom_event(*target, ScriptDomEvent{"input", true, false, "", ""});
                script_engine_->dispatch_dom_event(*target, ScriptDomEvent{"change", true, false, "", ""});
            }
        }
    }

    // Legacy inline onclick="" attribute handler (walks ancestors for the nearest).
    bool handled = false;
    auto handler = HitTest::hit_test_z_order<std::string>(render_tree, point, viewport,
                                                          [&](const Layout::RenderObject& node, const Layout::Rect&) {
                                                              return resolve_onclick_handler(node.get_dom_node());
                                                          });
    if (handler && script_engine_) {
        std::string wrapped = "(function(){";
        wrapped.append(*handler);
        wrapped.append("})();");
        auto result = script_engine_->eval(wrapped, "onclick");
        if (!result.ok) {
            HB_LOG_WARN("[script] onclick eval failed: " << result.error);
        }
        handled = true;
    }

    return {handled, script_host_.consume_mutations(), default_prevented};
}

DocumentScriptController::ScriptDispatchResult DocumentScriptController::dispatch_load(DOM::Node* dom_root,
                                                                                       Core::ArenaAllocator* arena) {
    auto handler = resolve_onload_handler(dom_root);
    if (!handler) {
        return {};
    }

    std::string wrapped = "(function(){";
    wrapped.append(*handler);
    wrapped.append("})();");
    return eval_inline_script(dom_root, arena, wrapped, "onload");
}

DocumentScriptController::ScriptDispatchResult DocumentScriptController::dispatch_dom_event(
    DOM::Node* dom_root, Core::ArenaAllocator* arena, DOM::Node* target, const ScriptDomEvent& event) {
    DispatchScope scope(script_host_);
    if (!target || !bind_host(dom_root, arena) || !script_engine_) {
        return {};
    }
    const bool not_prevented = script_engine_->dispatch_dom_event(target, event);
    return {true, script_host_.consume_mutations(), !not_prevented};
}

DocumentScriptController::ScriptDispatchResult DocumentScriptController::run_timers(DOM::Node* dom_root,
                                                                                    Core::ArenaAllocator* arena,
                                                                                    double now_ms) {
    if (!script_engine_ || !script_engine_->has_pending_timers()) {
        return {};
    }
    DispatchScope scope(script_host_);
    if (!bind_host(dom_root, arena)) {
        return {};
    }
    const bool fired = script_engine_->run_due_timers(now_ms);
    return {fired, script_host_.consume_mutations()};
}

bool DocumentScriptController::has_pending_timers() const {
    return script_engine_ && script_engine_->has_pending_timers();
}

DocumentScriptController::ScriptDispatchResult DocumentScriptController::run_animation_frames(
    DOM::Node* dom_root, Core::ArenaAllocator* arena, double now_ms) {
    if (!script_engine_ || !script_engine_->has_pending_animation_frames()) {
        return {};
    }
    DispatchScope scope(script_host_);
    if (!bind_host(dom_root, arena)) {
        return {};
    }
    const bool fired = script_engine_->run_animation_frames(now_ms);
    return {fired, script_host_.consume_mutations()};
}

bool DocumentScriptController::has_pending_animation_frames() const {
    return script_engine_ && script_engine_->has_pending_animation_frames();
}

std::optional<std::string> DocumentScriptController::consume_location_change() {
    return script_engine_ ? script_engine_->consume_location_change() : std::nullopt;
}

std::optional<IScriptEngine::HistoryChange> DocumentScriptController::consume_history_change() {
    return script_engine_ ? script_engine_->consume_history_change() : std::nullopt;
}

std::optional<int> DocumentScriptController::consume_history_delta() {
    return script_engine_ ? script_engine_->consume_history_delta() : std::nullopt;
}

void DocumentScriptController::set_history_length(size_t length) {
    if (script_engine_) script_engine_->set_history_length(length);
}

DocumentScriptController::ScriptDispatchResult DocumentScriptController::apply_popstate(DOM::Node* dom_root,
                                                                                        Core::ArenaAllocator* arena,
                                                                                        std::string_view url,
                                                                                        std::string_view state) {
    DispatchScope scope(script_host_);
    // Bind the host so a popstate listener's DOM mutations are captured — the
    // whole point of the API is that the listener re-renders the view.
    if (!bind_host(dom_root, arena) || !script_engine_) {
        return {};
    }
    const bool dispatched = script_engine_->apply_popstate(url, state);
    return {dispatched, script_host_.consume_mutations(), false};
}

bool DocumentScriptController::bind_host(DOM::Node* dom_root, Core::ArenaAllocator* arena) {
    if (!script_engine_) {
        return false;
    }
    if (!dom_root) {
        return false;
    }
    script_host_.reset(dom_root, arena);
    script_engine_->bind_host(&script_host_);
    return true;
}

DocumentScriptController::ScriptDispatchResult DocumentScriptController::eval_inline_script(
    DOM::Node* dom_root, Core::ArenaAllocator* arena, std::string_view script, std::string_view context_name) {
    if (script.empty()) {
        return {};
    }
    DispatchScope scope(script_host_);
    if (!bind_host(dom_root, arena)) {
        return {};
    }

    auto result = script_engine_->eval(script, context_name);
    if (!result.ok) {
        HB_LOG_WARN("[script] eval failed: " << result.error);
    }
    return {true, script_host_.consume_mutations()};
}

void DocumentScriptController::set_fetch_sink(std::function<std::uint64_t(const ScriptFetchRequest&)> sink) {
    script_host_.set_fetch_sink(std::move(sink));
}

void DocumentScriptController::set_url_resolver(std::function<std::string(std::string_view)> resolver) {
    script_host_.set_url_resolver(std::move(resolver));
}

bool DocumentScriptController::settle_fetch(DOM::Node* dom_root, Core::ArenaAllocator* arena,
                                            const ScriptFetchResponse& response) {
    if (!script_engine_) return false;
    // A fetch continuation is a script dispatch like any other: bind the host so
    // its DOM mutations are captured, and bracket it so a nested dispatch shares
    // this one's mutation epoch (7.7.1).
    DispatchScope scope(script_host_);
    if (!bind_host(dom_root, arena)) return false;
    if (!script_engine_->settle_fetch(response)) return false;
    return script_host_.consume_mutations();
}

}  // namespace Hummingbird::Engine
