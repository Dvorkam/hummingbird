#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/SecurityState.h"
#include "core/net/IdentityPolicyStore.h"
#include "core/net/StorageArea.h"
#include "core/net/StorageManager.h"
#include "core/platform_api/ScriptFetch.h"
#include "core/utils/Timing.h"
#include "engine/forms/FormSubmission.h"
#include "engine/resources/ResourceLoader.h"
#include "engine/resources/ResourceStore.h"
#include "engine/tab/NavigationHistory.h"
#include "engine/tab/NavigationLifecycle.h"
#include "engine/tab/NavigationSource.h"
#include "engine/tab/TabAnimationTicker.h"
#include "engine/tab/TabLayoutState.h"
#include "layout/geometry/Geometry.h"

namespace Hummingbird::Layout {
class RenderObject;
}

namespace Hummingbird {
class IGraphicsContext;
class IImageDecoder;
class INetwork;
class IResourceProvider;
class IScriptEngine;
enum class NetworkError;
struct InputEvent;
}  // namespace Hummingbird

namespace Hummingbird::Engine {
class DocumentPipeline;
class ResourceLoader;
class Tab {
public:
    struct KeyResult {
        bool handled = false;
        bool needs_repaint = false;
        bool mutated = false;  // a JS key listener changed the DOM (document repainted)
        std::optional<FormSubmission> submitted_form;
    };
    struct ClickResult {
        bool handled = false;
        bool mutated = false;
        bool default_prevented = false;  // a JS click listener called preventDefault
    };
    struct SubmitResult {
        bool default_prevented = false;  // a JS submit listener called preventDefault
        bool mutated = false;
    };
    struct FragmentResult {
        bool hash_changed = false;
        bool mutated = false;
    };
    // `cookie_jar` and `storage_manager` are shared by every tab of a profile;
    // null disables cookies / localStorage respectively.
    Tab(std::unique_ptr<INetwork> network, std::unique_ptr<INetwork> fallback_network,
        std::unique_ptr<IResourceProvider> resource_provider, std::unique_ptr<IImageDecoder> image_decoder,
        std::unique_ptr<IScriptEngine> script_engine, std::shared_ptr<Core::CookieJar> cookie_jar = nullptr,
        std::shared_ptr<Core::StorageManager> storage_manager = nullptr,
        std::shared_ptr<Core::IdentityPolicyStore> identity_store = nullptr,
        std::shared_ptr<Core::HttpCache> http_cache = nullptr,
        std::shared_ptr<Core::RequestFilter> request_filter = nullptr);
    ~Tab();

    Tab(const Tab&) = delete;
    Tab& operator=(const Tab&) = delete;
    Tab(Tab&&) = delete;
    Tab& operator=(Tab&&) = delete;

    void shutdown();

    void navigate(std::string_view url, NavigationSource source = NavigationSource::User);
    // Form submits are always document-initiated.
    void navigate(const FormSubmission& submission);
    // F5 / Ctrl+R. Distinct from re-navigating to the same URL because a reload
    // forces the HTTP cache to revalidate the document rather than serve it
    // (story 9.3.1) — without that, a page with `max-age` would be unrefreshable.
    void reload();
    // Ctrl+Shift+R. Ignores the cache for the document AND its subresources,
    // which a normal reload deliberately does not.
    void hard_reload();

    // Back/forward navigation over the per-tab history (7.6.1). Returns false when
    // there is nowhere to go. A same-document target navigates by fragment (no
    // reload); otherwise it reloads the entry.
    bool go_back(IGraphicsContext& graphics, const Layout::Rect& viewport);
    bool go_forward(IGraphicsContext& graphics, const Layout::Rect& viewport);
    bool can_go_back() const { return history_.can_go_back(); }
    bool can_go_forward() const { return history_.can_go_forward(); }

    // Processes pending navigation results and keeps layout in sync with the viewport.
    // Returns true if the document changed in a way that needs repainting.
    // `now` drives the JS timer/animation-frame clock; tests pass a fixed time
    // to make scheduling deterministic.
    bool tick(IGraphicsContext& graphics, const Layout::Rect& viewport,
              Core::Clock::time_point now = Core::Clock::now());

