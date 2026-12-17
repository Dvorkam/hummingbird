#include "engine/tab/Tab.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <ostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "core/dom/Element.h"
#include "core/platform_api/IGraphicsContext.h"
#include "core/platform_api/IScriptEngine.h"
#include "core/platform_api/InputEvent.h"
#include "core/utils/Log.h"
#include "core/utils/Timing.h"
#include "core/utils/Url.h"
#include "engine/document/DocumentPipeline.h"
#include "engine/resources/ResourceLoader.h"
#include "engine/resources/ResourceRequestPlanner.h"
#include "engine/tab/TabDocumentReadyPolicy.h"
#include "html/HtmlAttributeNames.h"
#include "layout/debug/GeometryDigest.h"
#include "layout/geometry/ScrollRouting.h"
#include "style/types/ComputedStyleNames.h"

namespace Hummingbird {
class IGraphicsContext;
}  // namespace Hummingbird

namespace Hummingbird::Engine {

namespace {
constexpr int kAnimationTickMinIntervalMs = 80;

bool tab_dirty_debug_enabled() {
    static const bool enabled = std::getenv("HB_DEBUG_TAB_DIRTY") != nullptr;
    return enabled;
}

bool layout_state_debug_enabled() {
    static const bool enabled = std::getenv("HB_DEBUG_LAYOUT_STATE") != nullptr;
    return enabled;
}

bool scroll_debug_enabled() {
    static const bool enabled = std::getenv("HB_DEBUG_SCROLL") != nullptr;
    return enabled;
}

void maybe_log_tab_dirty(std::string_view reason, bool dirty) {
    if (!dirty || !tab_dirty_debug_enabled()) {
        return;
    }
    static int log_count = 0;
    ++log_count;
    if (log_count <= 20 || (log_count % 120) == 0) {
        HB_LOG_INFO("[tab-debug] dirty reason=" << reason << " count=" << log_count);
    }
}

std::string describe_box(const Layout::RenderObject& node) {
    const auto* element = dynamic_cast<const DOM::Element*>(node.get_dom_node());
    if (!element) {
        return "<anon>";
    }
    std::string text = "<" + std::string(element->get_tag_name()) + ">";
    if (const auto* id = element->find_attribute(Hummingbird::Html::AttributeNames::Id); id && !id->empty()) {
        text += "#" + *id;
    }
    if (const auto* classes = element->find_attribute(Hummingbird::Html::AttributeNames::Class);
        classes && !classes->empty()) {
        text += "." + *classes;
    }
    return text;
}

// Why a wheel turn did or did not move anything.
//
// "Nothing scrolled" is compatible with three completely different faults: no
// container was under the pointer at all, one was and refused the gesture, or
// one took it and had nowhere to go. Guessing between them from a screenshot
// cost two rounds on the DuckDuckGo results page, so the routing now says what
// it did. Every candidate is listed, including the ones it declined and why —
// the declined ones are usually the answer.
//
// Behind `HB_DEBUG_SCROLL`. It shipped unconditional so the reporter of a live
// scroll bug would not have to reproduce it twice with a flag set; that reason
// expired when the bug was found, and 40 INFO lines per session forever is not
// what the instrument is for.
void log_scroll_routing(const Layout::Point& point, float delta_px,
                        const std::vector<Layout::Scroll::ScrollCandidate>& candidates, const Layout::Point& remaining,
                        const Layout::RenderObject* tree, const TabLayoutState& layout_state,
                        const Layout::Rect& viewport) {
    if (!scroll_debug_enabled()) {
        return;
    }
    static int log_count = 0;
    ++log_count;
    if (log_count > 40 && (log_count % 120) != 0) {
        return;
    }

    std::ostringstream out;
    out << "[scroll] wheel=" << delta_px << " at=(" << point.x << "," << point.y << ")";
    const float max_scroll = std::max(0.0f, layout_state.scroll_extent.height - viewport.height);
    out << " page{scrollable=" << (tree && Layout::Scroll::viewport_is_scrollable(*tree) ? 1 : 0)
        << " y=" << layout_state.scroll_offset.y << " max=" << max_scroll
        << " content_h=" << layout_state.content_height << "}";
    out << " candidates=" << candidates.size();
    for (const auto& candidate : candidates) {
        if (!candidate.node) {
            continue;
        }
        out << " | " << describe_box(*candidate.node) << " " << candidate.absolute.width << "x"
            << candidate.absolute.height << " overflow=" << Css::Names::overflow(candidate.overflow_x) << "/"
            << Css::Names::overflow(candidate.overflow_y) << " range=" << candidate.range.x << "," << candidate.range.y
            << (candidate.eligible ? " ELIGIBLE" : " declined") << " took=" << candidate.taken.y;
    }
    out << " || remaining=" << remaining.y;
    HB_LOG_INFO(out.str());
}

DocumentPipeline::HitTestContext make_hit_test_context(const Layout::Point& point, const Layout::Rect& viewport,
                                                       std::string_view base_url, float scroll_y) {
    return {point, viewport, base_url, scroll_y};
}
}  // namespace

Tab::Tab(std::unique_ptr<INetwork> network, std::unique_ptr<INetwork> fallback_network,
         std::unique_ptr<IResourceProvider> resource_provider, std::unique_ptr<IImageDecoder> image_decoder,
         std::unique_ptr<IScriptEngine> script_engine, std::shared_ptr<Core::CookieJar> cookie_jar,
         std::shared_ptr<Core::StorageManager> storage_manager,
         std::shared_ptr<Core::IdentityPolicyStore> identity_store, std::shared_ptr<Core::HttpCache> http_cache,
         std::shared_ptr<Core::RequestFilter> request_filter)
    : resource_loader_(std::make_unique<ResourceLoader>(
          std::move(network), std::move(fallback_network), std::move(resource_provider), std::move(image_decoder),
          std::move(cookie_jar), std::move(identity_store), std::move(http_cache), std::move(request_filter))),
      storage_manager_(std::move(storage_manager)),
      document_pipeline_(
          std::make_unique<DocumentPipeline>(&resource_loader_->store(), resource_loader_->resource_provider(),
                                             resource_loader_->image_decoder(), std::move(script_engine))) {
    // document.cookie (8.1.5). The Tab is the only layer holding both halves:
    // the profile's shared jar and the URL of the document currently loaded.
    // Reading the URL lazily inside the lambdas is what keeps it correct across
    // navigations without re-wiring anything.
    document_pipeline_->set_cookie_accessors(
        [this]() -> std::string {
            auto* jar = resource_loader_->cookie_jar();
            if (!jar) return {};
            return jar->script_visible_cookies(navigation_lifecycle_.requested_url(), Core::CookieClock::now());
        },
        [this](std::string_view value) {
            auto* jar = resource_loader_->cookie_jar();
            if (!jar) return;
            // The script entry point, never store_from_header: a script may not
            // create, overwrite or delete an HttpOnly cookie (RFC 6265bis non-HTTP
            // API, T-COOKIE-SCRIPT-HTTPONLY-1).
            jar->store_from_script(navigation_lifecycle_.requested_url(), value, Core::CookieClock::now());
        });

    // window.scrollTo / scrollBy / scrollIntoView reaching the PAGE (10.2.2).
    // The document's scroll position lives here rather than on the render tree
    // because it has to survive a rebuild, so a script write has to come back
    // to it — writing the root box directly would be undone by the next sync.
    // TabLayoutState clamps against the real scrollable extent, which is why the
    // sink hands it the raw request rather than a pre-clamped value.
    document_pipeline_->set_viewport_scroll_sink([this](Layout::Point offset) {
        layout_state_.scroll_to(offset);
        document_pipeline_->set_viewport_scroll_offset(layout_state_.scroll_offset);
        mark_dirty("script_scroll");
    });

    // window.localStorage (8.2.2). Same shape as cookies: the manager is shared
    // per profile, the origin is read lazily from the current URL, and an opaque
    // origin (or no manager) yields nullptr so the store degrades to empty.
    document_pipeline_->set_storage_accessor([this]() -> Core::StorageArea* {
        if (!storage_manager_) return nullptr;
        auto origin = Core::Origin::parse(navigation_lifecycle_.requested_url());
        if (!origin) return nullptr;  // opaque origin: no persistent store, per spec
        return &storage_manager_->area_for(*origin);
    });

    // window.sessionStorage (8.2.3). Per-tab and never persisted: the store lives
    // in this Tab's own map, keyed by origin, created lazily. It survives
    // navigation within the tab (the Tab outlives each document) and is dropped
    // when the tab is destroyed — exactly the sessionStorage lifetime. Two tabs
    // therefore see different sessionStorage even on the same origin.
    document_pipeline_->set_session_storage_accessor([this]() -> Core::StorageArea* {
        auto origin = Core::Origin::parse(navigation_lifecycle_.requested_url());
        if (!origin) return nullptr;  // opaque origin: no store, per spec
        return &session_storage_[origin->key()];
    });

    // fetch (9.1.1). The transport answers on its own thread, so the result is
    // QUEUED here and settled on the main thread in tick() — the script engine's
    // context is single-threaded, and settling from the network thread would be
    // a data race on the JS heap. This is the same shape as document and
    // subresource loads, deliberately: one async pattern, not two.
    document_pipeline_->set_url_resolver([this](std::string_view relative) {
        return Core::resolve_url(navigation_lifecycle_.requested_url(), relative);
    });
    document_pipeline_->set_fetch_sink([this](const ScriptFetchRequest& request) -> std::uint64_t {
        if (shutting_down_.load(std::memory_order_relaxed)) return 0;
        const std::uint64_t id = ++next_fetch_id_;
        // The generation stamps which document asked. A response that arrives
        // after a navigation is dropped rather than settled: its promise belongs
        // to a page that no longer exists (see 9.0.2).
        const std::uint64_t generation = fetch_generation_;
        ++script_fetches_in_flight_;
        resource_loader_->fetch_for_script(request, navigation_lifecycle_.requested_url(),
                                           [this, id, generation](ScriptFetchResponse response) {
                                               response.id = id;
                                               std::lock_guard<std::mutex> lock(fetch_mutex_);
                                               if (generation != fetch_generation_) return;
                                               settled_fetches_.push_back(std::move(response));
                                           });
        return id;
    });
}

void Tab::process_settled_fetches(IGraphicsContext& graphics, const Layout::Rect& viewport) {
    std::vector<ScriptFetchResponse> ready;
    {
        std::lock_guard<std::mutex> lock(fetch_mutex_);
        ready.swap(settled_fetches_);
    }
    if (ready.empty()) return;
    // Only current-generation responses reach the queue, so each one here is
    // one of the fetches counted at issue.
    script_fetches_in_flight_ -= std::min(script_fetches_in_flight_, ready.size());

    bool mutated = false;
    for (auto& response : ready) {
        // Settling runs page JS, which may mutate the DOM.
        mutated |= document_pipeline_->settle_fetch(response);
    }
    if (mutated) {
        // Rebuild before marking dirty, exactly as the timer path does. Marking
        // the tab dirty only schedules a REPAINT; without this the repaint draws
        // the render tree built before the continuation ran, so the DOM changes
        // and the screen does not.
        (void)rebuild_document_and_sync_layout(graphics, viewport, "tick:fetch_settled");
        mark_dirty("fetch_settled");
    }
}

Tab::~Tab() {
    shutdown();
}

void Tab::shutdown() {
    if (shutting_down_.exchange(true, std::memory_order_relaxed)) return;
    resource_loader_->shutdown();
}

std::string Tab::initiator_host_for(NavigationSource source) const {
    if (source != NavigationSource::Document) {
        return {};
    }
    // The document currently loaded is the initiator. Must be read BEFORE
    // begin_navigation_session, which switches requested_url() to the target.
    if (auto parts = Core::parse_absolute_url(navigation_lifecycle_.requested_url())) {
        return parts->host;
    }
    return {};
}

std::string Tab::initiator_url_for(NavigationSource source) const {
    // Only a document-initiated navigation carries a referrer; address-bar,
    // bookmark, and history navigations send none. Read BEFORE the session
    // switches requested_url() to the target, same as initiator_host_for.
    if (source != NavigationSource::Document) {
        return {};
    }
    return std::string(navigation_lifecycle_.requested_url());
}

// The loaded document changed its URL in place (pushState/replaceState,
// popstate, a fragment change). One place, because the loader keys the
// document's referrer policy by its URL and must hear of every such move: a
// call site that only told the lifecycle left a single-page app on the default
// policy after its first route change (S076).
void Tab::update_same_document_url(std::string_view url) {
    navigation_lifecycle_.update_same_document_url(url);
    resource_loader_->note_same_document_url(navigation_lifecycle_.requested_url());
}

void Tab::navigate(std::string_view url, NavigationSource source) {
    navigate_with_cache_policy(url, source, ResourceLoader::CachePolicy::Default);
}

void Tab::reload() {
    // Read before begin_navigation_session, which is about to overwrite it.
    const std::string url(navigation_lifecycle_.requested_url());
    if (url.empty()) return;
    // What makes F5 keep meaning something once there is a cache (9.3.1): the
    // document is confirmed with the server before being reused. Conditional, so
    // an unchanged page costs a 304 rather than a full refetch. Subresources are
    // NOT revalidated — see ResourceLoader::navigate for why browsers stopped
    // doing that; `hard_reload` is the one that reaches them.
    navigate_with_cache_policy(url, NavigationSource::User, ResourceLoader::CachePolicy::Revalidate);
}

void Tab::hard_reload() {
    const std::string url(navigation_lifecycle_.requested_url());
    if (url.empty()) return;
    // Ctrl+Shift+R: ignore what is cached for the document and everything on it.
    // This is the answer to "I edited the stylesheet and the page has not
    // changed" — a normal reload would still serve that stylesheet from cache.
    navigate_with_cache_policy(url, NavigationSource::User, ResourceLoader::CachePolicy::Bypass);
}

void Tab::navigate_with_cache_policy(std::string_view url, NavigationSource source,
                                     ResourceLoader::CachePolicy cache_policy) {
    if (shutting_down_.load(std::memory_order_relaxed)) return;

    ResourceLoader::DocumentRequest request{};
    request.initiator_host = initiator_host_for(source);
    request.initiator_url = initiator_url_for(source);
    // Every document-sourced navigation today is a link the user clicked
    // (scripts cannot navigate yet); this is what Sec-Fetch-User reports.
    request.user_activated = source == NavigationSource::Document;
    request.cache_policy = cache_policy;

    begin_navigation_session(url);
    if (!in_history_navigation_) {
        history_.push(std::string(navigation_lifecycle_.requested_url()), document_generation_);
    }
    resource_loader_->navigate(navigation_lifecycle_.requested_url(), request);
}

bool Tab::go_back(IGraphicsContext& graphics, const Layout::Rect& viewport) {
    if (shutting_down_.load(std::memory_order_relaxed) || !history_.can_go_back()) return false;
    navigate_history_entry(history_.go_back(), graphics, viewport);
    return true;
}

bool Tab::go_forward(IGraphicsContext& graphics, const Layout::Rect& viewport) {
    if (shutting_down_.load(std::memory_order_relaxed) || !history_.can_go_forward()) return false;
    navigate_history_entry(history_.go_forward(), graphics, viewport);
    return true;
}

void Tab::navigate_history_entry(const NavigationHistory::Entry& entry, IGraphicsContext& graphics,
                                 const Layout::Rect& viewport) {
    in_history_navigation_ = true;
    const std::string& url = entry.url;
    const std::string_view current = navigation_lifecycle_.requested_url();
    if (entry.document_id != document_generation_) {
        navigate(url);  // a different document: full (re)load
    } else if (!entry.same_document && Core::url_without_fragment(url) == Core::url_without_fragment(current) &&
               Core::url_fragment(url) != Core::url_fragment(current)) {
        // Same document, only the fragment differs: navigate in place (no
        // reload). Kept ahead of the popstate path so hash routing behaves
        // exactly as it did before 9.6.1.
        (void)navigate_fragment(url, graphics, viewport);
    } else {
        // Same document, any other difference — including back onto the
        // document's own entry from a pushed one. No reload: the page's popstate
        // listener is what re-renders.
        apply_history_state(entry, graphics, viewport);
    }
    in_history_navigation_ = false;
}

// Traversal onto a same-document entry: move the tab's URL, hand the state to
// the page, and repaint whatever its popstate listener changed. No document is
// built, which is the observable contract of the History API.
void Tab::apply_history_state(const NavigationHistory::Entry& entry, IGraphicsContext& graphics,
                              const Layout::Rect& viewport) {
    update_same_document_url(entry.url);
    document_pipeline_->set_history_length(history_.size());
    auto result = document_pipeline_->apply_popstate(entry.url, entry.state);
    if (result.mutated) {
        (void)rebuild_document_and_sync_layout(graphics, viewport, "history:popstate_mutation");
    }
    pending_url_bar_update_ = entry.url;
    mark_dirty("history_traversal");
}

void Tab::navigate(const FormSubmission& submission) {
    if (shutting_down_.load(std::memory_order_relaxed)) return;

    ResourceLoader::DocumentRequest request{};
    // A submit always comes from the loaded document. Captured before the
    // session switches to the target URL.
    request.initiator_host = initiator_host_for(NavigationSource::Document);
    request.initiator_url = initiator_url_for(NavigationSource::Document);
    // Submissions reach here only from a key press or a click on a submit
    // control (DocumentEventRouter); there is no script-driven submit().
    request.user_activated = true;

    begin_navigation_session(submission.url);
    if (!in_history_navigation_) {
        history_.push(std::string(navigation_lifecycle_.requested_url()), document_generation_);
    }

    if (submission.method == FormSubmitMethod::Post) {
        request.method = ResourceLoader::DocumentRequest::Method::Post;
        request.body = submission.body;
        request.content_type = submission.content_type;
    }
    resource_loader_->navigate(navigation_lifecycle_.requested_url(), request);
}

bool Tab::tick(IGraphicsContext& graphics, const Layout::Rect& viewport, Core::Clock::time_point now) {
    if (shutting_down_.load(std::memory_order_relaxed)) return false;

    consume_pending_resources(graphics, viewport);
    process_settled_fetches(graphics, viewport);
    process_script_history_change();
    process_script_history_traversal(graphics, viewport);
    apply_extension_css_if_needed(graphics, viewport);
    relayout_if_viewport_changed(graphics, viewport);
    process_animation_updates();
    process_scheduled_scripts(graphics, viewport, now);
    process_script_url_change();

    bool dirty = dirty_;
    dirty_ = false;
    return dirty;
}

void Tab::apply_extension_css_if_needed(IGraphicsContext& graphics, const Layout::Rect& viewport) {
    if (extension_css_dirty_ && document_pipeline_->has_dom_tree()) {
        document_pipeline_->set_extension_style_blocks(extension_style_blocks_);
        (void)rebuild_document_and_sync_layout(graphics, viewport, "tick:extension_css");
        extension_css_dirty_ = false;
        mark_dirty("extension_css");
    }
}

void Tab::relayout_if_viewport_changed(IGraphicsContext& graphics, const Layout::Rect& viewport) {
    if (document_pipeline_->has_render_tree()) {
        if (layout_state_.viewport_changed(viewport)) {
            if (document_pipeline_->needs_restyle_for_viewport(viewport)) {
                // Crossing a @media breakpoint changes which rules apply;
                // a plain relayout would keep the old styles (T-MEDIA-RESIZE-1).
                (void)rebuild_document_and_sync_layout(graphics, viewport, "tick:viewport_breakpoint");
            } else {
                document_pipeline_->relayout(graphics, viewport);
                update_layout_state(viewport, "tick:viewport_changed");
            }
            mark_dirty("viewport_changed");
        }
    }
}

void Tab::process_animation_updates() {
    if (advance_animation_tick()) {
        mark_dirty("animation_frame_advanced");
    }
}

bool Tab::advance_animation_tick() {
    auto ready_delta_ms = animation_ticker_.consume_ready_delta_ms(kAnimationTickMinIntervalMs);
    if (!ready_delta_ms.has_value()) {
        return false;
    }

    // An animation advancing needs a REPAINT, nothing more: the render tree holds
    // a handle, and resolving it at paint time already yields the current frame.
    // This used to re-point every image in the tree on every tick, which is both
    // the work this refactor deletes and the window the use-after-free lived in
    // (T-RESOURCE-REF-1).
    return resource_loader_->store().tick_animations(*ready_delta_ms) && document_pipeline_->has_render_tree();
}

void Tab::process_scheduled_scripts(IGraphicsContext& graphics, const Layout::Rect& viewport,
                                    Core::Clock::time_point now) {
    // Scroll events first, and OUTSIDE the timer gate below: a page can scroll
    // with no timer or animation frame pending at all, and gating this on those
    // would mean a wheel turn fires `scroll` only if something else happened to
    // be scheduled. This is the once-per-frame flush, so it is also the throttle
    // (story 10.2.2).
    if (document_pipeline_->has_dom_tree()) {
        const auto scroll_result = document_pipeline_->dispatch_scroll_events();
        if (scroll_result.handled) {
            // `handled` means SOME container moved this frame, not that a script
            // moved it: the wheel paths already invalidate (Tab::scroll_at for a
            // pane, the viewport-offset check for the page), so for those this is
            // redundant but free. The case it exists for is a script write, which
            // moves a pane's render object directly and reaches neither path —
            // the retained display list is keyed on VIEWPORT scroll, so an
            // inner-pane move otherwise keeps painting the old position
            // indefinitely. Deliberately not narrowed to script writes: a
            // condition that has to enumerate every way a box can move is the
            // kind that goes stale the next time one is added.
            document_pipeline_->invalidate_display_list();
            mark_dirty("script_pane_scroll");
        }
        if (scroll_result.mutated) {
            (void)rebuild_document_and_sync_layout(graphics, viewport, "tick:scroll_listener_mutation");
            mark_dirty("scroll_listener_mutation");
        }
    }

    const bool active = document_pipeline_->has_dom_tree() && (document_pipeline_->has_pending_timers() ||
                                                               document_pipeline_->has_pending_animation_frames());
    if (!timer_has_tick_ || !active) {
        // First tick, or idle: hold the clock and keep the baseline current so a
        // newly scheduled timer/frame measures its delay from now, not document load.
        timer_last_tick_ = now;
        timer_has_tick_ = true;
        if (!active) return;
    }
    timer_clock_ms_ += Core::duration_ms(timer_last_tick_, now);
    timer_last_tick_ = now;

    // requestAnimationFrame callbacks run once per frame before paint; timers are
    // ordinary tasks. Run the frame callbacks first, then any due timers.
    const auto frames = document_pipeline_->run_animation_frames(timer_clock_ms_);
    const auto timers = document_pipeline_->run_timers(timer_clock_ms_);
    if (frames.mutated || timers.mutated) {
        (void)rebuild_document_and_sync_layout(graphics, viewport, "tick:scheduled_script_mutation");
        mark_dirty("scheduled_script_mutation");
    }

    // A callback whose only effect is a scroll write (`pane.scrollTop = 0` in a
    // timer or animation frame) is not a DOM mutation, and the flush above has
    // already run, so nothing else in this tick would repaint it: the move
    // would show one tick late (T-M10-REVIEW-SCHEDULED-SCROLL-1). Repaint it
    // now WITHOUT dispatching. The flush stays first because HTML's "update the
    // rendering" runs the scroll steps before the animation-frame callbacks, so
    // a rAF requested by a scroll listener (`scroll -> requestAnimationFrame`)
    // runs in the same frame as the wheel turn that caused it. This write's
    // `scroll` event fires at the next tick's flush, which is the frame the
    // spec gives a callback's scroll. The query only diffs positions; it fires
    // nothing and records nothing, and it costs one render-tree walk, paid only
    // on ticks where a callback actually ran. Like the flush, it covers every
    // way a box can move rather than enumerating script writes.
    if ((frames.fired || timers.fired) && document_pipeline_->has_unflushed_scroll()) {
        document_pipeline_->invalidate_display_list();
        mark_dirty("scheduled_script_scroll");
    }
}

const Layout::RenderObject* Tab::render_root() const {
    return document_pipeline_->render_root();
}

size_t Tab::style_layout_pass_count() const {
    return document_pipeline_->style_layout_pass_count();
}

void Tab::set_scroll_indicators_visible(bool visible) {
    document_pipeline_->set_scroll_indicators_visible(visible);
}

Tab::LoadProgress Tab::load_progress() const {
    LoadProgress progress;
    progress.document_ready = document_pipeline_->has_render_tree();
    progress.document_failed = document_failed_;
    progress.load_event_dispatched = load_event_dispatched_;
    progress.resources_in_flight = resource_loader_->store().in_flight_count();
    progress.script_fetches_in_flight = script_fetches_in_flight_;
    return progress;
}

// history.pushState / replaceState (9.6.1): record the entry and move the URL
// bar, without touching the document. Drained next to the location-change path
// because they are the same kind of event — a script changing the address of a
// document that stays loaded.
void Tab::process_script_history_change() {
    while (auto change = document_pipeline_->consume_history_change()) {
        update_same_document_url(change->url);
        if (change->replace) {
            history_.replace_current(change->url, change->state, document_generation_);
        } else {
            history_.push_same_document(change->url, change->state, document_generation_);
        }
        document_pipeline_->set_history_length(history_.size());
        pending_url_bar_update_ = change->url;
        mark_dirty("script_history_change");
    }
}

// history.back()/forward()/go(n). The binding only records the delta; traversal
// belongs here, where the stack and the graphics context both live. Applied one
// step at a time through the same path the chrome buttons use, so a script
// traversal and a user traversal cannot diverge.
void Tab::process_script_history_traversal(IGraphicsContext& graphics, const Layout::Rect& viewport) {
    auto delta = document_pipeline_->consume_history_delta();
    if (!delta) return;
    for (int i = 0; i < *delta; ++i) {
        if (!go_forward(graphics, viewport)) break;
    }
    for (int i = 0; i > *delta; --i) {
        if (!go_back(graphics, viewport)) break;
    }
}

void Tab::process_script_url_change() {
    // A script assigned location.hash (7.7.3): reflect it in the tab's requested
    // URL in place (no reload) and queue the URL-bar text for the app.
    if (auto url = document_pipeline_->consume_location_change()) {
        update_same_document_url(*url);
        if (!in_history_navigation_) {
            history_.push(*url, document_generation_);  // JS hash routing is an entry too (7.6.1)
        }
        pending_url_bar_update_ = std::move(url);
        mark_dirty("script_location_change");
    }
}

std::optional<std::string> Tab::consume_url_bar_update() {
    std::optional<std::string> out = std::move(pending_url_bar_update_);
    pending_url_bar_update_.reset();
    return out;
}

void Tab::paint(IGraphicsContext& graphics, const Layout::Rect& viewport, bool debug_outlines) {
    if (!document_pipeline_->has_render_tree()) return;
    graphics.set_text_cache_owner(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(this)));
    DocumentPipeline::PaintContext context{viewport, debug_outlines, layout_state_.scroll_offset.y};
    document_pipeline_->paint(graphics, context);
    graphics.set_text_cache_owner(0);
}

