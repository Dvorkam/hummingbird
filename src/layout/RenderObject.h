#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/ResourceRef.h"
#include "core/dom/Node.h"
#include "layout/flow/inline/IInlineParticipant.h"
#include "layout/flow/inline/InlineRef.h"
#include "layout/geometry/Geometry.h"
#include "layout/geometry/ScrollContainer.h"
#include "layout/geometry/SizeConstraint.h"
#include "layout/geometry/metrics/IntrinsicProbe.h"
#include "style/types/ComputedStyle.h"

// Forward declare IGraphicsContext to break dependency cycle
namespace Hummingbird {
class IGraphicsContext;
struct ImageBitmap;
namespace Css {
struct ComputedStyle;
}  // namespace Css
namespace Layout {
class IInlineParticipant;
}  // namespace Layout
}  // namespace Hummingbird

namespace Hummingbird::Layout {

struct InlineRun;
struct InlineFragment;

class RenderObject {
public:
    virtual ~RenderObject() = default;

    const DOM::Node* get_dom_node() const { return m_dom_node; }
    const Rect& get_rect() const { return m_rect; }
    void set_rect(const Rect& rect) { m_rect = rect; }
    // Margin-edge position recorded by the parent formatting context. Kept
    // separately from m_rect: positioning re-lays out and moves that rect.
    Point static_position() const { return m_static_position; }
    void set_static_position(Point position) { m_static_position = position; }
    const Css::ComputedStyle* get_computed_style() const {
        if (m_generated != GeneratedBox::None) {
            return generated_style();
        }
        auto style = m_dom_node ? m_dom_node->get_computed_style() : nullptr;
        return style ? style.get() : nullptr;
    }

    // A `::before` / `::after` box (CSS 2.1 §12.1, T-CSS-GENERATED-CONTENT-1).
    //
    // It has NO DOM node: `get_dom_node()` answers null, exactly as for any box
    // nothing in the document produced, so every consumer that identifies a box
    // by its element -- tag checks (`<body>`, `<li>`, text controls), the
    // node-to-box lookups script geometry uses, scroll offsets keyed by node --
    // leaves it alone instead of mistaking it for its originating element.
    // `originating_element()` names that element for the consumers that DO
    // want it: event targeting and the inspector (a click on a generated box
    // targets its originating element in every browser).
    //
    // Its style is read LIVE from the originating element's computed style
    // (`before_style` / `after_style`), never cached: the render tree holds raw
    // pointers into the DOM already, and a style re-applied without a rebuild
    // replaces the element's `ComputedStyle` -- a pointer to the old pseudo
    // style would dangle, a lookup through the node cannot. If that restyle
    // removed the pseudo-element, the box reads no style and lays out empty
    // until the rebuild drops it.
    //
    // `BeforeText` / `AfterText` (T-CSS-GENERATED-CONTENT-TEXT-1) is the text
    // run INSIDE a `::before` / `::after` box whose `content` is a string: the
    // one child of that box, a `TextBox` with no DOM text node. Its text is
    // the pseudo style's `content_text` and its style `content_text_style`
    // (what a DOM text node inside the pseudo-element would compute to: the
    // inherited properties, none of the box's padding, border or background),
    // both read live through the originating element for the reason above.
    enum class GeneratedBox : uint8_t { None, Before, After, BeforeText, AfterText };
    // Must run BEFORE the box is appended to a parent: `append_child` reads the
    // style to propagate the definite-width flag, and a `padding-top: 56.25%`
    // aspect box is exactly the kind of box that sets it.
    void make_generated_box(const DOM::Node* originating, GeneratedBox which) {
        m_originating = originating;
        m_generated = originating ? which : GeneratedBox::None;
    }
    GeneratedBox generated_box() const { return m_generated; }
    // The string a `BeforeText` / `AfterText` box draws, white space not yet
    // processed; null for every other box, and when a restyle without a
    // rebuild took the pseudo-element or its string away.
    const std::string* generated_text() const {
        if (m_generated != GeneratedBox::BeforeText && m_generated != GeneratedBox::AfterText) {
            return nullptr;
        }
        const auto* pseudo = pseudo_element_style();
        return pseudo && pseudo->content == Css::ComputedStyle::Content::String ? &pseudo->content_text : nullptr;
    }
    const DOM::Node* originating_element() const { return m_originating; }