    // Paints the current document into the given viewport using the current scroll offset.
    void paint(IGraphicsContext& graphics, const Layout::Rect& viewport, bool debug_outlines);
    // Paints just the input controls without re-drawing the full document.
    void paint_controls(IGraphicsContext& graphics, const Layout::Rect& viewport);

    // --- document interaction ---
    // Returns a resolved link URL for the render node under the window-space point.
    std::optional<std::string> hit_test_link(const Layout::Point& point, const Layout::Rect& viewport) const;
    // F1 debug inspection: describe the topmost element under the point
    // (T-DEBUG-INSPECT-1).
    std::optional<std::string> inspect_at(const Layout::Point& point, const Layout::Rect& viewport) const;
    ClickResult dispatch_click(const Layout::Point& point, const Layout::Rect& viewport, IGraphicsContext& graphics,
                               int click_count = 1);
    std::optional<FormSubmission> submit_form_at(const Layout::Point& point, const Layout::Rect& viewport) const;
    bool focus_input_at(const Layout::Point& point, const Layout::Rect& viewport);
    bool clear_input_focus();
    bool set_control_interaction_at(const Layout::Point& point, const Layout::Rect& viewport);
    bool clear_control_interaction();
    bool refresh_styles_for_interaction(IGraphicsContext& graphics, const Layout::Rect& viewport);
    bool has_focused_input() const;
    bool handle_text_input(std::string_view text);
    KeyResult handle_key_down(const InputEvent& event);
    KeyResult handle_key_up(const InputEvent& event);
    SubmitResult dispatch_submit(const DOM::Element* form);
    // Same-document fragment navigation (7.2.5): fires hashchange without a
    // reload; rebuilds if a listener mutated the DOM.
    FragmentResult navigate_fragment(std::string_view url, IGraphicsContext& graphics, const Layout::Rect& viewport);
    std::optional<std::string> focused_input_value() const;

    std::optional<std::string> consume_navigation_commit_url();
    // Returns/clears a URL a script set via location.hash, so the app can update
    // the URL bar (7.7.3). The tab's requested_url() is already updated in place.
    std::optional<std::string> consume_url_bar_update();
    bool insert_extension_css(std::string_view css_text);

    // Routes a wheel gesture to the innermost scrollable box under `point`,
    // chaining the remainder outward and finally to the document.
    void scroll_at(const Layout::Point& point, float delta_px, const Layout::Rect& viewport);
    void scroll_by(float delta_px, float viewport_height);
    // Whether the USER may scroll the document: `overflow: hidden` on `html` or
    // `body` pins the viewport (story 10.2.1.5), which is how a modal or a
    // fullscreen app keeps the page from moving behind it. Script scrolls are
    // not subject to it, so `scroll_by` above stays unguarded.
    bool page_may_scroll() const;
    // The keyboard's page scrolls, relative and absolute. Both refuse a pinned
    // page exactly as the wheel does and report whether they moved. End asks
    // for a position past the bottom and the clamp lands it on the last screen.
    bool scroll_page_by(float delta_px, float viewport_height);
    bool scroll_page_to(float y, float viewport_height);

    // Where the current navigation stands, for a caller that has to decide when
    // a page is finished (the headless screenshot). Only facts the tab already
    // tracks; how long to wait and what counts as "settled" is the caller's
    // policy, because a page with a repeating timer is never idle.
    struct LoadProgress {
        // A response was parsed and a render tree built for it.
        bool document_ready = false;
        // The document request failed. Either at the transport (DNS, TLS,
        // timeout...), and what is showing is the engine's error page; or before
        // any request (a scheme the engine refuses, such as `data:`), and there
        // is no document at all, so `document_ready` never becomes true. An HTTP
        // 404 is NOT a failure: the server answered and its page is the page.
        bool document_failed = false;
        // `load` has been dispatched, so every document-order script has run.
        bool load_event_dispatched = false;
        // Document and subresources still Requested or Loading.
        size_t resources_in_flight = 0;
        // fetch() calls whose response has not been settled into the page yet.
        size_t script_fetches_in_flight = 0;