void Tab::paint_controls(IGraphicsContext& graphics, const Layout::Rect& viewport) {
    if (!document_pipeline_->has_render_tree()) return;
    graphics.set_text_cache_owner(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(this)));
    DocumentPipeline::PaintContext context{viewport, false, layout_state_.scroll_offset.y};
    document_pipeline_->paint_controls(graphics, context, true);
    graphics.set_text_cache_owner(0);
}

std::optional<std::string> Tab::hit_test_link(const Layout::Point& point, const Layout::Rect& viewport) const {
    return document_pipeline_->hit_test_link(
        make_hit_test_context(point, viewport, navigation_lifecycle_.requested_url(), layout_state_.scroll_offset.y));
}

std::optional<std::string> Tab::inspect_at(const Layout::Point& point, const Layout::Rect& viewport) const {
    return document_pipeline_->inspect_at(
        make_hit_test_context(point, viewport, navigation_lifecycle_.requested_url(), layout_state_.scroll_offset.y));
}

Tab::ClickResult Tab::dispatch_click(const Layout::Point& point, const Layout::Rect& viewport,
                                     IGraphicsContext& graphics, int click_count) {
    auto context =
        make_hit_test_context(point, viewport, navigation_lifecycle_.requested_url(), layout_state_.scroll_offset.y);
    context.click_count = click_count;
    auto result = document_pipeline_->dispatch_click(context);
    if (result.mutated) {
        (void)rebuild_document_and_sync_layout(graphics, viewport, "dispatch_click:script_mutation");
        mark_dirty();
    }
    return {result.handled, result.mutated, result.default_prevented};
}

