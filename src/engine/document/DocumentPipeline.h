#pragma once

#include <stddef.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/platform_api/IScriptEngine.h"
#include "core/platform_api/ScriptFetch.h"
#include "engine/document/DocumentPaintContext.h"
#include "engine/document/ExternalScriptLookup.h"
#include "engine/forms/FormSubmission.h"
#include "layout/geometry/Geometry.h"

namespace Hummingbird {
class IResourceProvider;
class IGraphicsContext;
class IImageDecoder;
class IScriptEngine;
struct InputEvent;
}  // namespace Hummingbird

namespace Hummingbird::Core {
class StorageArea;
}

namespace Hummingbird::DOM {
class Element;
class Node;
}  // namespace Hummingbird::DOM

namespace Hummingbird::Layout {
class RenderObject;
}  // namespace Hummingbird::Layout

namespace Hummingbird::Engine {

class ResourceStore;
class DocumentInteraction;
class DocumentModel;
class DocumentRenderer;
class DocumentResources;
class DocumentStyleCoordinator;
class DocumentScripting;

class DocumentPipeline {
public:
    struct HitTestContext {
        Layout::Point point;
        Layout::Rect viewport;
        std::string_view base_url;
        float scroll_y = 0.0f;
        int click_count = 1;  // 2 on a double-click (drives the dblclick event)
    };

    using PaintContext = DocumentPaintContext;

    struct InputEditResult {
        bool handled = false;
        bool needs_repaint = false;
        bool mutated = false;  // a JS key listener mutated the DOM (caller must rebuild)
        std::optional<FormSubmission> submitted_form;
    };

    struct ScriptDispatchResult {
        bool handled = false;
        bool mutated = false;
        bool default_prevented = false;
    };

    DocumentPipeline(ResourceStore* resource_store, IResourceProvider* resource_provider, IImageDecoder* image_decoder,
                     std::unique_ptr<IScriptEngine> script_engine);
    ~DocumentPipeline();

    DocumentPipeline(const DocumentPipeline&) = delete;
    DocumentPipeline& operator=(const DocumentPipeline&) = delete;
    DocumentPipeline(DocumentPipeline&&) = delete;
    DocumentPipeline& operator=(DocumentPipeline&&) = delete;

    void reset();

    // Publishes the document's scroll position onto the render tree's root, which
    // IS the viewport scroll container (story 10.2.1.1). Paint and hit-testing
    // read it from there rather than being handed a float, so there is one place
    // that knows where the document is scrolled to instead of nine.
    //
    // Must be re-applied after every render-tree rebuild: the tree is rebuilt on
    // DOM mutation, and a fresh root starts unscrolled. Tab owns the
    // authoritative value because it has to outlive those rebuilds.
    void sync_viewport_scroll(const Layout::Rect& viewport, const Layout::Point& offset);
    // Uses the same overflow extent as the root's CSSOM metrics and scroll
    // clamp, including clipped panes and viewport-fixed descendants.
    Layout::Rect viewport_scroll_extent(const Layout::Rect& viewport);
    // Moves the viewport's scroll offset without restating its size. Scrolling
    // knows how far it moved but not how wide the window is, and inventing a
    // width here would give the root a bogus horizontal range that 10.2.1.4
    // would then happily scroll.
    void set_viewport_scroll_offset(const Layout::Point& offset);
    // The render tree, for scroll routing. Named for the purpose so it does not
    // become a general-purpose escape hatch out of the pipeline.
    Layout::RenderObject* render_tree_for_scroll();
    // See DocumentRenderer::invalidate_display_list.
    void invalidate_display_list();
    // Whether overlay scroll thumbs (story 10.2.3) are painted; default true.
    // A setting of the tab, not of the document: it survives reset() and so
    // every navigation. Changing it drops the retained display list. Headless
    // `--hide-scrollbars` turns it off.
    void set_scroll_indicators_visible(bool visible);
    bool scroll_indicators_visible() const;

    // Unimplemented APIs this document's scripts touched (7.5.2 telemetry,
    // surfaced by 9.5.2). Valid until the next reset() clears it.
    std::vector<std::string> missing_apis() const;