        bool idle() const {
            return document_ready && load_event_dispatched && resources_in_flight == 0 && script_fetches_in_flight == 0;
        }
    };
    LoadProgress load_progress() const;
    // Whether overlay scroll thumbs are painted (default true); kept across
    // navigations. Headless `--hide-scrollbars` turns it off.
    void set_scroll_indicators_visible(bool visible);

    float scroll_x() const { return layout_state_.scroll_offset.x; }
    float scroll_y() const { return layout_state_.scroll_offset.y; }
    float content_height() const { return layout_state_.content_height; }
    // Completed style+layout passes (7.4.1 invalidation budget instrumentation).
    size_t style_layout_pass_count() const;
    std::string_view requested_url() const { return navigation_lifecycle_.requested_url(); }
    // Root of the current render tree (read-only), for tests and inspection
    // that need to locate a laid-out box — e.g. to synthesize a click on it.
    const Layout::RenderObject* render_root() const;
    SecurityState security_state() const { return navigation_lifecycle_.security_state(); }
    std::optional<ResourceView> resource_view(std::string_view url, ResourceType type) const;

    bool allow_insecure_for_current_host();

private:
    // Host of the document initiating a navigation, or "" for a user-initiated
    // one. Must be called before begin_navigation_session switches the URL.
    std::string initiator_host_for(NavigationSource source) const;
    std::string initiator_url_for(NavigationSource source) const;
    void update_same_document_url(std::string_view url);
    void consume_pending_resources(IGraphicsContext& graphics, const Layout::Rect& viewport);
    // Settles fetches whose responses arrived since the last tick (9.1.1). Runs
    // on the main thread; the transport only ever enqueues. Takes the graphics
    // context because a continuation that mutates the DOM must rebuild here —
    // marking the tab dirty alone would repaint the pre-continuation tree.
    void process_settled_fetches(IGraphicsContext& graphics, const Layout::Rect& viewport);
    void process_incremental_resource_updates(const ResourceLoader::BatchResult& batch, IGraphicsContext& graphics,
                                              const Layout::Rect& viewport);
    void sync_extension_styles_before_stylesheet_update();
    void handle_document_ready(std::string_view document_url, std::string_view effective_url,
                               NetworkError document_error, IGraphicsContext& graphics, const Layout::Rect& viewport);
    std::optional<std::string_view> resolve_document_ready_body(std::string_view document_url) const;
    void rebuild_after_document_ready(IGraphicsContext& graphics, const Layout::Rect& viewport);
    void handle_stylesheet_ready(IGraphicsContext& graphics, const Layout::Rect& viewport);
    void handle_image_ready(IGraphicsContext& graphics, const Layout::Rect& viewport);
    void apply_extension_css_if_needed(IGraphicsContext& graphics, const Layout::Rect& viewport);
    void relayout_if_viewport_changed(IGraphicsContext& graphics, const Layout::Rect& viewport);
    void process_animation_updates();
    // Fires due JS timers (7.3.1) + requestAnimationFrame callbacks (7.3.3) once
    // per frame on the shared document-relative clock; rebuilds on DOM mutation.
    void process_scheduled_scripts(IGraphicsContext& graphics, const Layout::Rect& viewport,
                                   Core::Clock::time_point now);
    // Picks up a script-initiated location.hash change (7.7.3): syncs the tab's
    // requested URL and queues a URL-bar update for the app.
    void process_script_url_change();
    // History API MVP (9.6.1).
    void process_script_history_change();
    void process_script_history_traversal(IGraphicsContext& graphics, const Layout::Rect& viewport);
    void apply_history_state(const NavigationHistory::Entry& entry, IGraphicsContext& graphics,
                             const Layout::Rect& viewport);
    bool rebuild_document_and_sync_layout(IGraphicsContext& graphics, const Layout::Rect& viewport,
                                          std::string_view reason);
    void begin_navigation_session(std::string_view url);
    // The one navigation path; `navigate` and `reload` differ only in the cache
    // policy they hand it.
    void navigate_with_cache_policy(std::string_view url, NavigationSource source,
                                    ResourceLoader::CachePolicy cache_policy);
    // Navigates to a history entry without pushing a new one (back/forward).
    void navigate_history_entry(const NavigationHistory::Entry& entry, IGraphicsContext& graphics,
                                const Layout::Rect& viewport);
    bool prepare_document_from_response(std::string_view html);
    void apply_load_mutations_after_document_ready(IGraphicsContext& graphics, const Layout::Rect& viewport);
    // External <script src> gating (7.0.1): scripts run once every external
    // body is Ready or Failed, then the load event dispatches.
    void maybe_run_deferred_scripts(IGraphicsContext& graphics, const Layout::Rect& viewport);
    bool all_external_scripts_resolved() const;
    bool run_document_scripts_now();
    void apply_autofocus_after_rebuild();
    void mark_dirty(std::string_view reason = {});
    void reset_document_state();
    void update_layout_state(const Layout::Rect& viewport, std::string_view reason);
    bool advance_animation_tick();

private:
    std::atomic<bool> shutting_down_{false};