std::optional<FormSubmission> Tab::submit_form_at(const Layout::Point& point, const Layout::Rect& viewport) const {
    return document_pipeline_->submit_form_at(
        make_hit_test_context(point, viewport, navigation_lifecycle_.requested_url(), layout_state_.scroll_offset.y));
}

bool Tab::focus_input_at(const Layout::Point& point, const Layout::Rect& viewport) {
    return document_pipeline_->focus_input_at(
        make_hit_test_context(point, viewport, navigation_lifecycle_.requested_url(), layout_state_.scroll_offset.y));
}

bool Tab::clear_input_focus() {
    return document_pipeline_->clear_input_focus();
}

bool Tab::set_control_interaction_at(const Layout::Point& point, const Layout::Rect& viewport) {
    return document_pipeline_->set_control_interaction_at(
        make_hit_test_context(point, viewport, navigation_lifecycle_.requested_url(), layout_state_.scroll_offset.y));
}

bool Tab::clear_control_interaction() {
    return document_pipeline_->clear_control_interaction();
}

bool Tab::refresh_styles_for_interaction(IGraphicsContext& graphics, const Layout::Rect& viewport) {
    if (!document_pipeline_->has_dom_tree()) {
        return false;
    }
    return rebuild_document_and_sync_layout(graphics, viewport, "refresh_styles_for_interaction");
}