    void append_child(std::unique_ptr<RenderObject> child) {
        // Set FIRST: `subtree_needs_definite_height` asks a question about the
        // PARENT -- a percentage `flex-basis` is a height only under a column --
        // and the answer has to be taken with this box already in place.
        child->m_parent = this;
        if (child->subtree_needs_definite_width()) {
            mark_subtree_needs_definite_width();
        }
        if (child->subtree_needs_definite_height()) {
            mark_subtree_needs_definite_height();
        }
        m_children.push_back(std::move(child));
    }

    // TWO questions, deliberately kept apart, because they arm different and
    // differently-priced machinery.
    //
    //   WIDTH  -- does anything here need a real containing-block width, i.e. a
    //             percentage padding or margin? Asked by `measure_atomic_inline`
    //             to decide whether a second, DEFINITE pass is worth running
    //             after the shrink-to-fit probe.
    //   HEIGHT -- can a definite height arriving late change anything here?
    //             Asked by the four stretch sites (a table row, a grid track, a
    //             flex line, a pair of opposing insets) to decide whether to lay
    //             a subtree out AGAIN at the height the parent just decided.
    //
    // One flag answered both until it was measured. A percentage padding is a
    // fraction of a WIDTH -- a late height cannot change it -- so conflating the
    // two armed a whole-subtree re-layout on every page that merely uses
    // percentage padding, and a re-layout inside a construct that NESTS is how
    // this engine has produced exponential layout twice before.
    //
    // Both are answered at BUILD time rather than by walking the subtree when
    // asked: the width question comes up once per atomic inline per pass, and a
    // subtree walk there is exactly the multiply-per-nesting-level cost that
    // `measure_atomic_inline`'s comments are about. The flags propagate upward
    // as children are appended, so each costs one walk to the root per box that
    // actually carries such a length -- on a typical page, none.
    bool subtree_needs_definite_width() const {
        const auto* style = get_computed_style();
        return m_subtree_needs_definite_width || (style && style->has_percent_size_needing_a_definite_width());
    }

    bool subtree_needs_definite_height() const {
        if (m_subtree_needs_definite_height) {
            return true;
        }
        const auto* style = get_computed_style();
        if (!style) {
            return false;
        }
        if (style->has_percent_size_needing_a_definite_height()) {
            return true;
        }
        // A percentage `flex-basis` is a fraction of the PARENT's main axis, so
        // it is a height exactly when the parent is a column. A box cannot
        // answer that from its own style, which is why it is asked here rather
        // than in `ComputedStyle`: counting it unconditionally armed the retry
        // for every `flex-basis: 50%` item in a ROW, where the basis resolved
        // against the width and was already right the first time.
        if (!style->has_percent_flex_basis()) {
            return false;
        }
        const auto* parent_style = m_parent ? m_parent->get_computed_style() : nullptr;
        return parent_style && parent_style->is_column_flex_container();
    }

    // The box for the DOCUMENT CONTAINER -- normally the synthetic `<root>`
    // element the parser wraps `<html>` in, or the stand-in `TreeBuilder` makes
    // when the DOM root produces no box of its own.
    //
    // It is not a CSS box. It stands in for the INITIAL CONTAINING BLOCK: it
    // states no size, establishes no containing block, and hands `<html>` the
    // viewport it was given.
    //
    // Marked rather than guessed, and both obvious guesses are wrong. "Has no
    // computed style" does not identify it -- `<root>` is an element and carries
    // one like any other, which is exactly how the first attempt at this failed
    // silently. "Is the tree root" does not either: a test or a fragment can be
    // rooted at a real `<body>`, and THAT box is a CSS box whose auto height
    // must stop a percentage like any other. Only the site that builds the tree
    // knows which box is the container.
    void mark_as_initial_containing_block() { m_is_initial_containing_block = true; }
    bool is_initial_containing_block() const { return m_is_initial_containing_block; }

