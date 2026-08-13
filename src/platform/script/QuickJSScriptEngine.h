#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "platform/script/ScriptEngineBase.h"

extern "C" {
#include <quickjs.h>
}

namespace Hummingbird::DOM {
class Node;
class Element;
}  // namespace Hummingbird::DOM

namespace Hummingbird::Platform {

class QuickJSScriptEngine final : public ScriptEngineBase {
public:
    QuickJSScriptEngine();
    ~QuickJSScriptEngine() override;

    void bind_host(IScriptHost* host) override;
    void bind_extension_host(IExtensionApiHost* host, std::string_view extension_id) override;
    ScriptEvalResult eval(std::string_view source, std::string_view filename) override;
    void reset_bindings() override;
    bool dispatch_dom_event(DOM::Node* target, const ScriptDomEvent& event) override;
    void set_location(std::string_view url) override;
    bool navigate_fragment(std::string_view url) override;
    std::optional<std::string> consume_location_change() override;
    std::optional<HistoryChange> consume_history_change() override;
    std::optional<int> consume_history_delta() override;
    bool apply_popstate(std::string_view url, std::string_view state) override;
    void set_history_length(size_t length) override;
    bool run_due_timers(double now_ms) override;
    bool has_pending_timers() const override { return !timers_.empty(); }
    bool run_animation_frames(double now_ms) override;
    bool has_pending_animation_frames() const override { return !animation_frames_.empty(); }
    std::vector<std::string> missing_apis() const override { return missing_apis_; }
    bool settle_fetch(const ScriptFetchResponse& response) override;
    size_t pending_fetch_count() const override { return pending_fetches_.size(); }

private:
    static QuickJSScriptEngine* engine_from_context(JSContext* ctx);

    // Severity for the console methods, carried as the quickjs `magic` value.
    enum class ConsoleLevel { Info = 0, Warn = 1, Error = 2 };
    static JSValue js_console_log(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic);