    // --- document build + layout ---
    bool parse_html(std::string_view html);
    // Runs all <script>s in document order; external bodies come from the
    // lookup (see DocumentScripting). Returns true when scripts mutated the DOM.
    bool run_scripts(const ExternalScriptLookup& external_lookup = {});
    // Raw src attributes of external <script>s in document order (for the
    // caller to request through the resource loader before running).
    std::vector<std::string> external_script_srcs() const;
    // document.cookie accessors (8.1.5), forwarded to the script host.
    void set_cookie_accessors(std::function<std::string()> reader, std::function<void(std::string_view)> writer);
    void set_storage_accessor(std::function<Core::StorageArea*()> accessor);
    // window.scrollTo/scrollBy and scrollIntoView reaching the page (10.2.2).
    // Supplied by the Tab, which owns the document's scroll position.
    void set_viewport_scroll_sink(std::function<void(Layout::Point)> sink);
    // fetch (9.1.1): the Tab supplies both, because only it knows the resource
    // loader and the URL of the document currently loaded.
    void set_fetch_sink(std::function<std::uint64_t(const ScriptFetchRequest&)> sink);
    void set_url_resolver(std::function<std::string(std::string_view)> resolver);
    // Settles one fetch on the main thread; true when its continuation mutated
    // the DOM, so the caller knows to rebuild.
    bool settle_fetch(const ScriptFetchResponse& response);
    void set_session_storage_accessor(std::function<Core::StorageArea*()> accessor);

    void set_extension_style_blocks(const std::vector<std::string>& style_blocks);
    void apply_styles_and_layout(IGraphicsContext& graphics, const Layout::Rect& viewport, std::string_view base_url);
    bool rebuild_and_layout(IGraphicsContext& graphics, const Layout::Rect& viewport, std::string_view base_url);
    bool update_image_resources(std::string_view base_url);

    // Does any replaced element in the tree now lay out differently than it did?
    //
    // An arriving image is the TRIGGER for a relayout, not evidence that one is
    // needed. Measured over a browsing session, 9 of 21 image-driven
    // whole-document relayouts changed no geometry at all
    // (T-PERF-RELAYOUT-ON-LOAD-1) — and that share grows as more images reserve
    // their space up front, because a box sized from its width/height
    // attributes does not move when the real pixels turn out to match.
    //
    // Conservative by construction: anything that cannot answer certainly says
    // yes, because a false negative skips a layout that was needed and a false
    // positive only costs what today already costs.
    bool replaced_content_resize_pending(IGraphicsContext& graphics) const;
    // Record a URL as visited so anchors pointing at it style with `:visited`
    // (T-HIST-1). The set persists across navigations within the tab.
    void mark_url_visited(std::string_view url);
    // True when the new viewport flips any @media rule vs. the last style
    // application, or the last styles used a viewport unit (vw/vh/vmin/vmax)
    // and the size changed: the caller must restyle, a plain relayout is not
    // enough.
    bool needs_restyle_for_viewport(const Layout::Rect& viewport) const;
    void relayout(IGraphicsContext& graphics, const Layout::Rect& viewport);
    void paint(IGraphicsContext& graphics, const PaintContext& context);
    void paint_controls(IGraphicsContext& graphics, const PaintContext& context, bool repaint_background);
    bool has_dom_tree() const;
    bool has_render_tree() const;
    // Root of the current render tree (read-only). Lets tests/inspection locate a
    // laid-out element's box — e.g. to synthesize a click at its coordinates.
    const Layout::RenderObject* render_root() const;
    float content_height() const;
    size_t render_tree_children() const;
    const std::vector<std::string>& stylesheet_links() const;
    const std::vector<std::string>& image_links() const;
    const std::vector<std::string>& background_image_links() const;
    const std::vector<std::string>& font_requests() const;

    // --- interaction ---
    ScriptDispatchResult dispatch_click(const HitTestContext& context);
    ScriptDispatchResult dispatch_load();
    std::optional<std::string> hit_test_link(const HitTestContext& context) const;
    std::optional<std::string> inspect_at(const HitTestContext& context) const;
    std::optional<FormSubmission> submit_form_at(const HitTestContext& context) const;
    bool focus_input_at(const HitTestContext& context);
    bool focus_autofocus_input();
    bool clear_input_focus();
    bool set_control_interaction_at(const HitTestContext& context);
    bool clear_control_interaction();
    bool has_focused_input() const;
    InputEditResult handle_text_input(std::string_view text);
    InputEditResult handle_key_down(const InputEvent& event, std::string_view base_url);
    InputEditResult handle_key_up(const InputEvent& event);
    std::optional<std::string> focused_input_value() const;

    struct SubmitDispatchResult {
        bool default_prevented = false;  // a submit listener called preventDefault
        bool mutated = false;
    };
    // Fires a cancelable DOM `submit` on the form before it navigates (7.2.4.4).
    SubmitDispatchResult dispatch_submit(const DOM::Element* form);