    const std::vector<std::unique_ptr<RenderObject>>& get_children() const { return m_children; }
    RenderObject* get_parent() { return m_parent; }
    const RenderObject* get_parent() const { return m_parent; }

    InlineRef Inline() {
        const auto* style = get_computed_style();
        // Out of flow, so it contributes nothing to a line box. `fixed` counts:
        // leaving it in would give a fixed header an inline slot to reserve.
        if (style && (style->position == Css::ComputedStyle::Position::Absolute ||
                      style->position == Css::ComputedStyle::Position::Fixed)) {
            return InlineRef(nullptr);
        }
        return InlineRef(as_inline_participant());
    }

    // Named, not held — see RenderImage for why (T-RESOURCE-REF-1).
    bool set_background_image(ResourceRef image) {
        if (m_background_image == image) {
            return false;
        }
        m_background_image = image;
        return true;
    }
    ResourceRef background_image() const { return m_background_image; }
    // Any out-of-flow box in this subtree, the box itself included. The WIDE
    // question: "may something under here be painted far from where this box
    // is?" (the off-screen cull asks it).
    void set_has_absolute_descendant(bool value) { m_has_absolute_descendant = value; }
    bool has_absolute_descendant() const { return m_has_absolute_descendant; }
    // An `absolute` descendant whose containing block is ABOVE this box. The
    // NARROW question, and the one a clip must ask: only such a box is exempt
    // from this box's `overflow` (CSS 2.1 11.1.1). An absolute positioned
    // against something inside this box is clipped with the rest of the
    // content. Both flags are written by `apply_positioning`.
    void set_has_escaping_absolute_descendant(bool value) { m_has_escaping_absolute_descendant = value; }
    bool has_escaping_absolute_descendant() const { return m_has_escaping_absolute_descendant; }

    // How many times `layout()` has been entered since the last reset.
    //
    // A whole-document layout should touch each box a small, BOUNDED number of
    // times. It does not have to be once — shrink-to-fit measures at a probe and
    // then lays the box out again at the width it chose, and intrinsic sizing
    // asks for min-content and max-content — but the multiple has to be a
    // constant, not a function of depth. When it is a function of depth the cost
    // is exponential, which this engine has already shipped once: an
    // unconditional second pass in `measure_atomic_inline` doubled the work per
    // nesting level and took one fixture from 0.033ms to 29ms.
    //
    // lemonde.fr lays out in ~2000ms over ~15000 nodes, which is ~136us a box
    // and far too slow for the work a box does. This counter answers the only
    // question that matters first: is each box being laid out a few times, or
    // hundreds (T-PERF-STYLESHEET-REBUILD-STORM-1's sibling question).
    static uint64_t layout_call_count() { return s_layout_calls; }
    static void reset_layout_call_count() { s_layout_calls = 0; }

    // Non-virtual entry point (NVI). Takes a LayoutInput, which is implicitly
    // constructible from a Rect — so `box->layout(context, rect)` still reads as
    // it always did, while a new piece of layout context becomes one field on
    // LayoutInput instead of a re-typed signature on fifteen overrides
    // (T-LAYOUT-INPUT-STRUCT-1).
    // Per-box count for the same pass, so a bad average can be traced to the
    // boxes causing it. An average of 17.6 says something is wrong; it does not
    // say WHICH construct, and every previous investigation this milestone that
    // stopped at the aggregate cost another browsing round.
    uint32_t layout_calls_this_pass() const { return m_layout_calls; }