bool Tab::has_focused_input() const {
    return document_pipeline_->has_focused_input();
}

bool Tab::handle_text_input(std::string_view text) {
    auto result = document_pipeline_->handle_text_input(text);
    return result.handled;
}

Tab::KeyResult Tab::handle_key_down(const InputEvent& event) {
    auto result = document_pipeline_->handle_key_down(event, navigation_lifecycle_.requested_url());
    return {result.handled, result.needs_repaint, result.mutated, std::move(result.submitted_form)};
}

Tab::KeyResult Tab::handle_key_up(const InputEvent& event) {
    auto result = document_pipeline_->handle_key_up(event);
    // keyup has no default action; a listener may still have mutated the DOM.
    return {result.mutated, result.needs_repaint, result.mutated, std::move(result.submitted_form)};
}

Tab::SubmitResult Tab::dispatch_submit(const DOM::Element* form) {
    auto result = document_pipeline_->dispatch_submit(form);
    return {result.default_prevented, result.mutated};
}

Tab::FragmentResult Tab::navigate_fragment(std::string_view url, IGraphicsContext& graphics,
                                           const Layout::Rect& viewport) {
    auto result = document_pipeline_->navigate_fragment(url);
    if (result.hash_changed) {
        // Same-document fragment nav: keep the tab's requested URL in sync so
        // back/forward history and the URL bar reflect it (7.7.3 mirror of the
        // click path's URL-bar update).
        update_same_document_url(url);
        if (!in_history_navigation_) {
            history_.push(std::string(url), document_generation_);  // fragment routes are entries too (7.6.1)
        }
    }
    if (result.mutated) {
        (void)rebuild_document_and_sync_layout(graphics, viewport, "navigate_fragment:hashchange_mutation");
        mark_dirty();
    }
    // Story 10.2.2: land on the target. AFTER any hashchange rebuild, because a
    // listener that rewrites the page moves the very box we are scrolling to —
    // scrolling first would aim at geometry that no longer exists.
    //
    // Routed through scrollIntoView rather than a document offset so a target
    // inside a pane scrolls THAT pane. Wikipedia's ToC is the case: its article
    // sits in its own scroll container, and moving the document does nothing.
    if (document_pipeline_->scroll_to_fragment(url)) {
        mark_dirty("navigate_fragment:scroll");
    }
    return {result.hash_changed, result.mutated};
}

