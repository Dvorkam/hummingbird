#include "engine/document/DocumentPipeline.h"

#include <cstdlib>
#include <memory>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>

#include "core/dom/Element.h"
#include "core/dom/Node.h"
#include "core/platform_api/IGraphicsContext.h"
#include "core/platform_api/InputEvent.h"
#include "core/utils/Log.h"
#include "core/utils/Url.h"
#include "engine/document/DocumentDebugDump.h"
#include "engine/document/DocumentInputUtils.h"
#include "engine/document/DocumentInteraction.h"
#include "engine/document/DocumentModel.h"
#include "engine/document/DocumentRenderer.h"
#include "engine/document/DocumentResources.h"
#include "engine/document/DocumentScripting.h"
#include "engine/document/DocumentStyleCoordinator.h"
#include "engine/document/HitTestUtils.h"
#include "engine/forms/FormActivation.h"
#include "engine/forms/FormControls.h"
#include "engine/resources/ResourceStore.h"
#include "layout/RenderObject.h"

namespace Hummingbird::Engine {

namespace {
bool relayout_debug_enabled() {
    static const bool enabled = std::getenv("HB_DEBUG_LAYOUT_STATE") != nullptr;
    return enabled;
}

// Maps a platform key to its DOM `key`/`code` values (the subset the InputEvent
// Key enum carries). `key` reflects Shift for letters; `code` is layout-agnostic.
struct KeyFields {
    std::string key;
    std::string code;
};
KeyFields key_fields(const InputEvent& event) {
    const int value = static_cast<int>(event.key.key);
    if (value >= static_cast<int>(Key::A) && value <= static_cast<int>(Key::Z)) {
        const int index = value - static_cast<int>(Key::A);
        const char upper = static_cast<char>('A' + index);
        const char letter = event.mods.shift ? upper : static_cast<char>('a' + index);
        return {std::string(1, letter), std::string("Key") + upper};
    }
    if (value >= static_cast<int>(Key::Num0) && value <= static_cast<int>(Key::Num9)) {
        // `key` is the unshifted digit; the shifted symbol (Shift+1 → "!") is
        // keyboard-layout dependent and out of scope. `code` is layout-agnostic.
        const char digit = static_cast<char>('0' + (value - static_cast<int>(Key::Num0)));
        return {std::string(1, digit), std::string("Digit") + digit};
    }
    switch (event.key.key) {
        // Space and punctuation. `key` is the unshifted character; `code` uses the
        // UI Events KeyboardEvent code names (T-KEY-FIELDS-COVERAGE-1).
        case Key::Space:
            return {" ", "Space"};
        case Key::Minus:
            return {"-", "Minus"};
        case Key::Equals:
            return {"=", "Equal"};
        case Key::LeftBracket:
            return {"[", "BracketLeft"};
        case Key::RightBracket:
            return {"]", "BracketRight"};
        case Key::Backslash:
            return {"\\", "Backslash"};
        case Key::Semicolon:
            return {";", "Semicolon"};
        case Key::Quote:
            return {"'", "Quote"};
        case Key::Backquote:
            return {"`", "Backquote"};
        case Key::Comma:
            return {",", "Comma"};
        case Key::Period:
            return {".", "Period"};
        case Key::Slash:
            return {"/", "Slash"};
        case Key::Tab:
            return {"Tab", "Tab"};
        case Key::Enter:
            return {"Enter", "Enter"};
        case Key::Escape:
            return {"Escape", "Escape"};
        case Key::Backspace:
            return {"Backspace", "Backspace"};
        case Key::Delete:
            return {"Delete", "Delete"};
        case Key::Insert:
            return {"Insert", "Insert"};
        case Key::Home:
            return {"Home", "Home"};
        case Key::End:
            return {"End", "End"};
        case Key::PageUp:
            return {"PageUp", "PageUp"};
        case Key::PageDown:
            return {"PageDown", "PageDown"};
        case Key::Left:
            return {"ArrowLeft", "ArrowLeft"};
        case Key::Right:
            return {"ArrowRight", "ArrowRight"};
        case Key::F1:
            return {"F1", "F1"};
        default:
            return {"", ""};
    }
}
}  // namespace

DocumentPipeline::DocumentPipeline(ResourceStore* resource_store, IResourceProvider* resource_provider,
                                   IImageDecoder* image_decoder, std::unique_ptr<IScriptEngine> script_engine)
    : resource_store_(resource_store),
      resources_(std::make_unique<DocumentResources>(resource_store, resource_provider, image_decoder)),
      model_(std::make_unique<DocumentModel>()),
      interaction_(std::make_unique<DocumentInteraction>(*model_)),
      renderer_(std::make_unique<DocumentRenderer>(*model_, *interaction_)),
      style_coordinator_(std::make_unique<DocumentStyleCoordinator>(*model_, *resources_)),
      scripting_(std::make_unique<DocumentScripting>(std::move(script_engine))) {
    // Bridge JS focus()/blur() to the input controller's caret target (7.2.6) and
    // fire the same focus/blur (+ change) events a user-driven focus change does
    // (T-FOCUS-EVENTS-FROM-JS-1, 7.7.2). The sink runs while a JS call
    // (element.focus()) is on the stack, so fire_focus_transition dispatches
    // re-entrantly — safe because the controller's DispatchScope shares the outer
    // mutation epoch (7.7.1).
    scripting_->set_focus_sink([this](DOM::Element* element, bool focused) {
        DOM::Element* before = const_cast<DOM::Element*>(interaction_->input_controller().focused_element());
        interaction_->apply_script_focus(element, focused);
        DOM::Element* after = const_cast<DOM::Element*>(interaction_->input_controller().focused_element());
        if (before != after) {
            fire_focus_transition(before, after);
        }
    });
}

// Story 9.5.2. The per-document missing-API list was recorded and then read by
// nobody: `IScriptEngine::missing_apis()` had no caller in src/, and the list is
// cleared on every navigation, so the telemetry M12's scope is meant to be
// derived from was write-only. Emitting it here, next to the compatibility
// summary and at the same document-end moment, makes a triage run a matter of
// grepping one prefix.
//
// Unlike the compat summary this reports even a single occurrence: a page
// touching an unimplemented API ONCE is the whole signal, whereas that summary
// exists to collapse repeats.
std::vector<std::string> DocumentPipeline::missing_apis() const {
    return scripting_->missing_apis();
}

void DocumentPipeline::bind_resource_resolver(IGraphicsContext& graphics) const {
    graphics.set_resource_resolver(resource_store_);
}

void DocumentPipeline::flush_missing_api_telemetry() {
    const auto missing = missing_apis();
    if (missing.empty()) {
        return;
    }
    const std::string_view label = current_document_url_.empty() ? std::string_view{"<unknown document>"}
                                                                 : std::string_view{current_document_url_};
    std::string names;
    for (const auto& name : missing) {
        if (!names.empty()) names += ", ";
        names += name;
    }
    HB_LOG_WARN("[missing-api] " << label << ": " << missing.size() << " unimplemented API(s) touched: " << names);
}

DocumentPipeline::~DocumentPipeline() {
    flush_missing_api_telemetry();
    model_->flush_compatibility_warnings(current_document_url_);
}

void DocumentPipeline::sync_viewport_scroll(const Layout::Rect& viewport, const Layout::Point& offset) {
    auto* root = model_->render_tree();
    if (!root) {
        return;
    }
    root->set_visible_size_override(viewport.width, viewport.height);
    root->set_scroll_offset(offset);
}

Layout::Rect DocumentPipeline::viewport_scroll_extent(const Layout::Rect& viewport) {
    auto* root = model_->render_tree();
    if (!root) return {};
    root->set_visible_size_override(viewport.width, viewport.height);
    const auto range = root->scroll_range();
    return {0.0f, 0.0f, viewport.width + range.x, viewport.height + range.y};
}

void DocumentPipeline::set_viewport_scroll_offset(const Layout::Point& offset) {
    if (auto* root = model_->render_tree()) {
        root->set_scroll_offset(offset);
    }
}

// T-SCROLL-REBUILD-RESET-1. Story 10.2.1 moved scroll offsets ONTO the render
// objects, and the render tree is rebuilt wholesale on every DOM mutation, so a
// fresh tree starts unscrolled. The viewport was re-synced from the Tab
// afterwards (see sync_viewport_scroll); nothing did the same for panes, so any
// script that touched the DOM sent every scroll container back to the top.
//
// The failure is worse than a lost position: a scroll handler that updates
// something mutates the DOM, which resets the pane, which is another scroll,
// which fires the handler again — so it presents as jitter and an endlessly
// climbing event count rather than as a single jump.
//
// Keyed by DOM node because render objects do not survive the rebuild; the nodes
// they were built from do.
void DocumentPipeline::capture_scroll_offsets() {
    auto* root = model_->render_tree();
    if (!root) return;
    preserved_scroll_offsets_.clear();
    std::function<void(const Layout::RenderObject*)> visit = [&](const Layout::RenderObject* box) {
        if (!box) return;
        // The root is the viewport, whose position the Tab owns and re-applies.
        if (box != root && box->is_scroll_container()) {
            if (const auto* node = box->get_dom_node()) {
                const Layout::Point offset = box->scroll_offset();
                if (offset.x != 0.0f || offset.y != 0.0f) {
                    preserved_scroll_offsets_[node] = offset;
                }
            }
        }
        for (const auto& child : box->get_children()) {
            visit(child.get());
        }
    };
    visit(root);
}

void DocumentPipeline::restore_scroll_offsets() {
    if (preserved_scroll_offsets_.empty()) return;
    auto* root = model_->render_tree();
    if (!root) return;
    std::function<void(Layout::RenderObject*)> visit = [&](Layout::RenderObject* box) {
        if (!box) return;
        if (box != root && box->is_scroll_container()) {
            if (const auto* node = box->get_dom_node()) {
                if (const auto it = preserved_scroll_offsets_.find(node); it != preserved_scroll_offsets_.end()) {
                    // set_scroll_offset clamps, so a pane whose content SHRANK
                    // lands at its new maximum rather than past the end.
                    box->set_scroll_offset(it->second);
                }
            }
        }
        for (const auto& child : box->get_children()) {
            visit(child.get());
        }
    };
    visit(root);
}

void DocumentPipeline::invalidate_display_list() {
    renderer_->invalidate_display_list();
}

void DocumentPipeline::set_scroll_indicators_visible(bool visible) {
    renderer_->set_scroll_indicators_visible(visible);
}

bool DocumentPipeline::scroll_indicators_visible() const {
    return renderer_->scroll_indicators_visible();
}

Layout::RenderObject* DocumentPipeline::render_tree_for_scroll() {
    return model_->render_tree();
}

void DocumentPipeline::reset() {
    // Before scripting_->reset(), which clears the engine's per-document list.
    flush_missing_api_telemetry();
    model_->flush_compatibility_warnings(current_document_url_);
    current_document_url_.clear();
    // Scripting teardown must run while the DOM arena is still alive: it
    // destroys the host's detached nodes (whose storage lives in the arena)
    // and neutralizes JS wrappers before model_->reset() frees the arena.
    scripting_->reset();
    interaction_->reset();
    space_armed_control_ = nullptr;
    model_->reset();
    preserved_scroll_offsets_.clear();
    renderer_->reset();
}

bool DocumentPipeline::parse_html(std::string_view html) {
    // A NEW document starts at the top. Scroll positions belong to the document
    // that was scrolled, not to the pipeline — carrying them into the next parse
    // would restore a previous page's offsets onto whatever happened to reuse
    // the same node addresses (T-SCROLL-REBUILD-RESET-1).
    preserved_scroll_offsets_.clear();
    if (auto* dump = DebugDump::active()) {
        dump->write_document(html);
    }
    auto result = model_->parse_html(html);
    if (!result.ok && result.arena_failed) {
        reset();
    }
    return result.ok;
}

bool DocumentPipeline::run_scripts(const ExternalScriptLookup& external_lookup) {
    return scripting_->run_document_scripts(*model_, external_lookup);
}

std::vector<std::string> DocumentPipeline::external_script_srcs() const {
    std::vector<std::string> srcs;
    for (const auto& script : model_->document_scripts()) {
        if (script.is_external()) {
            srcs.push_back(script.src);
        }
    }
    return srcs;
}

void DocumentPipeline::set_cookie_accessors(std::function<std::string()> reader,
                                            std::function<void(std::string_view)> writer) {
    scripting_->set_cookie_accessors(std::move(reader), std::move(writer));
}

void DocumentPipeline::set_viewport_scroll_sink(std::function<void(Layout::Point)> sink) {
    scripting_->set_viewport_scroll_sink(std::move(sink));
}

void DocumentPipeline::set_storage_accessor(std::function<Core::StorageArea*()> accessor) {
    scripting_->set_storage_accessor(std::move(accessor));
}

void DocumentPipeline::set_session_storage_accessor(std::function<Core::StorageArea*()> accessor) {
    scripting_->set_session_storage_accessor(std::move(accessor));
}

void DocumentPipeline::set_extension_style_blocks(const std::vector<std::string>& style_blocks) {
    style_coordinator_->set_extension_style_blocks(style_blocks);
}

// Fires one activation event (`input`, `change`, a label's click at its
// control) through the script layer for Forms::ClickActivation. Returns true
// when a listener cancelled it; `mutated` collects whether one changed the DOM.
bool DocumentPipeline::dispatch_activation_event(DOM::Element& target, std::string_view type, bool bubbles,
                                                 bool cancelable, bool& mutated) {
    const std::string name(type);
    const auto result = dispatch_element_event(&target, name.c_str(), bubbles, cancelable);
    mutated |= result.mutated;
    return result.default_prevented;
}

DocumentPipeline::ScriptDispatchResult DocumentPipeline::dispatch_click(const HitTestContext& context) {
    // The click's effect on form controls brackets the click EVENT (see
    // Forms::ClickActivation): tick before, un-tick if a listener cancels,
    // `input`/`change` or a label's hand-over after. Done here and not in the
    // script layer so a page without script still ticks its boxes.
    Forms::ClickActivation activation(
        HitTest::topmost_dom_node(model_->render_tree(), context.point, context.viewport));
    auto result =
        scripting_->dispatch_click(*model_, context.viewport, context.point, context.scroll_y, context.click_count);
    bool mutated = result.mutated;
    const bool checkedness_changed =
        activation.finish(result.default_prevented,
                          [this, &mutated](DOM::Element& target, std::string_view type, bool bubbles, bool cancelable) {
                              return dispatch_activation_event(target, type, bubbles, cancelable, mutated);
                          });
    // A changed checkedness restyles (`:checked`) and repaints exactly as a
    // DOM mutation does, so it is reported as one.
    return {result.handled, mutated || checkedness_changed, result.default_prevented};
}

DocumentPipeline::ScriptDispatchResult DocumentPipeline::dispatch_load() {
    auto result = scripting_->dispatch_load(*model_);
    return {result.handled, result.mutated};
}

void DocumentPipeline::mark_url_visited(std::string_view url) {
    if (!url.empty()) {
        visited_urls_.emplace(url);
    }
}

void DocumentPipeline::apply_styles_and_layout(IGraphicsContext& graphics, const Layout::Rect& viewport,
                                               std::string_view base_url) {
    bind_resource_resolver(graphics);
    current_document_url_ = base_url;
    if (auto* dump = DebugDump::active()) {
        dump->note_document_url(base_url);
    }
    const Css::MediaContext media{viewport.width, viewport.height};
    // Flag anchors whose target has been visited before styling, so `:visited`
    // and the vlink color resolve during this apply (T-HIST-1).
    model_->mark_visited_links(visited_urls_, base_url);
    // Before the tree is replaced: the boxes holding these offsets are about to
    // be destroyed (T-SCROLL-REBUILD-RESET-1).
    capture_scroll_offsets();
    if (!style_coordinator_->apply_styles_and_build(base_url, media)) {
        return;
    }

    update_image_resources(base_url);
    // One completed style+layout pass. The counter proves batching: a task that
    // makes N DOM mutations produces exactly one pass, not N (7.4.1).
    ++style_layout_passes_;
    relayout(graphics, viewport);
    // AFTER layout, so each pane's offset is clamped against the range its NEW
    // content actually has — restoring before layout would clamp against the
    // old one (T-SCROLL-REBUILD-RESET-1).
    restore_scroll_offsets();
    // AFTER layout, not after the render tree is built: the scroll-geometry
    // bindings read rects and scroll ranges, which are only meaningful once the
    // boxes have been sized and positioned (10.2.2).
    scripting_->set_render_tree(model_->render_tree());
}

bool DocumentPipeline::rebuild_and_layout(IGraphicsContext& graphics, const Layout::Rect& viewport,
                                          std::string_view base_url) {
    bind_resource_resolver(graphics);
    apply_styles_and_layout(graphics, viewport, base_url);
    return model_->has_render_tree();
}

bool DocumentPipeline::update_image_resources(std::string_view base_url) {
    return style_coordinator_->update_image_resources(base_url);
}

bool DocumentPipeline::replaced_content_resize_pending(IGraphicsContext& graphics) const {
    const auto* root = model_->render_tree();
    if (!root) {
        // No tree to compare against: assume yes rather than skip a build.
        return true;
    }
    const auto visit = [&graphics](const Layout::RenderObject& box, auto&& self) -> bool {
        if (box.intrinsic_size_changed(graphics)) {
            return true;
        }
        for (const auto& child : box.get_children()) {
            if (child && self(*child, self)) {
                return true;
            }
        }
        return false;
    };
    return visit(*root, visit);
}

bool DocumentPipeline::needs_restyle_for_viewport(const Layout::Rect& viewport) const {
    return model_->viewport_change_needs_restyle({viewport.width, viewport.height});
}

void DocumentPipeline::relayout(IGraphicsContext& graphics, const Layout::Rect& viewport) {
    bind_resource_resolver(graphics);
    renderer_->relayout(graphics, viewport);
    if (relayout_debug_enabled()) {
        HB_LOG_INFO("[layout-debug] relayout content_h=" << renderer_->content_height());
    }
}

void DocumentPipeline::paint(IGraphicsContext& graphics, const PaintContext& context) {
    bind_resource_resolver(graphics);
    renderer_->paint(graphics, context);
}

void DocumentPipeline::paint_controls(IGraphicsContext& graphics, const PaintContext& context,
                                      bool repaint_background) {
    bind_resource_resolver(graphics);
    renderer_->paint_controls(graphics, context, repaint_background);
}

std::optional<std::string> DocumentPipeline::hit_test_link(const HitTestContext& context) const {
    return interaction_->hit_test_link({context.point, context.viewport, context.base_url, context.scroll_y});
}

std::optional<std::string> DocumentPipeline::inspect_at(const HitTestContext& context) const {
    return interaction_->inspect_at({context.point, context.viewport, context.base_url, context.scroll_y});
}

std::optional<FormSubmission> DocumentPipeline::submit_form_at(const HitTestContext& context) const {
    return interaction_->submit_form_at({context.point, context.viewport, context.base_url, context.scroll_y});
}

bool DocumentPipeline::focus_input_at(const HitTestContext& context) {
    DOM::Element* before = const_cast<DOM::Element*>(interaction_->input_controller().focused_element());
    bool result = interaction_->focus_input_at(model_->render_tree(),
                                               {context.point, context.viewport, context.base_url, context.scroll_y});
    DOM::Element* after = const_cast<DOM::Element*>(interaction_->input_controller().focused_element());
    if (before != after) {
        fire_focus_transition(before, after);
    }
    return result;
}

bool DocumentPipeline::focus_autofocus_input() {
    bool result = interaction_->focus_autofocus_input(model_->render_tree());
    if (result) {
        fire_focus_transition(nullptr, const_cast<DOM::Element*>(interaction_->input_controller().focused_element()));
    }
    return result;
}

bool DocumentPipeline::clear_input_focus() {
    DOM::Element* before = const_cast<DOM::Element*>(interaction_->input_controller().focused_element());
    bool result = interaction_->clear_input_focus();
    if (before) {
        fire_focus_transition(before, nullptr);
    }
    return result;
}

bool DocumentPipeline::set_control_interaction_at(const HitTestContext& context) {
    return interaction_->set_control_interaction_at(
        model_->render_tree(), {context.point, context.viewport, context.base_url, context.scroll_y});
}

bool DocumentPipeline::clear_control_interaction() {
    return interaction_->clear_control_interaction();
}

bool DocumentPipeline::has_focused_input() const {
    return interaction_->has_focused_input();
}

DocumentPipeline::InputEditResult DocumentPipeline::handle_text_input(std::string_view text) {
    const DOM::Element* focused = interaction_->input_controller().focused_element();
    std::string before = focused ? input_value(*focused) : std::string{};
    auto result = interaction_->handle_text_input(text);
    bool mutated = false;
    if (focused && input_value(*focused) != before) {
        // The field's value changed: fire a bubbling, non-cancelable `input`.
        mutated = dispatch_element_event(const_cast<DOM::Element*>(focused), "input", true, false).mutated;
    }
    return {result.handled, result.needs_repaint, mutated, std::move(result.submitted_form)};
}

DocumentPipeline::KeyDispatchResult DocumentPipeline::dispatch_element_event(DOM::Node* target, const char* type,
                                                                             bool bubbles, bool cancelable) {
    if (!target) {
        return {};
    }
    ScriptDomEvent event{type, bubbles, cancelable, "", ""};
    auto result = scripting_->dispatch_dom_event(*model_, target, event);
    return {result.mutated, result.default_prevented};
}

bool DocumentPipeline::fire_focus_transition(DOM::Element* before, DOM::Element* after) {
    bool mutated = false;
    if (before) {
        // `change` fires only when the value was edited during this focus.
        if (input_value(*before) != focus_snapshot_value_) {
            mutated |= dispatch_element_event(before, "change", /*bubbles*/ true, /*cancelable*/ false).mutated;
        }
        mutated |= dispatch_element_event(before, "blur", /*bubbles*/ false, /*cancelable*/ false).mutated;
    }
    if (after) {
        focus_snapshot_value_ = input_value(*after);
        mutated |= dispatch_element_event(after, "focus", /*bubbles*/ false, /*cancelable*/ false).mutated;
    } else {
        focus_snapshot_value_.clear();
    }
    return mutated;
}

DocumentPipeline::KeyDispatchResult DocumentPipeline::dispatch_key_event(const char* type, const InputEvent& event) {
    // Keyboard events target the focused element, or the document (dom root) when
    // nothing is focused. Bubbling + cancelable, with key/code populated.
    const DOM::Element* focused = interaction_->input_controller().focused_element();
    DOM::Node* target = focused ? const_cast<DOM::Element*>(focused) : model_->dom_root();
    if (!target) {
        return {};
    }
    KeyFields fields = key_fields(event);
    ScriptDomEvent dom_event{type, /*bubbles*/ true, /*cancelable*/ true, fields.key, fields.code};
    auto result = scripting_->dispatch_dom_event(*model_, target, dom_event);
    return {result.mutated, result.default_prevented};
}

DocumentPipeline::InputEditResult DocumentPipeline::handle_key_down(const InputEvent& event,
                                                                    std::string_view base_url) {
    // Fire the DOM keydown first; preventDefault suppresses the engine's default
    // key handling (text-edit / Enter-to-submit).
    auto dom = dispatch_key_event("keydown", event);
    space_armed_control_ = nullptr;
    if (dom.default_prevented) {
        return {/*handled*/ true, /*needs_repaint*/ dom.mutated, /*mutated*/ dom.mutated, std::nullopt};
    }
    const DOM::Element* focused = interaction_->input_controller().focused_element();
    // Space on a focused checkbox or radio: the key is taken here and the
    // control is clicked when the key comes back up (handle_key_up).
    if (event.key.key == Key::Space && focused && Forms::is_checkable(*focused) && !Forms::is_disabled(*focused)) {
        space_armed_control_ = focused;
        return {/*handled*/ true, /*needs_repaint*/ dom.mutated, /*mutated*/ dom.mutated, std::nullopt};
    }
    std::string before = focused ? input_value(*focused) : std::string{};
    auto result = interaction_->handle_key_down(event, base_url);
    bool mutated = dom.mutated;
    if (focused && input_value(*focused) != before) {
        // An editing key (backspace/delete) changed the value: fire `input`.
        mutated |= dispatch_element_event(const_cast<DOM::Element*>(focused), "input", true, false).mutated;
    }
    // A listener that changed the DOM has not CLAIMED the key — only
    // `preventDefault()` does that (returned above). A page that mirrors every
    // keystroke into a status line must not thereby stop PageDown scrolling.
    return {result.handled, result.needs_repaint || mutated, mutated, std::move(result.submitted_form)};
}

DocumentPipeline::InputEditResult DocumentPipeline::handle_key_up(const InputEvent& event) {
    auto dom = dispatch_key_event("keyup", event);
    bool mutated = dom.mutated;
    const DOM::Element* armed = space_armed_control_;
    space_armed_control_ = nullptr;
    if (event.key.key == Key::Space && armed && armed == interaction_->input_controller().focused_element()) {
        // Exactly a click on the control: pre-activation, a `click` event a
        // listener can cancel, then `input` and `change`.
        const bool changed = Forms::ClickActivation::click(
            *const_cast<DOM::Element*>(armed),
            [this, &mutated](DOM::Element& target, std::string_view type, bool bubbles, bool cancelable) {
                return dispatch_activation_event(target, type, bubbles, cancelable, mutated);
            });
        mutated |= changed;
    }
    return {mutated, mutated, mutated, std::nullopt};
}

void DocumentPipeline::set_location(std::string_view url) {
    scripting_->set_location(url);
}

DocumentPipeline::FragmentNavResult DocumentPipeline::navigate_fragment(std::string_view url) {
    auto result = scripting_->navigate_fragment(*model_, url);
    return {result.handled, result.mutated};
}

DocumentPipeline::ScriptDispatchResult DocumentPipeline::dispatch_scroll_events() {
    auto result = scripting_->dispatch_scroll_events(*model_, model_->render_tree());
    return {result.handled, result.mutated, result.default_prevented};
}

bool DocumentPipeline::has_unflushed_scroll() const {
    return scripting_->has_unflushed_scroll(model_->render_tree());
}

bool DocumentPipeline::scroll_to_fragment(std::string_view url) {
    // Story 10.2.2. `#anchor` scrolls the target's NEAREST scroll container, not
    // unconditionally the page — which is the whole reason this goes through
    // scroll_into_view rather than computing a document offset. On a page whose
    // article sits in its own pane, scrolling the document does nothing visible.
    // url_fragment retains '#' for location.hash; an element id does not.
    const auto fragment = Core::url_fragment(url);
    return scripting_->scroll_fragment_into_view(*model_, fragment.empty() ? fragment : fragment.substr(1));
}

DocumentPipeline::TimerRunResult DocumentPipeline::run_timers(double now_ms) {
    auto result = scripting_->run_timers(*model_, now_ms);
    return {result.handled, result.mutated};
}

bool DocumentPipeline::has_pending_timers() const {
    return scripting_->has_pending_timers();
}

DocumentPipeline::TimerRunResult DocumentPipeline::run_animation_frames(double now_ms) {
    auto result = scripting_->run_animation_frames(*model_, now_ms);
    return {result.handled, result.mutated};
}

bool DocumentPipeline::has_pending_animation_frames() const {
    return scripting_->has_pending_animation_frames();
}

std::optional<std::string> DocumentPipeline::consume_location_change() {
    return scripting_->consume_location_change();
}

std::optional<IScriptEngine::HistoryChange> DocumentPipeline::consume_history_change() {
    return scripting_->consume_history_change();
}

std::optional<int> DocumentPipeline::consume_history_delta() {
    return scripting_->consume_history_delta();
}

void DocumentPipeline::set_history_length(size_t length) {
    scripting_->set_history_length(length);
}

DocumentPipeline::ScriptDispatchResult DocumentPipeline::apply_popstate(std::string_view url, std::string_view state) {
    auto result = scripting_->apply_popstate(*model_, url, state);
    return {result.handled, result.mutated, result.default_prevented};
}

DocumentPipeline::SubmitDispatchResult DocumentPipeline::dispatch_submit(const DOM::Element* form) {
    if (!form) {
        return {};
    }
    auto result = dispatch_element_event(const_cast<DOM::Element*>(form), "submit", /*bubbles*/ true,
                                         /*cancelable*/ true);
    return {result.default_prevented, result.mutated};
}

std::optional<std::string> DocumentPipeline::focused_input_value() const {
    return interaction_->focused_input_value();
}

const Layout::RenderObject* DocumentPipeline::render_root() const {
    return model_->render_tree();
}

bool DocumentPipeline::has_dom_tree() const {
    return model_->has_dom_tree();
}

bool DocumentPipeline::has_render_tree() const {
    return model_->has_render_tree();
}

float DocumentPipeline::content_height() const {
    return renderer_->content_height();
}

size_t DocumentPipeline::render_tree_children() const {
    return model_->render_tree_children();
}

const std::vector<std::string>& DocumentPipeline::stylesheet_links() const {
    return model_->stylesheet_links();
}

const std::vector<std::string>& DocumentPipeline::image_links() const {
    return model_->image_links();
}

const std::vector<std::string>& DocumentPipeline::background_image_links() const {
    return model_->background_image_links();
}

const std::vector<std::string>& DocumentPipeline::font_requests() const {
    return model_->font_requests();
}

void DocumentPipeline::set_fetch_sink(std::function<std::uint64_t(const ScriptFetchRequest&)> sink) {
    scripting_->set_fetch_sink(std::move(sink));
}

void DocumentPipeline::set_url_resolver(std::function<std::string(std::string_view)> resolver) {
    scripting_->set_url_resolver(std::move(resolver));
}

bool DocumentPipeline::settle_fetch(const ScriptFetchResponse& response) {
    if (!model_ || !model_->dom_root()) return false;
    return scripting_->settle_fetch(*model_, response);
}

}  // namespace Hummingbird::Engine