    // Which "this pass can be skipped" decision was applied to this box, if
    // any. Set by the skip sites, cleared whenever the box is genuinely laid
    // out, so it names the LAST thing that chose not to lay this box out.
    //
    // T-PERF-LAYOUT-CALL-MULTIPLIER-1 added three such decisions, one of them
    // is leaving a box at the measurement probe on seznam.cz, and neither a
    // fixture built from the reported markup nor a sweep of twenty nested flex
    // permutations reproduced it. Rather than guess which — a guess that has
    // been wrong three times already this milestone — the ballooned box says so
    // itself (T-LAYOUT-FLEX-ITEM-PROBE-LEAK-1).
    enum class SkippedPass : uint8_t { None, AtomicInlineTidyUp, FlexRowFinal, FlexColumnFinal };
    SkippedPass skipped_pass() const { return m_skipped_pass; }
    void note_skipped_pass(SkippedPass which) { m_skipped_pass = which; }
    void clear_layout_calls() { m_layout_calls = 0; }

    void layout(IGraphicsContext& context, const LayoutInput& input) {
        // Opens the intrinsic-measurement cache on the OUTERMOST layout and
        // empties it when that returns, so a probed size is shared for exactly
        // as long as it is still true and no longer (Metrics::ProbePassScope).
        Metrics::ProbePassScope probe_pass;
        ++s_layout_calls;
        ++m_layout_calls;
        m_size_constraint = input.constraint;
        resolve_used_padding(input);
        // Actually laid out, so no skip is outstanding on this box any more.
        m_skipped_pass = SkippedPass::None;
        layout_impl(context, input);
        // A height the caller decided outranks whatever the box computed for
        // itself: the caller is the formatting context that owns the decision
        // (a table row's height, a stretch between opposing insets), and the box
        // has just been laid out KNOWING that height, so its contents already
        // agree with it. Applied here rather than in each layout_impl so a box
        // kind that has never been stretched cannot be the one that forgets.
        if (input.imposed_height.has_value()) {
            m_rect.height = *input.imposed_height;
        }
        // Children are final by now, so this box can union their extents in O(1)
        // — bottom-up over the whole tree is O(N), where each box asking its own
        // subtree would have been O(N * depth). See update_visual_overflow.
        update_visual_overflow();
    }
    // The pass this box was last laid out in. Read by sizing helpers that are
    // called too deep to be handed the constraint directly.
    SizeConstraint size_constraint() const { return m_size_constraint; }

protected:
    // For a box that re-enters `layout_impl` DIRECTLY rather than through
    // `layout()` -- a table cell re-measuring itself for the column algorithm.
    // Without this the measurement inherits the used padding the previous
    // DEFINITE pass resolved, and since that padding then feeds the column
    // width the table grew on every reflow: 34px, 51, 59.5, 63.8, converging on
    // a number nobody asked for.
    void begin_direct_layout_pass(const LayoutInput& input) {
        m_size_constraint = input.constraint;
        resolve_used_padding(input);
    }

    // For a box sized WITHOUT going through `layout()` -- an inline replaced
    // element is measured by the line it sits on, not laid out -- so painting
    // and hit-testing still see a resolved padding rather than the zero a
    // never-set cache holds.
    void record_used_padding(std::optional<float> basis) {
        const auto* style = get_computed_style();
        if (!style) {
            m_used_padding = {};
            return;
        }
        m_used_padding = basis ? style->used_padding(*basis) : style->padding;
    }

public:
    // This box's padding as a USED value: the px part plus whatever its
    // percentages came to against the containing block it was last laid out in.
    // The computed style keeps the percentage, so the next layout at another
    // width resolves it afresh; this is the resolved answer everything after
    // layout -- painting, hit-testing, the inspector -- should be reading.
    const Css::EdgeSizes& used_padding() const { return m_used_padding; }

    // --- scroll containers (story 10.2.1.0) ---------------------------------
    // True when this box scrolls or clips its own content rather than letting it
    // spill. `overflow: hidden` counts — it is a scroll container the user
    // cannot scroll, and the clipping IS the container.
    bool is_scroll_container() const;