std::optional<std::string> Tab::focused_input_value() const {
    return document_pipeline_->focused_input_value();
}

std::optional<std::string> Tab::consume_navigation_commit_url() {
    return navigation_lifecycle_.consume_pending_commit_url();
}

bool Tab::insert_extension_css(std::string_view css_text) {
    if (css_text.empty()) {
        return false;
    }
    auto [it, inserted] = extension_style_block_keys_.insert(std::string(css_text));
    if (!inserted) {
        return true;
    }
    extension_style_blocks_.push_back(*it);
    extension_css_dirty_ = true;
    mark_dirty();
    return true;
}

std::optional<ResourceView> Tab::resource_view(std::string_view url, ResourceType type) const {
    return resource_loader_->view(url, type);
}

void Tab::scroll_at(const Layout::Point& point, float delta_px, const Layout::Rect& viewport) {
    // The gesture goes to the innermost scrollable box under the pointer, and
    // whatever that box cannot absorb chains outward (story 10.2.1.4). The
    // remainder scrolls the document, which is the outermost link in that chain
    // — it stays in TabLayoutState rather than on the render tree because the
    // document's scroll position has to survive render-tree rebuilds.
    auto* tree = document_pipeline_->render_tree_for_scroll();
    Layout::Point remaining{0.0f, -delta_px};  // wheel delta is inverted: up scrolls content down
    bool a_pane_took_it = false;
    std::vector<Layout::Scroll::ScrollCandidate> trace;
    if (tree) {
        const Layout::Point before = remaining;
        remaining = Layout::Scroll::scroll_at(*tree, point, remaining, viewport, &trace);
        a_pane_took_it = remaining.y != before.y;
    }
    log_scroll_routing(point, delta_px, trace, remaining, tree, layout_state_, viewport);

    // Scroll latching. A gesture belongs to the box it STARTED on: while the
    // user keeps scrolling, reaching that box's end must not hand the rest to
    // the page. Browsers all do this, and without it a short pane scrolls to its
    // end and jerks the page in the same gesture — which is exactly how this
    // read when first tried on the demo page.
    //
    // Chaining still happens, just not mid-gesture: pause, scroll again, and the
    // page moves. The latch is time-based rather than a held pointer, because a
    // render-tree rebuild between ticks would leave a stored RenderObject*
    // dangling — the hazard T-RESOURCE-REF-1 was about.
    const auto now = Core::Clock::now();
    constexpr double kLatchWindowMs = 250.0;
    const bool continuing = latched_to_pane_ && Core::duration_ms(last_wheel_time_, now) < kLatchWindowMs;
    last_wheel_time_ = now;

    if (a_pane_took_it) {
        latched_to_pane_ = true;
        // The retained display list is keyed on the VIEWPORT's scroll offset,
        // which has not moved — so without dropping it here the pane scrolls in
        // the model and nothing is redrawn. It looked exactly like scrolling
        // being ignored, right up until an unrelated page scroll invalidated the
        // list and the pane jumped to where it had already been.
        document_pipeline_->invalidate_display_list();
        mark_dirty("scroll_at");
        return;
    }
    if (continuing) {
        // Latched to a pane that is now at its limit: swallow the rest rather
        // than letting it escape to the page mid-gesture.
        mark_dirty("scroll_at");
        return;
    }
    latched_to_pane_ = false;
    if (remaining.y != 0.0f && page_may_scroll()) {
        scroll_by(-remaining.y, viewport.height);
        return;
    }
    mark_dirty("scroll_at");
}