    // window.location / fragment navigation (7.2.5).
    struct FragmentNavResult {
        bool hash_changed = false;  // the fragment differed → hashchange fired
        bool mutated = false;       // a hashchange listener changed the DOM
    };
    void set_location(std::string_view url);
    FragmentNavResult navigate_fragment(std::string_view url);
    // Scrolls a `#anchor` target into view (10.2.2). False when the document
    // has no such element, which must leave the page where it is.
    bool scroll_to_fragment(std::string_view url);
    // One `scroll` event per container that moved this frame (10.2.2).
    ScriptDispatchResult dispatch_scroll_events();
    // True when the page or some scroll container has moved since the last
    // dispatch_scroll_events(), i.e. exactly when the next flush would fire at
    // least one `scroll` event. A pure query over the flush's own diff: it fires
    // no event, runs no script and does not record positions, so calling it does
    // not change what the next flush fires.
    //
    // For the Tab's frame (S007): after timers and animation frames have run,
    // it says whether one of them moved a pane, which then needs a repaint this
    // frame. Its `scroll` event still waits for the next flush, as in the spec.
    // False without a render tree or a script engine. Costs one walk of the
    // render tree.
    bool has_unflushed_scroll() const;
    // Returns/clears a script-initiated location.hash change (7.7.3).
    std::optional<std::string> consume_location_change();
    // History API MVP (9.6.1). pushState/replaceState are reported for the Tab
    // to record; apply_popstate is the Tab telling the page it traversed.
    std::optional<IScriptEngine::HistoryChange> consume_history_change();
    std::optional<int> consume_history_delta();
    void set_history_length(size_t length);
    ScriptDispatchResult apply_popstate(std::string_view url, std::string_view state);

    // Count of completed style+layout passes (7.4.1 invalidation instrumentation).
    // Batching guarantee: a task making N DOM mutations advances this by exactly 1.
    size_t style_layout_pass_count() const { return style_layout_passes_; }

    // Timers (7.3.1).
    struct TimerRunResult {
        bool fired = false;    // at least one timer callback ran
        bool mutated = false;  // a callback changed the DOM (caller must rebuild)
    };
    // Fires due setTimeout/setInterval callbacks on the document-relative clock.
    TimerRunResult run_timers(double now_ms);
    bool has_pending_timers() const;
    // requestAnimationFrame (7.3.3): fires this frame's callbacks with `now_ms`.
    TimerRunResult run_animation_frames(double now_ms);
    bool has_pending_animation_frames() const;

private:
    // Logs the unimplemented APIs this document's scripts touched (9.5.2).
    // Called at document end, before scripting teardown clears the list.
    // Points the graphics context at the resource store before anything sizes
    // or paints through it (T-RESOURCE-REF-1). Lives here rather than in the
    // Tab so every driver of a document — including tests that drive the
    // pipeline directly — resolves image handles the same way.
    void bind_resource_resolver(IGraphicsContext& graphics) const;

    void flush_missing_api_telemetry();

    struct KeyDispatchResult {
        bool mutated = false;
        bool default_prevented = false;
    };
    // Dispatches a DOM keyboard event (`type`) to the focused element / document.
    KeyDispatchResult dispatch_key_event(const char* type, const InputEvent& event);
    // Dispatches a fieldless DOM event (`type`) to `target` (input/change/focus/blur).
    KeyDispatchResult dispatch_element_event(DOM::Node* target, const char* type, bool bubbles, bool cancelable);
    // The same for Forms::ClickActivation: true when a listener cancelled the
    // event; `mutated` collects whether one changed the DOM.
    bool dispatch_activation_event(DOM::Element& target, std::string_view type, bool bubbles, bool cancelable,
                                   bool& mutated);
    // On a focus move `before`→`after` (either may be null): fires `change` on
    // `before` when its value changed since focus, then `blur` on `before` and
    // `focus` on `after`, snapshotting the newly-focused value.
    bool fire_focus_transition(DOM::Element* before, DOM::Element* after);

    std::string focus_snapshot_value_;  // focused input's value when it gained focus
    // The checkbox or radio that took a Space keydown and will be clicked by
    // the matching keyup (HTML: a control is activated on key RELEASE, and
    // not at all when the keydown was cancelled).
    const DOM::Element* space_armed_control_ = nullptr;

    ResourceStore* resource_store_ = nullptr;
    std::unique_ptr<DocumentResources> resources_;
    std::unique_ptr<DocumentModel> model_;
    std::unique_ptr<DocumentInteraction> interaction_;
    std::unique_ptr<DocumentRenderer> renderer_;
    std::unique_ptr<DocumentStyleCoordinator> style_coordinator_;
    std::unique_ptr<DocumentScripting> scripting_;
    // Per-box scroll offsets, keyed by DOM node, carried across a render-tree
    // rebuild (T-SCROLL-REBUILD-RESET-1). The tree is rebuilt wholesale on every
    // DOM mutation and a fresh one starts unscrolled; the VIEWPORT was already
    // re-synced from the Tab, and this is the same guarantee for every other
    // scroll container. Keyed by node because box pointers do not survive.
    std::unordered_map<const DOM::Node*, Layout::Point> preserved_scroll_offsets_;
    void capture_scroll_offsets();
    void restore_scroll_offsets();

    std::unordered_set<std::string> visited_urls_;
    std::string current_document_url_;
    size_t style_layout_passes_ = 0;  // 7.4.1 invalidation budget instrumentation
};

}  // namespace Hummingbird::Engine