    // `overflow` on the root element (and on `body` when the root leaves it
    // `visible`) applies to the VIEWPORT, not to a clip box around the element —
    // CSS 2.1 §11.1.1. So such an element is not itself a scroll container, and
    // must not clip.
    //
    // This is not a detail: `html { overflow: hidden }` and
    // `body { overflow: hidden }` are extremely common — DuckDuckGo's stylesheet
    // sets both — and clipping them renders the whole page blank while it still
    // hit-tests, because hit-testing does not clip and painting does. That is
    // exactly how it presented (story 10.2.1.5).
    bool propagates_overflow_to_viewport() const;
    // Is this box the document element (`html`), or the `body`? Asked by the
    // viewport-overflow rule, which has to find them by identity rather than by
    // position — a document can contain stray elements around them.
    bool is_document_element_box() const;
    bool is_body_box() const;

    // How far the content overflows this box's content box on each axis, never
    // negative. Zero on both means the box is inert even if it is a scroll
    // container by type.
    Scroll::ScrollRange scroll_range() const;

    // --- visual overflow (T-SCROLL-VISUAL-OVERFLOW-1) ------------------------
    // How far this box's DESCENDANTS reach, in this box's own coordinates. It
    // does NOT include the box's own border box — callers that want "everything
    // this box covers" union the two, and scrollable overflow must not include
    // it at all (seeding with the border box turns padding into phantom scroll
    // range). x/y may be negative when content spills up or left.
    //
    // This exists because "what does this box cover" and "what can be reached by
    // scrolling it" were both answered from the DIRECT CHILDREN's rects, which
    // is wrong the moment a child that fits holds a grandchild that does not.
    // They are one missing model, so they get one answer rather than two
    // recursive guesses that can disagree.
    //
    // **Freshness rule.** This is a cache of the levels BELOW the children,
    // refreshed bottom-up on the way out of layout and of positioning. The
    // direct-child level is never read from here — `scroll_range` recomputes it
    // live, because that is the level a caller can move with `set_rect` and it
    // costs no more than the loop it replaced.
    const Rect& visual_overflow() const { return m_visual_overflow; }

    // Recomputes the cache from the children's already-current values. O(1) per
    // box, so bottom-up over a tree is O(N) — where each box walking its own
    // subtree would have been O(N * depth).
    void update_visual_overflow();

    // A POSITIVE distance scrolled from the origin, matching `scrollTop` and the
    // document `scroll_y` it replaced, so painting subtracts it.
    const Point& scroll_offset() const { return m_scroll_offset; }
    void set_scroll_offset(Point offset) { m_scroll_offset = Scroll::clamp_offset(offset, scroll_range()); }

    // The VIEWPORT is a scroll container whose visible size is the window, not
    // its own box: the root box grows to the document's height, so its own rect
    // says nothing about how much of it you can see. Without this its scroll
    // range computes to zero and the page cannot scroll at all (story 10.2.1.1).
    //
    // Set on the root only. An unset override means "visible size is my own
    // content box", which is true of every other container.
    void set_visible_size_override(float width, float height) {
        m_visible_size_override = Rect{0.0f, 0.0f, width, height};
    }
    bool has_visible_size_override() const { return m_visible_size_override.has_value(); }
    // The override's size, or {0,0} when unset — check has_visible_size_override
    // first. Read by `clientWidth`/`clientHeight` (10.2.2), which must report the
    // WINDOW for the viewport rather than the root box's document-sized rect.
    Rect visible_size() const { return m_visible_size_override.value_or(Rect{}); }
    // Inline-level for PAINTING ORDER: inline content is painted after every
    // block background in its stacking context (CSS 2.1 Appendix E step 5, story
    // 10.3.1), so text is never buried under a box that merely comes later in
    // the document.
    //
    // Virtual rather than a look at `display`, because a text box has no display
    // of its own to look at. `display` is not inherited, so a text node's
    // computed style reports the initial `block` — which would file the page's
    // entire text into the block-background pass and defeat the ordering.
    // Every inline-level display, and the list has to stay complete: TreeBuilder
    // asks this to decide whether a child splits the inline around it
    // (CSS 2.1 §9.2.1.1), so a missing entry does not merely misalign a box, it
    // breaks the line containing it. `inline-flex` was missing because the value
    // was not implemented at all, which cost one broken line per badge on every
    // Would this box lay out differently now than it did last time?
    //
    // Asked only of REPLACED elements, and only about the one thing that can
    // change under them without any style or DOM change: a resource arriving
    // and supplying an intrinsic size. Everything else answers no, which is the
    // safe answer — a false "no" skips a relayout that was needed, so the
    // override has to be certain.
    //
    // T-PERF-RELAYOUT-ON-LOAD-1 measured 21 whole-document relayouts triggered
    // by image arrivals in one browsing session, 9 of which changed no geometry
    // at all. Those exist because the arrival ITSELF was the trigger; nothing
    // asked whether the box would end up any different. This is that question.
    virtual bool intrinsic_size_changed(IGraphicsContext& /*context*/) const { return false; }