bool Tab::page_may_scroll() const {
    const auto* tree = document_pipeline_->render_root();
    return !tree || Layout::Scroll::viewport_is_scrollable(*tree);
}

bool Tab::scroll_page_by(float delta_px, float viewport_height) {
    if (!page_may_scroll()) return false;
    scroll_by(delta_px, viewport_height);
    return true;
}

bool Tab::scroll_page_to(float y, float viewport_height) {
    if (!page_may_scroll()) return false;
    layout_state_.scroll_to(y, viewport_height);
    document_pipeline_->set_viewport_scroll_offset(layout_state_.scroll_offset);
    mark_dirty();
    return true;
}

void Tab::scroll_by(float delta_px, float viewport_height) {
    layout_state_.scroll_by(delta_px, viewport_height);
    document_pipeline_->set_viewport_scroll_offset(layout_state_.scroll_offset);
    mark_dirty();
    if (tab_dirty_debug_enabled()) {
        HB_LOG_INFO("[tab-debug] scroll_by delta_px=" << delta_px << " viewport_h=" << viewport_height
                                                      << " new_scroll_y=" << layout_state_.scroll_offset.y
                                                      << " content_h=" << layout_state_.content_height);
    }
}

void Tab::consume_pending_resources(IGraphicsContext& graphics, const Layout::Rect& viewport) {
    auto result = resource_loader_->consume_pending_updates();
    if (result.pending_count == 0) return;

    if (result.is_ready(ResourceType::Document)) {
        handle_document_ready(result.document_url, result.effective_url, result.document_error, graphics, viewport);
        return;
    }
    // A document update that is not ready is a navigation that failed with no
    // page to show (the loader refused the scheme, or a built-in page had no
    // body). Nothing else will arrive for it, so say so rather than leave the
    // tab looking as if it were still loading.
    if (!result.document_url.empty() && result.document_url == navigation_lifecycle_.requested_url()) {
        document_failed_ = true;
    }
    process_incremental_resource_updates(result, graphics, viewport);
}

void Tab::process_incremental_resource_updates(const ResourceLoader::BatchResult& batch, IGraphicsContext& graphics,
                                               const Layout::Rect& viewport) {
    const bool stylesheet_ready = batch.is_ready(ResourceType::Stylesheet);
    const bool font_ready = batch.is_ready(ResourceType::Font);
    const bool image_ready = batch.is_ready(ResourceType::Image);
    if (stylesheet_ready && document_pipeline_->has_dom_tree()) {
        sync_extension_styles_before_stylesheet_update();
        handle_stylesheet_ready(graphics, viewport);
    }
    // A newly-arrived web font changes text metrics/rendering: re-apply styles so
    // the font resolver picks up the now-cached bytes, then relayout (FOUT).
    if (font_ready && !stylesheet_ready && document_pipeline_->has_dom_tree()) {
        (void)rebuild_document_and_sync_layout(graphics, viewport, "font_ready");
        mark_dirty("font_ready");
    }
    if (image_ready && document_pipeline_->has_render_tree()) {
        handle_image_ready(graphics, viewport);
    }
    // Checked on every batch (not just script arrivals) so a failed fetch —
    // which sets no ready flag — still unblocks deferred execution.
    if (scripts_pending_) {
        maybe_run_deferred_scripts(graphics, viewport);
    }
}

void Tab::maybe_run_deferred_scripts(IGraphicsContext& graphics, const Layout::Rect& viewport) {
    if (!document_pipeline_->has_dom_tree()) return;
    if (!all_external_scripts_resolved()) return;
    scripts_pending_ = false;

    const auto scripts_start = Core::Clock::now();
    const bool mutated = run_document_scripts_now();
    HB_LOG_INFO("[perf] deferred run_scripts ms=" << Core::duration_ms(scripts_start, Core::Clock::now())
                                                  << " mutated=" << mutated);
    if (mutated) {
        (void)rebuild_document_and_sync_layout(graphics, viewport, "scripts_ready:mutation");
    }
    apply_load_mutations_after_document_ready(graphics, viewport);
    mark_dirty("scripts_ready");
}

bool Tab::all_external_scripts_resolved() const {
    for (const auto& src : document_pipeline_->external_script_srcs()) {
        auto resolved = ResourceRequestPlanning::resolve_request_url(navigation_lifecycle_.requested_url(), src);
        if (resolved.key.empty()) continue;
        const auto* entry = resource_loader_->find(resolved.key, ResourceType::Script);
        if (!entry) continue;  // never registered (rejected url) — nothing to wait for
        if (entry->state == ResourceState::Requested || entry->state == ResourceState::Loading) {
            return false;
        }
    }
    return true;
}