    // document.*
    static JSValue js_document_get_element_by_id(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_document_create_element(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_document_create_text_node(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

    // Node/Element property getters + setters (installed on the shared prototype).
    static JSValue js_node_get_node_type(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_get_node_name(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_get_tag_name(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_get_text_content(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_set_text_content(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    // Tree navigation. Every one of these was the same six lines differing only
    // in which `IScriptHost` traversal they called, so they share one body and
    // select with `magic` — the idiom this file already uses for
    // `js_location_get_part` and `js_node_get_reflected_attr`. A new relation is
    // an enumerator plus a `case`, not another copy of the prologue.
    enum class NodeRelation {
        ParentNode = 0,
        FirstChild,
        LastChild,
        NextSibling,
        PreviousSibling,
        NextElementSibling,
        PreviousElementSibling,
    };
    static JSValue js_node_get_relation(JSContext* ctx, JSValueConst this_val, int magic);

    // Same treatment for the two that return a list rather than a node. Kept
    // separate from NodeRelation because the empty answer differs: a missing
    // relation is `null`, a missing list is an empty array.
    enum class NodeListKind { ChildNodes = 0, Children };
    static JSValue js_node_get_node_list(JSContext* ctx, JSValueConst this_val, int magic);

    // Scroll geometry (10.2.2). All six read one `ScrollMetrics`, so they share
    // a body and pick a field with `magic` — the same shape as the traversal
    // getters above, and the reason this story adds one function rather than
    // six near-identical ones.
    enum class ScrollMetric {
        ScrollTop = 0,
        ScrollLeft,
        ScrollWidth,
        ScrollHeight,
        ClientWidth,
        ClientHeight,
    };
    static JSValue js_node_get_scroll_metric(JSContext* ctx, JSValueConst this_val, int magic);
    // Only the two offsets are writable; the other four are read-only in the
    // DOM, and silently accepting a write to `scrollHeight` would be worse than
    // ignoring it because the page would believe it took effect.
    static JSValue js_node_set_scroll_offset(JSContext* ctx, JSValueConst this_val, JSValueConst value, int magic);

    // scrollTo/scrollBy, on both `window` and elements. `magic` selects absolute
    // vs relative; the receiver decides WHICH box, and a `window` call resolves
    // to a null node, which the host reads as the page.
    enum class ScrollMove { To = 0, By };
    static JSValue js_scroll_move(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic);
    static JSValue js_node_scroll_into_view(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    // window.scrollX / scrollY / pageXOffset / pageYOffset.
    static JSValue js_window_get_scroll(JSContext* ctx, JSValueConst this_val, int magic);

    static JSValue js_node_get_class_name(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_set_class_name(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_get_inner_html(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_set_inner_html(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

    // Form-control surface (7.1.5).
    static JSValue js_node_get_value(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_set_value(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_get_checked(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_set_checked(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_get_disabled(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_set_disabled(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_focus(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_blur(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_get_class_list(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_get_dataset(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

    // Node/Element methods.
    static JSValue js_node_append_child(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_insert_before(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_remove_child(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_replace_child(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_element_set_attribute(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_element_get_attribute(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_element_remove_attribute(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

    // Selector queries. Shared by document.* and element.*: the scope is
    // node_from_value(this_val), which is null (== document root) when called on
    // the plain `document` object.
    static JSValue js_query_selector(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_query_selector_all(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_element_matches(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_element_closest(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_get_elements_by_class_name(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_get_elements_by_tag_name(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

    // DOMTokenList (classList) methods. `add` and `remove` were byte-identical
    // but for the host call, so they share a body; `toggle` and `contains` do
    // not, and stay their own functions.
    enum class TokenListOp { Add = 0, Remove };
    static JSValue js_token_list_mutate(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic);
    static JSValue js_token_list_toggle(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_token_list_contains(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

    // DOMStringMap (dataset) exotic property access.
    static JSValue js_string_map_get(JSContext* ctx, JSValueConst obj, JSAtom atom, JSValueConst receiver);
    static int js_string_map_set(JSContext* ctx, JSValueConst obj, JSAtom atom, JSValueConst value,
                                 JSValueConst receiver, int flags);

    // EventTarget (7.2.1).
    static JSValue js_node_add_event_listener(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_remove_event_listener(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_node_dispatch_event(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

    // window.location accessors (7.2.5).
    static JSValue js_document_get_cookie(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_document_set_cookie(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

    // window.localStorage (8.2.2).
    // magic = 0 (localStorage) or 1 (sessionStorage); see storage_kind_of().
    static JSValue js_storage_get_item(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic);
    static JSValue js_storage_set_item(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic);
    static JSValue js_storage_remove_item(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv,
                                          int magic);
    static JSValue js_storage_clear(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic);
    static JSValue js_storage_key(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic);
    static JSValue js_storage_get_length(JSContext* ctx, JSValueConst this_val, int magic);
    // document.documentElement / body / head (T-DOM-DOCUMENT-BODY-1); magic is
    // an IScriptHost::DocumentPart.
    static JSValue js_document_get_part(JSContext* ctx, JSValueConst this_val, int magic);
    // The URL components read off `location`; magic selects which.
    // Content attributes reflected as element properties (10.9.3). `Href`/`Src`
    // reflect the RESOLVED absolute URL on read, per the DOM; the rest are the
    // raw string. Absent means "", never undefined.
    enum class ReflectedAttr { Id = 0, Title, Name, Type, Alt, Href, Src };
    // Shared by the getter and the setter so the mapping cannot drift between
    // them. `is_url` is optional and answers the read-side question of whether
    // the value resolves against the document URL.
    static const char* reflected_attr_name(ReflectedAttr attr, bool* is_url);
    static JSValue js_node_get_reflected_attr(JSContext* ctx, JSValueConst this_val, int magic);
    static JSValue js_node_set_reflected_attr(JSContext* ctx, JSValueConst this_val, JSValueConst value, int magic);

    enum class LocationPart { Protocol = 0, Host, Hostname, Port, Pathname, Search, Origin };
    static JSValue js_location_get_part(JSContext* ctx, JSValueConst this_val, int magic);
    static JSValue js_location_get_href(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_location_get_hash(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_location_set_hash(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    // history.pushState / replaceState (9.6.1); magic selects which.
    static JSValue js_history_push_state(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv,
                                         int magic);
    static JSValue js_history_get_state(JSContext* ctx, JSValueConst this_val, int magic);
    static JSValue js_history_get_length(JSContext* ctx, JSValueConst this_val, int magic);
    static JSValue js_history_go(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic);

    // Event object methods (7.2.2). The Event is a plain object; these set flags
    // the C++ dispatch loop reads back (defaultPrevented / propagation state).
    static JSValue js_event_prevent_default(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_event_stop_propagation(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_event_stop_immediate_propagation(JSContext* ctx, JSValueConst this_val, int argc,
                                                       JSValueConst* argv);

    static JSValue js_native_insert_css(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_native_set_filter_rules(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

    // fetch (9.1.1): starts the request through the host and returns a Promise
    // that settle_fetch resolves later. The `fetch` a page sees is the prelude
    // wrapper around this, which shapes the raw payload into a Response.
    static JSValue js_native_fetch(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    // Builds the plain object the promise resolves with: status, url, headers,
    // and the buffered body. Response/Headers ergonomics live in the prelude,
    // so the binding stays a data hand-off.
    JSValue make_fetch_payload(const ScriptFetchResponse& response);
    // Rejects every in-flight fetch and forgets it. Called on teardown, so a
    // request outstanding across a navigation cannot settle into a dead page.
    void reject_pending_fetches();

    // Timers (7.3.1): window.setTimeout/setInterval/clearTimeout/clearInterval.
    // clearTimeout and clearInterval share one trampoline (both just cancel by id).
    static JSValue js_set_timeout(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_set_interval(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_clear_timer(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

    // requestAnimationFrame / cancelAnimationFrame (7.3.3).
    static JSValue js_request_animation_frame(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    static JSValue js_cancel_animation_frame(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

    // Missing-API telemetry (7.5.2): the fail-soft stubs call this to record a
    // touched-but-unimplemented API name.
    static JSValue js_report_missing_api(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
    // Hands the JS `URL` polyfill the SAME resolver the engine navigates and
    // fetches with (T-URL-POLYFILL-DIVERGENCE-1). Two resolvers with diverging
    // behaviour is the risk being retired here, not any one of their bugs.
    static JSValue js_resolve_url(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

    // Registers the Node/DOMTokenList/DOMStringMap class IDs and defs. Class IDs
    // are per-RUNTIME, so this runs once in the constructor and survives every
    // context swap; only their prototypes are per-context (see create_context).
    void register_runtime_classes();
    // Builds a fresh JSContext — a fresh JS global — and reinstalls the whole
    // binding surface on it. Called from the constructor and from reset_bindings
    // on navigation (T-JS-GLOBAL-ISOLATION-1, story 9.0.2).
    bool create_context();
    // Drops every per-document JS reference (listeners, timers, animation
    // frames, node wrappers, telemetry) held in the current context. Split out
    // of reset_bindings so the destructor can tear down without rebuilding a
    // context it is about to free.
    void release_document_state();

    void install_node_prototype();
    // Exposes a DOM interface constructor carrying `proto`, so `instanceof`
    // resolves against the same object wrappers actually inherit from.
    void install_dom_interface(const char* name, JSValueConst proto);
    // `Event` / `CustomEvent`, which pages construct and dispatch themselves.
    void install_event_constructors();
    void install_token_list_prototype();
    void install_console_bindings();
    void install_document_bindings();
    void install_window_bindings();
    void install_extension_bindings();
    // Installs fail-soft stubs for commonly-referenced but unimplemented JS APIs
    // (fetch, XMLHttpRequest, localStorage, ...) so a page that touches one logs
    // once via js_report_missing_api and no-ops instead of throwing (7.5.2).
    void install_failsoft_stubs();
    // The JS half of fetch (9.1.1): Response/Headers over the native binding.
    void install_fetch_prelude();
    // Records a deduped missing-API name (first-touch order) and logs it once.
    void record_missing_api(std::string name);
    // Harvests `ReferenceError: X is not defined` out of a failed eval and
    // records X as a missing API (9.5.2 follow-up). The stub list only finds
    // gaps somebody predicted; this finds the ones that killed a script.
    void record_missing_api_from_error(std::string_view error);

    // Registers a timer (repeating for setInterval) and returns its numeric id;
    // reads the callback, delay (ms, clamped to >= 0), and any trailing args from
    // argv. remove_timer cancels by id (a no-op if unknown). free_timers drops
    // every timer's retained callback/args (called on reset_bindings).
    JSValue add_timer(int argc, JSValueConst* argv, bool repeating);
    void remove_timer(int64_t id);
    void free_timers();
    void free_animation_frames();

    // Runs the QuickJS job queue to exhaustion (Promise reaction jobs, 7.3.2) —
    // the microtask checkpoint. Called at the end of every script entry point
    // (eval, event dispatch, each timer callback) so queued microtasks run before
    // control returns to layout/paint or the next task. A throwing job is logged
    // and draining continues.
    //
    // Drains only at the OUTERMOST entry: while `script_entry_depth_` is non-zero
    // the JS stack is not empty, and a real event loop does not reach a microtask
    // checkpoint there (T-DISPATCH-MICROTASK-REENTRANT-1, story 9.0.1).
    void drain_microtasks();

    // window/location + hashchange (7.2.5).
    DOM::Node* window_target();  // sentinel listeners_ key for window-level listeners
    // Points location at `url` and fires `hashchange` when the fragment changed.
    bool update_location(std::string_view url);

    // Signature of a quickjs magic getter: (ctx, this, magic). Named so the
    // reinterpret_cast in define_getter_magic has something honest to cast from.
    using JSCFunctionMagicGetter = JSValue(JSContext*, JSValueConst, int);
    // Signature of a quickjs magic setter: (ctx, this, value, magic).
    using JSCFunctionMagicSetter = JSValue(JSContext*, JSValueConst, JSValueConst, int);

    void define_getter(JSValueConst proto, const char* name, JSCFunction* getter);
    // A read-only property whose getter carries `magic`, so several related
    // properties can share one callback.
    void define_getter_magic(JSValueConst target, const char* name, JSCFunctionMagicGetter* getter, int magic);
    // Read/write version of the above — one callback pair serving a family of
    // properties that differ only in which attribute they reflect.
    void define_accessor_magic(JSValueConst target, const char* name, JSCFunctionMagicGetter* getter,
                               JSCFunctionMagicSetter* setter, int magic);
    void define_accessor(JSValueConst proto, const char* name, JSCFunction* getter, JSCFunction* setter);
    // Builds a Web Storage object (localStorage/sessionStorage) whose six members
    // carry `magic` so they route to the right area. Caller owns the returned ref.
    JSValue make_storage_object(int magic);
    void define_method(JSValueConst proto, const char* name, JSCFunction* method, int length);
    void define_method_magic(JSValueConst proto, const char* name, JSCFunctionMagic* method, int length, int magic);

    JSValue wrap_node(DOM::Node* node);
    JSValue wrap_node_list(const std::vector<DOM::Node*>& nodes);
    DOM::Node* node_from_value(JSValueConst value);
    // Node backing a DOMTokenList/DOMStringMap wrapper (opaque is the raw node).
    DOM::Node* node_from_opaque(JSValueConst value, JSClassID class_id);

    // Reads the capture flag from addEventListener/removeEventListener's optional
    // third argument (a boolean or an options object with a `capture` field).
    bool read_capture_flag(JSValueConst options) const;
    // Three-phase event dispatch (7.2.3): capture down the ancestor chain to the
    // target, then the target, then bubble back up (if the event bubbles),
    // honoring stopPropagation / stopImmediatePropagation.
    enum class DispatchPhase { Capture, Target, Bubble };
    void dispatch_event(DOM::Node* target, const std::string& type, JSValueConst event);
    bool dispatch_scroll_event(DOM::Node* target) override;
    // Invokes the `node`'s listeners that match `type` and the phase's capture
    // filter (capture-only / all / bubble-only), with `this` == the node's
    // EventTarget value; honors stopImmediatePropagation within the node.
    void invoke_listeners(DOM::Node* node, const std::string& type, JSValueConst event, DispatchPhase phase);
    void free_listeners();

    // The EventTarget an add/remove/dispatch call acts on: the node wrapper, or
    // the document sentinel when `this` is the plain `document` object.
    DOM::Node* resolve_event_target(JSValueConst this_val);
    // Stable, unique key under which document-level listeners live (document is an
    // EventTarget but not a DOM node).
    DOM::Node* document_target();
    // The JS value used as target/currentTarget/`this` for an EventTarget: the
    // node wrapper, or the `document` object for the document sentinel.
    JSValue event_target_value(DOM::Node* target);

    // Builds the Event object handed to listeners: `type`/`target` plus
    // preventDefault/stopPropagation/stopImmediatePropagation and their flags.
    JSValue make_event(const std::string& type, DOM::Node* target);
    // Reads a boolean flag property off an Event object.
    bool event_flag(JSValueConst event, const char* name) const;

    JSRuntime* runtime_ = nullptr;
    JSContext* context_ = nullptr;
    // Retained reference to the `document` object, used as the EventTarget value
    // for document-level listeners. Freed in the destructor.
    JSValue document_object_ = JS_UNDEFINED;
    // Retained reference to the `window` object (EventTarget for hashchange etc.).
    JSValue window_object_ = JS_UNDEFINED;
    // The DOM interface prototypes (T-JS-DOM-INTERFACES-1). Held so `wrap_node`
    // can pick the right one per node kind: a text node must NOT inherit from
    // HTMLElement, or `instanceof` would answer a question wrongly rather than
    // not at all. HTMLElement.prototype is owned by the class (JS_SetClassProto)
    // so it is not stored here; these two are the levels above it.
    JSValue node_proto_ = JS_UNDEFINED;
    JSValue element_proto_ = JS_UNDEFINED;
    // Event.prototype, shared by page-constructed and engine-dispatched events
    // so `instanceof Event` cannot depend on which of the two made it.
    JSValue event_proto_ = JS_UNDEFINED;
    // Unique listeners_ keys for document- and window-level listeners.
    char document_target_marker_ = 0;
    char window_target_marker_ = 0;
    // Current document URL backing window.location (7.2.5).
    std::string location_url_;
    // Set when a script assigns location.hash; consumed by the app to sync the
    // URL bar + tab history (7.7.3). Not set by app-initiated navigation.
    std::optional<std::string> script_location_change_;
    // History API MVP (9.6.1). `history_state_` is the serialized state of the
    // CURRENT entry — empty means null. It is per-document and dropped with the
    // context, like every other per-document value.
    std::string history_state_;
    std::deque<HistoryChange> script_history_changes_;
    size_t history_length_ = 1;
    // A pending history.back()/forward()/go(n) delta the Tab has yet to apply.
    std::optional<int> script_history_delta_;
    // Nesting depth of JS entry points (eval, event dispatch, timer/rAF
    // callback). A host callback can re-enter the engine while script is still
    // on the stack — JS element.focus() routes through IScriptHost and comes
    // back as a nested focus dispatch — so entry points bracket their JS
    // execution and only the outermost one reaches the microtask checkpoint.
    // Story 7.7.1 gave the mutation epoch the same guard on the engine side.
    int script_entry_depth_ = 0;
    JSClassID node_class_id_ = 0;
    JSClassID token_list_class_id_ = 0;
    JSClassID string_map_class_id_ = 0;
    bool console_ready_ = false;
    bool document_ready_ = false;
    bool extension_ready_ = false;

    // Identity cache: one JS wrapper per DOM node for the document's lifetime, so
    // `a.firstChild === a.firstChild` and node-keyed Sets work. Freed on
    // reset_bindings (navigation), before the node pointers dangle.
    std::unordered_map<DOM::Node*, JSValue> node_wrappers_;

    // Per-node event listeners (EventTarget registry, 7.2.1). Keyed by the raw
    // arena node; each entry owns a reference to its JS callback. Freed on
    // reset_bindings so no callback outlives the document.
    struct EventListener {
        std::string type;
        JSValue callback;
        bool capture;
    };
    std::unordered_map<DOM::Node*, std::vector<EventListener>> listeners_;

    // Pending timers (7.3.1). Each owns a retained callback plus any trailing
    // args; `fire_at_ms` is on the document-relative clock advanced by
    // run_due_timers. Freed on reset_bindings — timers die with the document.
    struct Timer {
        int64_t id = 0;
        JSValue callback = JS_UNDEFINED;
        std::vector<JSValue> args;
        double interval_ms = 0.0;  // reschedule step for setInterval
        double fire_at_ms = 0.0;
        bool repeating = false;
    };
    std::vector<Timer> timers_;
    int64_t next_timer_id_ = 1;
    double now_ms_ = 0.0;  // last clock value seen by run_due_timers

    // requestAnimationFrame callbacks pending for the next frame (7.3.3). Each
    // owns a retained callback; fired once per frame then dropped.
    struct AnimationFrameCallback {
        int64_t id = 0;
        JSValue callback = JS_UNDEFINED;
    };
    std::vector<AnimationFrameCallback> animation_frames_;
    int64_t next_raf_id_ = 1;

    // Deduped names of unimplemented JS APIs the current page touched (7.5.2),
    // in first-touch order. Cleared per document by reset_bindings.
    std::vector<std::string> missing_apis_;
    bool failsoft_ready_ = false;

    // In-flight fetches (9.1.1), keyed by the id the host handed back. Each owns
    // the promise's resolve/reject functions, so the entry IS the only thing
    // keeping the continuation alive. Dropped by reset_bindings, which is what
    // makes "no callbacks fire into a dead page" true rather than hoped for.
    struct PendingFetch {
        JSValue resolve = JS_UNDEFINED;
        JSValue reject = JS_UNDEFINED;
    };
    std::unordered_map<std::uint64_t, PendingFetch> pending_fetches_;
};

}  // namespace Hummingbird::Platform