    // A replaced element: its content is not CSS boxes, and it sizes itself
    // from its own dimensions, natural size and ratio whatever width it is
    // offered. Two things follow, and each was wrong for a block-level `<svg>`
    // (a flex item is blockified): its DOM children make no boxes
    // (`TreeBuilder`), and its intrinsic width is the width it laid itself out
    // to, never something derived from children (`Metrics::intrinsic_width`).
    // That walk had only "inline-level" to recognise a self-sizing box by, so
    // novinky.cz's hamburger icon, `display: block` as a flex item, was
    // measured as its `<path>` child: 0px (T-LAYOUT-SVG-VIEWBOX-RATIO-1).
    virtual bool is_replaced() const { return false; }

    // Whether this box, given `width: auto`, takes ALL of the width it is laid
    // out into: a block container in normal flow (CSS 2.1 §10.3.3). False for
    // every box that decides its own auto width whatever it is offered: an
    // atomic inline, a `display: table` box, a table (its column algorithm), a
    // replaced element, an inline box.
    //
    // Asked by a caller whose box must NOT fill the space although it is such a
    // block: a float (§10.3.5, `FlowLayout::layout_float_child`). That caller
    // works the shrink-to-fit width out and hands it over as the space; a box
    // that answers false here is left to size itself as it always did.
    virtual bool auto_width_fills_available() const { return false; }

    // Whether this box places its OWN children by its own height: a flex
    // container that centres or end-aligns its items, stretches them, or runs
    // down a column. Resizing such a box after it was laid out leaves its
    // children where the old height put them, so whoever decides its height
    // late (a flex line stretching it) has to lay it out again knowing it.
    // Asked of the box itself, not of its subtree: a box that merely CONTAINS
    // one does not pass its new height down, unless a percentage does, and
    // that is `subtree_needs_definite_height`'s question.
    virtual bool places_children_by_own_height() const { return false; }

    // seznam.cz headline (T-CSS-INLINE-FLEX-1). Read from the computed display;
    // a box built from its TAG rather than its display (`RenderTable`) overrides
    // this with what it actually is.
    virtual bool is_inline_level() const {
        const auto* style = get_computed_style();
        return style && Css::ComputedStyle::is_inline_level(style->display);
    }

    // Whether an OUT-OF-FLOW box's static position sits inside the line it
    // interrupts (inline-level) or at the start of the next one (block-level),
    // CSS 2.1 §10.3.7 / §10.6.4. Not `is_inline_level()`: an absolute box is
    // blockified (§9.7), and its static position is where it would have been
    // with `position: static`, which is with the display it was given.
    bool static_position_is_inline() const {
        const auto* style = get_computed_style();
        return style ? Css::ComputedStyle::is_inline_level(style->static_position_display()) : is_inline_level();
    }

    virtual void paint(IGraphicsContext& context, const Point& offset) const final;
    virtual void paint_self(IGraphicsContext& context, const Point& offset) const;

protected:
    inline static uint64_t s_layout_calls = 0;
    uint32_t m_layout_calls = 0;
    SkippedPass m_skipped_pass = SkippedPass::None;

    explicit RenderObject(const DOM::Node* dom_node) : m_dom_node(dom_node) {}