bool Tab::run_document_scripts_now() {
    // Point window.location at the document URL before any script reads it (7.2.5).
    document_pipeline_->set_location(navigation_lifecycle_.requested_url());
    // Anything the document's own scripts fetch is part of the load the user
    // asked for, so it inherits the navigation's cache policy; the window
    // closes below, once they have run (T-NET-RELOAD-FETCH-POLICY-1).
    const bool mutated = document_pipeline_->run_scripts([this](std::string_view src) -> ExternalScriptSource {
        ExternalScriptSource source;
        auto resolved = ResourceRequestPlanning::resolve_request_url(navigation_lifecycle_.requested_url(), src);
        if (resolved.key.empty()) return source;
        const auto* entry = resource_loader_->find(resolved.key, ResourceType::Script);
        if (!entry) return source;
        if (entry->state == ResourceState::Blocked) {
            source.blocked_by_filter = true;
            return source;
        }
        if (entry->state != ResourceState::Ready) return source;
        source.body = std::string_view(entry->body);
        return source;
    });
    // The load is over as far as cache policy is concerned. A fetch fired later
    // — from a timer, a promise continuation, a click — is not part of what the
    // user reloaded, so a reload must not still be governing it.
    resource_loader_->end_navigation_script_phase();
    return mutated;
}

void Tab::sync_extension_styles_before_stylesheet_update() {
    if (!extension_css_dirty_) {
        return;
    }
    document_pipeline_->set_extension_style_blocks(extension_style_blocks_);
    extension_css_dirty_ = false;
}

void Tab::handle_document_ready(std::string_view document_url, std::string_view effective_url,
                                NetworkError document_error, IGraphicsContext& graphics, const Layout::Rect& viewport) {
    navigation_lifecycle_.update_from_document_ready(*resource_loader_, effective_url, document_error);
    document_failed_ = document_error != NetworkError::None;
    auto document_body = resolve_document_ready_body(document_url);
    if (!document_body.has_value()) {
        return;
    }

    const auto rebuild_start = Core::Clock::now();
    HB_LOG_INFO("[pipeline] html size: " << document_body->size());
    if (!prepare_document_from_response(*document_body)) {
        return;
    }
    // Record this navigation so links pointing back at it style as :visited
    // (T-HIST-1). Both the requested and post-redirect URLs count, since an
    // anchor may resolve to either.
    document_pipeline_->mark_url_visited(navigation_lifecycle_.requested_url());
    document_pipeline_->mark_url_visited(effective_url);
    rebuild_after_document_ready(graphics, viewport);
    HB_LOG_INFO("[pipeline] render tree root children: " << document_pipeline_->render_tree_children());
    mark_dirty("document_ready");
    const auto rebuild_end = Core::Clock::now();
    HB_LOG_INFO("[perf] document rebuild ms=" << Core::duration_ms(rebuild_start, rebuild_end));
}

std::optional<std::string_view> Tab::resolve_document_ready_body(std::string_view document_url) const {
    const auto* entry = resource_loader_->find(document_url, ResourceType::Document);
    if (!entry) {
        return std::nullopt;
    }
    return entry->body;
}

void Tab::rebuild_after_document_ready(IGraphicsContext& graphics, const Layout::Rect& viewport) {
    // Sub-timers bracket every step so a stall inside the rebuild span is
    // attributable from logs alone (the 21s DDG freeze hid between these).
    auto timed = [](const char* label, auto&& fn) {
        const auto start = Core::Clock::now();
        fn();
        HB_LOG_INFO("[perf] rebuild step " << label << " ms=" << Core::duration_ms(start, Core::Clock::now()));
    };

    TabDocumentReadyPolicy::log_discovered_resources(*document_pipeline_);
    timed("request_resources", [&] {
        TabDocumentReadyPolicy::request_discovered_resources(*resource_loader_, *document_pipeline_,
                                                             navigation_lifecycle_.requested_url());
    });
    bool has_render_tree = false;
    timed("build_and_layout", [&] {
        has_render_tree = rebuild_document_and_sync_layout(graphics, viewport, "handle_document_ready:initial_build");
    });
    if (has_render_tree) {
        timed("autofocus", [&] { apply_autofocus_after_rebuild(); });
    }
    // The load event fires only after every document-order script has run;
    // with external scripts still in flight it is dispatched from
    // maybe_run_deferred_scripts instead.
    if (!scripts_pending_) {
        timed("load_mutations", [&] { apply_load_mutations_after_document_ready(graphics, viewport); });
    }
}

void Tab::handle_stylesheet_ready(IGraphicsContext& graphics, const Layout::Rect& viewport) {
    const auto style_update_start = Core::Clock::now();
    (void)rebuild_document_and_sync_layout(graphics, viewport, "handle_stylesheet_ready");
    const auto style_update_end = Core::Clock::now();
    HB_LOG_INFO("[perf] stylesheet update ms=" << Core::duration_ms(style_update_start, style_update_end));
    mark_dirty("stylesheet_ready");
}

void Tab::handle_image_ready(IGraphicsContext& graphics, const Layout::Rect& viewport) {
    const auto image_update_start = Core::Clock::now();
    // Newly decoded pixels give a replaced element its intrinsic size, so the
    // arrival itself is the relayout trigger. It no longer depends on a pointer
    // having changed — the handle was bound when the tree was built and did not
    // move, which is the point of it.
    const bool updated = document_pipeline_->update_image_resources(navigation_lifecycle_.requested_url());

    // The arrival is the TRIGGER, not the evidence. An image whose decoded size
    // matches the size its box was already laid out at cannot move anything, so
    // the only work it needs is a REPAINT — which `mark_dirty` below asks for
    // either way.
    //
    // Measured before building this: 9 of 21 image-driven relayouts in one
    // browsing session changed no geometry, costing 613ms
    // (T-PERF-RELAYOUT-ON-LOAD-1). The share grows as more images reserve their
    // space from `width`/`height` attributes, because a correctly reserved box
    // does not move when the real pixels match what was reserved.
    //
    // This is the cheap first slice of SCOPING, not of coalescing. The same
    // measurement showed coalescing is worth about 12% and the whole-document
    // relayout of an unchanged tree is where the rest sits.
    const bool needs_layout = document_pipeline_->replaced_content_resize_pending(graphics);
    if (needs_layout) {
        document_pipeline_->relayout(graphics, viewport);
        update_layout_state(viewport, "handle_image_ready:relayout");
    } else {
        // Skipping the relayout must not skip what the relayout did for PAINT:
        // it was the only thing dropping the retained display list. That list
        // is recorded from what is decoded at the time — a background image
        // that has not arrived records no command at all (its destination rect
        // needs the intrinsic size), and an <img> records its placeholder — so
        // replaying it after the pixels land redraws the frame without them,
        // however often `mark_dirty` asks. A window paints as soon as the
        // document is laid out, so a CSS background, which can never resize a
        // box, stayed invisible until something unrelated rebuilt the tree
        // (html.duckduckgo.com: no logo until the search field was clicked).
        // Headless output never showed it, because it paints once, after the
        // page has gone idle.
        document_pipeline_->invalidate_display_list();
    }
    const auto image_update_end = Core::Clock::now();
    HB_LOG_INFO("[perf] image update ms=" << Core::duration_ms(image_update_start, image_update_end)
                                          << " updated=" << updated << (needs_layout ? " relayout" : " SKIPPED"));
    mark_dirty("image_ready");
}