    std::unique_ptr<ResourceLoader> resource_loader_;
    // Shared per profile; null in most unit tests, which disables localStorage.
    std::shared_ptr<Core::StorageManager> storage_manager_;
    // Per-tab sessionStorage (8.2.3): in-memory, keyed by Origin::key(), never
    // persisted, dropped when the tab is destroyed.
    std::unordered_map<std::string, Core::StorageArea> session_storage_;

    // In-flight fetch bookkeeping (9.1.1). `settled_fetches_` is written from the
    // transport's thread and drained on the main thread, hence the mutex.
    // `fetch_generation_` is bumped on navigation: a response stamped with an
    // older generation belongs to a document that no longer exists and is
    // dropped rather than settled.
    std::mutex fetch_mutex_;
    std::vector<ScriptFetchResponse> settled_fetches_;
    std::uint64_t next_fetch_id_ = 0;
    std::uint64_t fetch_generation_ = 0;
    // Issued minus settled for the current document; main thread only (the
    // sink and the settle loop both run there). Reset with the generation.
    size_t script_fetches_in_flight_ = 0;
    std::unique_ptr<DocumentPipeline> document_pipeline_;
    std::vector<std::string> extension_style_blocks_;
    std::unordered_set<std::string> extension_style_block_keys_;
    bool extension_css_dirty_ = false;
    // True while external <script src> fetches block script execution and the
    // load event (cleared by maybe_run_deferred_scripts or navigation reset).
    bool scripts_pending_ = false;
    // Load-progress facts for load_progress(); both reset per navigation.
    bool load_event_dispatched_ = false;
    bool document_failed_ = false;
    NavigationLifecycle navigation_lifecycle_{};
    // Scroll latching (10.2.1.4): a wheel gesture stays with the box it started
    // on until the user pauses. Time-based rather than a held pointer — a
    // render-tree rebuild between ticks would dangle one.
    Core::Clock::time_point last_wheel_time_{};
    bool latched_to_pane_ = false;
    NavigationHistory history_{};
    // True while navigating via back/forward, so those navigations don't push a
    // new history entry (7.6.1).
    bool in_history_navigation_ = false;
    // Which document is loaded, for deciding whether a history entry belongs
    // to it (9.6.1). Bumped by begin_navigation_session; entries recorded
    // while it holds a value are same-document with respect to that value.
    uint64_t document_generation_ = 0;
    TabLayoutState layout_state_{};
    // Relayout accounting for T-PERF-RELAYOUT-ON-LOAD-1, only written when
    // HB_DEBUG_LAYOUT_STATE is set.
    uint64_t last_geometry_digest_ = 0;
    int relayout_count_ = 0;
    int relayout_no_op_count_ = 0;
    TabAnimationTicker animation_ticker_{};

    // Document-relative clock (ms) for JS timers (7.3.1). Advanced by the
    // wall-clock delta only while timers are pending (held otherwise so a freshly
    // scheduled timer measures its delay from now), and reset to 0 on navigation
    // so timers die with the document.
    Core::Clock::time_point timer_last_tick_{};
    bool timer_has_tick_ = false;
    double timer_clock_ms_ = 0.0;

    // A URL a script set via location.hash, awaiting the app's URL-bar sync (7.7.3).
    std::optional<std::string> pending_url_bar_update_;

    bool dirty_ = true;
};

}  // namespace Hummingbird::Engine