    virtual void layout_impl(IGraphicsContext& context, const LayoutInput& input);
    // The union itself, shared by the cache refresh and by `scroll_range` so the
    // two cannot drift apart. Reads each child's rect live and each child's
    // cached overflow for anything deeper.
    Rect compute_descendant_overflow() const;
    SizeConstraint m_size_constraint = SizeConstraint::Definite;
    Point m_scroll_offset{};
    std::optional<Rect> m_visible_size_override{};

    virtual IInlineParticipant* as_inline_participant() { return nullptr; }
    virtual const IInlineParticipant* as_inline_participant() const { return nullptr; }
    const DOM::Node* m_dom_node;  // Non-owning pointer
    // Set only on a `::before` / `::after` box; see `make_generated_box`.
    const DOM::Node* m_originating = nullptr;
    GeneratedBox m_generated = GeneratedBox::None;
    // The `::before` / `::after` style this generated box (or the text in it)
    // belongs to. The pointee is owned by the element's style, which the node
    // keeps alive; `get_computed_style()` hands out the same kind of pointer.
    const Css::ComputedStyle* pseudo_element_style() const {
        const auto style = m_originating->get_computed_style();
        if (!style) {
            return nullptr;
        }
        const bool before = m_generated == GeneratedBox::Before || m_generated == GeneratedBox::BeforeText;
        return (before ? style->before_style : style->after_style).get();
    }
    const Css::ComputedStyle* generated_style() const {
        const auto* pseudo = pseudo_element_style();
        if (m_generated == GeneratedBox::Before || m_generated == GeneratedBox::After) {
            return pseudo;
        }
        return pseudo ? pseudo->content_text_style.get() : nullptr;
    }
    RenderObject* m_parent = nullptr;
    std::vector<std::unique_ptr<RenderObject>> m_children;
    // Resolves this box's percentage padding against the containing block it is
    // being laid out in. Every side resolves against the containing block's
    // WIDTH -- top and bottom too (CSS 2.1 8.4), which is what lets
    // `padding-top: 56.25%` reserve a 16:9 box that holds no content.
    //
    // A percentage contributes NOTHING during an intrinsic pass. The probe hands
    // down a 100000px sentinel width, so resolving against it would turn
    // `padding-top: 56.25%` into 56250px of intrinsic height -- the balloon this
    // engine has met from three other directions already. It is also the right
    // answer rather than merely the safe one: a percentage of an indefinite
    // width is itself indefinite, and CSS 2.1 8.4 leaves it to the used value.
    void resolve_used_padding(const LayoutInput& input) {
        const auto* style = get_computed_style();
        if (!style) {
            m_used_padding = {};
            return;
        }
        if (!style->has_percent_padding || input.constraint != SizeConstraint::Definite) {
            m_used_padding = style->padding;
            return;
        }
        // An unstated basis is indefinite, and an indefinite percentage
        // padding contributes nothing -- the same answer as an intrinsic pass.
        m_used_padding = style->used_padding(input.percent_basis.value_or(0.0f));
    }

    void mark_subtree_needs_definite_width() {
        for (RenderObject* box = this; box && !box->m_subtree_needs_definite_width; box = box->m_parent) {
            box->m_subtree_needs_definite_width = true;
        }
    }

    void mark_subtree_needs_definite_height() {
        for (RenderObject* box = this; box && !box->m_subtree_needs_definite_height; box = box->m_parent) {
            box->m_subtree_needs_definite_height = true;
        }
    }

    Rect m_rect;
    Point m_static_position{};
    bool m_subtree_needs_definite_width = false;
    bool m_subtree_needs_definite_height = false;
    bool m_is_initial_containing_block = false;
    Css::EdgeSizes m_used_padding{};
    // Defaults to the border box; update_visual_overflow unions the descendants
    // in. Kept in this box's own coordinates so it survives the box moving.
    Rect m_visual_overflow{};
    ResourceRef m_background_image{};
    bool m_has_absolute_descendant = false;
    bool m_has_escaping_absolute_descendant = false;
};
}  // namespace Hummingbird::Layout