bool Tab::prepare_document_from_response(std::string_view html) {
    if (!document_pipeline_->parse_html(html)) {
        return false;
    }
    navigation_lifecycle_.set_pending_commit_url();
    document_pipeline_->set_extension_style_blocks(extension_style_blocks_);
    extension_css_dirty_ = false;

    // External <script src> bodies must be fetched before any script runs so
    // inline and external scripts execute in document order (7.0.1). Asset- or
    // failed-synchronously resources resolve immediately; network fetches
    // arrive via the pending-update queue, so execution (and the load event,
    // see rebuild_after_document_ready) defers to maybe_run_deferred_scripts.
    const auto external_srcs = document_pipeline_->external_script_srcs();
    if (!external_srcs.empty()) {
        resource_loader_->request_scripts(external_srcs, navigation_lifecycle_.requested_url());
    }
    if (!all_external_scripts_resolved()) {
        scripts_pending_ = true;
        return true;
    }
    const auto scripts_start = Core::Clock::now();
    (void)run_document_scripts_now();
    HB_LOG_INFO("[perf] rebuild step run_scripts ms=" << Core::duration_ms(scripts_start, Core::Clock::now()));
    return true;
}

void Tab::apply_load_mutations_after_document_ready(IGraphicsContext& graphics, const Layout::Rect& viewport) {
    auto load_result = document_pipeline_->dispatch_load();
    load_event_dispatched_ = true;
    if (!load_result.mutated) {
        return;
    }

    if (rebuild_document_and_sync_layout(graphics, viewport, "handle_document_ready:load_mutation")) {
        apply_autofocus_after_rebuild();
    }
    mark_dirty();
}

void Tab::apply_autofocus_after_rebuild() {
    if (document_pipeline_->focus_autofocus_input()) {
        mark_dirty();
    }
}

void Tab::mark_dirty(std::string_view reason) {
    const bool was_dirty = dirty_;
    dirty_ = true;
    if (!reason.empty() && !was_dirty) {
        maybe_log_tab_dirty(reason, dirty_);
    }
}

bool Tab::rebuild_document_and_sync_layout(IGraphicsContext& graphics, const Layout::Rect& viewport,
                                           std::string_view reason) {
    bool has_render_tree =
        document_pipeline_->rebuild_and_layout(graphics, viewport, navigation_lifecycle_.requested_url());
    // Every rebuild requests the background images its computed styles now
    // reference: interaction restyles can switch a node to an image that was
    // not discoverable at load time (DDG's loupe swaps white<->gray with
    // :focus, and autofocus means only one variant exists at load). The
    // resource store dedupes, so re-requesting known URLs is a no-op.
    resource_loader_->request_images(document_pipeline_->background_image_links(),
                                     navigation_lifecycle_.requested_url());
    // @font-face web fonts the just-applied styles reference; the store dedupes,
    // so re-requesting known urls each rebuild is a no-op (T-FONT-FACE-1).
    resource_loader_->request_fonts(document_pipeline_->font_requests(), navigation_lifecycle_.requested_url());
    if (has_render_tree) {
        update_layout_state(viewport, reason);
    }
    return has_render_tree;
}

void Tab::begin_navigation_session(std::string_view url) {
    // A new document is loading, so every history entry recorded from here on
    // belongs to it. Traversal compares against this to decide reload vs
    // popstate (9.6.1), which is the same question the fetch generation answers
    // for in-flight responses.
    ++document_generation_;
    navigation_lifecycle_.begin_navigation_from_input(url);
    reset_document_state();
}

void Tab::reset_document_state() {
    {
        // Retire every in-flight fetch (9.1.1). Bumping the generation makes any
        // response still in transit unroutable, and clearing the queue drops any
        // that already landed but were not settled before the navigation. The
        // script engine drops its side in reset_bindings; both halves are needed,
        // because a response can be sitting in either place.
        std::lock_guard<std::mutex> lock(fetch_mutex_);
        ++fetch_generation_;
        settled_fetches_.clear();
    }
    script_fetches_in_flight_ = 0;
    load_event_dispatched_ = false;
    document_failed_ = false;
    document_pipeline_->reset();
    resource_loader_->reset();
    layout_state_.reset();
    navigation_lifecycle_.clear_pending_commit_url();
    animation_ticker_.reset();
    timer_has_tick_ = false;
    timer_clock_ms_ = 0.0;
    scripts_pending_ = false;
    mark_dirty();
}

void Tab::update_layout_state(const Layout::Rect& viewport, std::string_view reason) {
    float old_content_height = layout_state_.content_height;
    float old_scroll_y = layout_state_.scroll_offset.y;
    layout_state_.update(viewport, document_pipeline_->viewport_scroll_extent(viewport),
                         document_pipeline_->content_height());
    document_pipeline_->sync_viewport_scroll(viewport, layout_state_.scroll_offset);
    mark_dirty();

    // Did this whole-document relayout CHANGE anything?
    //
    // T-PERF-RELAYOUT-ON-LOAD-1 measured ten to thirty layouts per page load
    // and named two candidate levers, coalescing arrivals per tick or scoping
    // to the changed subtree. They fix different things and the pass count
    // cannot tell them apart: a pass that produces identical geometry is pure
    // waste that coalescing removes, while a pass that changes one subtree is
    // what scoping is for. So count them separately before choosing.
    //
    // Under the same flag as the rest of the layout-state tracing, and O(N)
    // over the tree only when that flag is on.
    if (layout_state_debug_enabled()) {
        if (auto* tree = document_pipeline_->render_tree_for_scroll()) {
            const uint64_t digest = Layout::Debug::geometry_digest(*tree);
            const bool changed = digest != last_geometry_digest_;
            ++relayout_count_;
            if (!changed) ++relayout_no_op_count_;
            last_geometry_digest_ = digest;
            HB_LOG_INFO("[perf] relayout #" << relayout_count_ << " reason=" << reason
                                            << (changed ? " CHANGED" : " no-op") << " no_ops=" << relayout_no_op_count_
                                            << "/" << relayout_count_);
        }
    }
    if (layout_state_debug_enabled()) {
        const float max_scroll = std::max(0.0f, layout_state_.scroll_extent.height - viewport.height);
        HB_LOG_INFO("[layout-debug] reason="
                    << reason << " viewport_h=" << viewport.height << " content_h_old=" << old_content_height
                    << " content_h_new=" << layout_state_.content_height << " scroll_old=" << old_scroll_y
                    << " scroll_new=" << layout_state_.scroll_offset.y << " max_scroll=" << max_scroll);
    }
}

bool Tab::allow_insecure_for_current_host() {
    return navigation_lifecycle_.allow_insecure_for_current_host(*resource_loader_);
}

}  // namespace Hummingbird::Engine
