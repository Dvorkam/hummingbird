#include "layout/paint/StackingContext.h"

#include <algorithm>
#include <utility>

#include "layout/RenderObject.h"
#include "layout/geometry/GeometryUtils.h"
#include "layout/geometry/PositioningUtils.h"
#include "layout/geometry/ScrollContainer.h"

namespace Hummingbird::Layout::Stacking {

namespace {

using Overflow = Css::ComputedStyle::Overflow;
using Position = Css::ComputedStyle::Position;

// What ancestors impose on the box being visited.
struct State {
    Point offset{};            // add the box's own rect to reach absolute coordinates
    Point flow_offset{};       // the same walk with NO scroll folded in
    float alpha = 1.0f;        // accumulated opacity
    std::optional<Rect> clip;  // every overflow clip in force, already intersected
    Rect scrollport{};         // visible box of the nearest scroll container
    Rect containing{};         // content box of the nearest ancestor box
};

// A subtree already flattened into paint order, waiting to be sorted into the
// stacking context it belongs to.
struct Layer {
    int z = 0;
    std::vector<PaintEntry> entries;
};

// Appendix E steps 3, 4 and 5. Kept together as one type because a box that
// paints ATOMICALLY — a float, an inline-block, a `z-index: auto` positioned
// box — needs its own three, while its positioned descendants keep writing to
// the enclosing stacking context.
struct InFlow {
    std::vector<PaintEntry> blocks;   // step 3: in-flow, non-inline-level backgrounds
    std::vector<PaintEntry> floats;   // step 4
    std::vector<PaintEntry> inlines;  // step 5: inline-level content, text included
};

// The seven steps for one stacking context.
struct Buckets {
    std::vector<PaintEntry> self;   // step 1: the context's own background and border
    std::vector<Layer> negative;    // step 2: child contexts with z-index < 0
    InFlow content;                 // steps 3-5
    std::vector<Layer> positioned;  // step 6: z-index 0/auto positioned descendants
    std::vector<Layer> positive;    // step 7: child contexts with z-index > 0
};

void append(std::vector<PaintEntry>& into, std::vector<PaintEntry> entries) {
    into.insert(into.end(), std::make_move_iterator(entries.begin()), std::make_move_iterator(entries.end()));
}

std::vector<PaintEntry> flatten(InFlow&& in_flow) {
    std::vector<PaintEntry> out;
    out.reserve(in_flow.blocks.size() + in_flow.floats.size() + in_flow.inlines.size());
    append(out, std::move(in_flow.blocks));
    append(out, std::move(in_flow.floats));
    append(out, std::move(in_flow.inlines));
    return out;
}

// Sorted by z-index, ties broken by tree order. `stable_sort` is what makes the
// tie-break work — two elements with the same z-index paint in the order they
// appear in the document, which is how a stack of same-z overlays behaves.
std::vector<PaintEntry> flatten(std::vector<Layer>&& layers) {
    std::stable_sort(layers.begin(), layers.end(), [](const Layer& a, const Layer& b) { return a.z < b.z; });
    std::vector<PaintEntry> out;
    for (auto& layer : layers) {
        append(out, std::move(layer.entries));
    }
    return out;
}

std::vector<PaintEntry> flatten(Buckets&& buckets) {
    std::vector<PaintEntry> out;
    append(out, std::move(buckets.self));
    append(out, flatten(std::move(buckets.negative)));
    append(out, flatten(std::move(buckets.content)));
    append(out, flatten(std::move(buckets.positioned)));
    append(out, flatten(std::move(buckets.positive)));
    return out;
}

// Where a non-positioned box's own entry goes among steps 3-5.
void place_in_flow(InFlow& in_flow, const Css::ComputedStyle* style, const RenderObject& node,
                   std::vector<PaintEntry> entries) {
    if (style && style->float_type != Css::ComputedStyle::Float::None) {
        append(in_flow.floats, std::move(entries));
    } else if (node.is_inline_level()) {
        append(in_flow.inlines, std::move(entries));
    } else {
        append(in_flow.blocks, std::move(entries));
    }
}

// Everything the walk needs about one box, or nothing when the box and its
// subtree are invisible.
struct Visit {
    PaintEntry entry;
    State child_state;
};

// The box's content box in absolute coordinates: what its children are laid out
// inside, and what a sticky child may not be pushed out of.
Rect content_box_of(const Css::ComputedStyle* style, const Rect& absolute) {
    if (!style) {
        return absolute;
    }
    const float left = style->border_width.left + style->padding.left;
    const float top = style->border_width.top + style->padding.top;
    const float right = style->border_width.right + style->padding.right;
    const float bottom = style->border_width.bottom + style->padding.bottom;
    return Rect{absolute.x + left, absolute.y + top, std::max(0.0f, absolute.width - left - right),
                std::max(0.0f, absolute.height - top - bottom)};
}

// How far a sticky box is pushed off its flow position on one axis, story 10.1.1.
//
// Sticky is the one position value whose used offset is not decided by layout:
// it is a function of how far the scroll container has scrolled, so it has to be
// recomputed every frame. That is why it lives here and not in
// `apply_positioning` — this walk already runs per frame and already knows both
// rectangles the answer depends on.
//
// `start`/`end` are `top`/`bottom` (or `left`/`right`). The box is pulled back
// toward the scrollport edge it names, then clamped so it can never leave its
// containing block — which is what makes a stuck header RELEASE and scroll away
// when its section ends, rather than following the user down the whole page.
float sticky_shift(const std::optional<Css::ComputedStyle::LengthValue>& start,
                   const std::optional<Css::ComputedStyle::LengthValue>& end, float flow_start, float flow_size,
                   float port_start, float port_size, float container_start, float container_size) {
    float shift = 0.0f;
    if (start.has_value()) {
        // Never closer to the scrollport's start edge than `start`; only ever
        // pushed FORWARD, so an unscrolled box sits exactly where flow put it.
        shift = std::max(shift, (port_start + start->resolve(port_size)) - flow_start);
    }
    if (end.has_value()) {
        const float wanted_end = (port_start + port_size) - end->resolve(port_size);
        shift = std::min(shift, wanted_end - (flow_start + flow_size));
    }
    if (shift == 0.0f) {
        return 0.0f;
    }
    // Confined to the containing block. Applied in this order so that a box
    // larger than its container stays pinned to the container's start edge
    // rather than hanging off the end.
    shift = std::min(shift, (container_start + container_size) - (flow_start + flow_size));
    shift = std::max(shift, container_start - flow_start);
    return shift;
}

std::optional<Visit> prepare(const RenderObject& node, const State& state, const Rect* viewport) {
    const auto* style = node.get_computed_style();

    // A fixed box is anchored to the VIEWPORT, so it starts from the walk that
    // has no scrolling folded into it. Everything else starts from the painting
    // offset, which does. This one line is what makes a fixed header stay put.
    Point offset = Positioning::is_fixed(style) ? state.flow_offset : state.offset;
    // A translation moves the box and everything under it; folding it into the
    // offset here keeps `paint_self` unaware that transforms exist.
    if (style && style->transform_has_translate) {
        offset.x += style->transform_translate_x;
        offset.y += style->transform_translate_y;
    }
    const Rect& rect = node.get_rect();
    Rect absolute{offset.x + rect.x, offset.y + rect.y, rect.width, rect.height};

    if (Positioning::is_sticky(style)) {
        const float dx = sticky_shift(style->left, style->right, absolute.x, absolute.width, state.scrollport.x,
                                      state.scrollport.width, state.containing.x, state.containing.width);
        const float dy = sticky_shift(style->top, style->bottom, absolute.y, absolute.height, state.scrollport.y,
                                      state.scrollport.height, state.containing.y, state.containing.height);
        // The box moves for painting only; its flow position — and therefore the
        // space it reserves and where its siblings sit — is untouched.
        offset.x += dx;
        offset.y += dy;
        absolute.x += dx;
        absolute.y += dy;
    }

    // Off-screen boxes are dropped with their subtree — unless they contain an
    // out-of-flow descendant, which may well be on screen even when its ancestor
    // is not.
    //
    // "Off-screen" asks about everything the box COVERS, which is its border box
    // plus whatever its in-flow descendants paint outside it — not the border
    // box alone. A `height: 0` wrapper has no area at all, so testing its own
    // rect culled it and every descendant with it, however visible they were
    // (AZeroHeightBoxStillPaintsTheContentThatOverflowsIt). A scroll container
    // clips that overflow, so for one the border box is the whole answer.
    Rect covered = absolute;
    if (!node.is_scroll_container()) {
        const Rect& overflow = node.visual_overflow();
        const float left = std::min(absolute.x, absolute.x + overflow.x);
        const float top = std::min(absolute.y, absolute.y + overflow.y);
        const float right = std::max(absolute.x + absolute.width, absolute.x + overflow.x + overflow.width);
        const float bottom = std::max(absolute.y + absolute.height, absolute.y + overflow.y + overflow.height);
        covered = Rect{left, top, right - left, bottom - top};
    }
    if (viewport && !rect_intersects(covered, *viewport) && !node.has_absolute_descendant()) {
        return std::nullopt;
    }
    // Legacy `clip: rect(...)` collapsed to nothing is the accessibility
    // "visually hidden" pattern: the box and its subtree are gone, not merely
    // clipped.
    if (Positioning::is_out_of_flow(style) && style->clip && style->clip->hides_content()) {
        return std::nullopt;
    }

    const float local_opacity = style ? std::clamp(style->opacity, 0.0f, 1.0f) : 1.0f;
    const float alpha = state.alpha * local_opacity;

    Visit visit;
    visit.entry = PaintEntry{&node, absolute, offset, alpha, state.clip, PaintEntry::Kind::Box};

    // Children start at the box's own origin, shifted back by how far the box is
    // scrolled. The box itself does not move.
    const Point& scroll = node.scroll_offset();
    visit.child_state.offset = Point{absolute.x - scroll.x, absolute.y - scroll.y};
    // The unscrolled walk mirrors what `apply_positioning` accumulated, because
    // that is the frame a fixed box's resolved insets were measured in.
    visit.child_state.flow_offset = Point{state.flow_offset.x + rect.x, state.flow_offset.y + rect.y};
    visit.child_state.alpha = alpha;
    visit.child_state.containing = content_box_of(style, absolute);

    // A scroll container is the scrollport its sticky descendants stick to. The
    // viewport stands in for the page itself, whose own box spans the whole
    // document and says nothing about what is on screen.
    visit.child_state.scrollport = state.scrollport;
    if (node.has_visible_size_override() && viewport) {
        visit.child_state.scrollport = *viewport;
    } else if (node.is_scroll_container()) {
        visit.child_state.scrollport = content_box_of(style, absolute);
    }

    // The box's own clip applies to its contents, never to itself: CSS clips a
    // container's CONTENT, so its border and background stay whole.
    visit.child_state.clip = state.clip;
    if (const auto clip = Scroll::clip_rect_for(style, node.is_scroll_container(),
                                                node.has_escaping_absolute_descendant(), absolute, viewport)) {
        visit.child_state.clip = state.clip ? rect_intersection(*state.clip, *clip) : *clip;
    }
    // A fixed box hangs off the viewport, so an ancestor's overflow is not
    // between it and its containing block and cannot clip it.
    if (Positioning::is_fixed(style)) {
        visit.entry.clip = std::nullopt;
        visit.child_state.clip = std::nullopt;
    }
    return visit;
}

class Builder {
public:
    explicit Builder(const Rect* viewport) : viewport_(viewport) {}

    std::vector<PaintEntry> build(const RenderObject& root) {
        State state;
        // Before any scroll container is entered, the page itself is the
        // scrollport and the root box is the containing block.
        state.scrollport = viewport_ ? *viewport_ : root.get_rect();
        state.containing = root.get_rect();
        auto visit = prepare(root, state, viewport_);
        if (!visit) {
            return {};
        }
        // The root always establishes a stacking context, whatever its style
        // says — every other context is nested inside this one.
        auto entries = build_context(root, std::move(*visit));
        // Scroll indicators are overlay chrome, not document content: they belong
        // on top of everything, including any positioned layer that happens to
        // cover their container. Collected during the walk so they keep the
        // clip that was in force where the container sits.
        append(entries, std::move(indicators_));
        return entries;
    }

private:
    // The paint order of one stacking context, flattened.
    std::vector<PaintEntry> build_context(const RenderObject& node, Visit&& visit) {
        record_scroll_indicator(node, visit.entry);
        Buckets buckets;
        buckets.self.push_back(std::move(visit.entry));
        collect_children(node, visit.child_state, buckets, buckets.content);
        return flatten(std::move(buckets));
    }

    void collect_children(const RenderObject& node, const State& state, Buckets& context, InFlow& in_flow) {
        for (const auto& child : node.get_children()) {
            if (child) {
                collect(*child, state, context, in_flow);
            }
        }
    }

    // `context` is the stacking context positioned descendants sort into;
    // `in_flow` is where non-positioned content of the CURRENT atomic group goes.
    // The two differ exactly when an atomic group is open — that separation is
    // what lets a `z-index: 5` inside a `position: relative` box compete with
    // that box's siblings rather than with its own children.
    void collect(const RenderObject& node, const State& state, Buckets& context, InFlow& in_flow) {
        auto visit = prepare(node, state, viewport_);
        if (!visit) {
            return;
        }
        const auto* style = node.get_computed_style();
        const bool positioned = Positioning::is_positioned(style);
        const bool is_context = establishes_stacking_context(style);
        if (!is_context) {
            // A stacking context records its own indicator inside
            // `build_context`; every other box records it here, while its entry
            // is still in hand.
            record_scroll_indicator(node, visit->entry);
        }

        if (is_context) {
            auto entries = build_context(node, std::move(*visit));
            if (!positioned) {
                // `opacity` and `transform` make a context without lifting the
                // box out of the flow: it still paints where it would have, just
                // as one unit.
                place_in_flow(in_flow, style, node, std::move(entries));
                return;
            }
            const int z = style->z_index.value_or(0);
            Layer layer{z, std::move(entries)};
            if (z < 0) {
                context.negative.push_back(std::move(layer));
            } else if (z > 0) {
                context.positive.push_back(std::move(layer));
            } else {
                context.positioned.push_back(std::move(layer));
            }
            return;
        }

        if (positioned) {
            // `z-index: auto`. The box paints atomically at step 6, but it is not
            // a stacking context, so its positioned descendants sort against this
            // box's siblings — they keep writing to `context`.
            //
            // The slot is reserved BEFORE the walk. A positioned descendant that
            // also lands in step 6 is pushed during the walk, and must end up
            // after this box, not before it.
            const size_t slot = context.positioned.size();
            context.positioned.push_back(Layer{0, {}});
            InFlow group;
            place_in_flow(group, style, node, {std::move(visit->entry)});
            collect_children(node, visit->child_state, context, group);
            context.positioned[slot].entries = flatten(std::move(group));
            return;
        }

        if (style && style->float_type != Css::ComputedStyle::Float::None) {
            // A float paints atomically too, between block backgrounds and
            // inline content — which is what stops a float sliding behind the
            // background of a block that follows it.
            InFlow group;
            group.blocks.push_back(std::move(visit->entry));
            collect_children(node, visit->child_state, context, group);
            append(in_flow.floats, flatten(std::move(group)));
            return;
        }

        if (node.is_inline_level()) {
            // Inline-level boxes are atomic as well, so an inline-block's own
            // block children stay inside it instead of being hoisted into the
            // enclosing block pass and painting under their own text.
            InFlow group;
            group.inlines.push_back(std::move(visit->entry));
            collect_children(node, visit->child_state, context, group);
            append(in_flow.inlines, flatten(std::move(group)));
            return;
        }

        in_flow.blocks.push_back(std::move(visit->entry));
        collect_children(node, visit->child_state, context, in_flow);
    }

    // Story 10.2.3's overlay thumb, resolved to a rectangle here rather than in
    // the painter: it is geometry, and keeping it out of the renderer means it
    // can be asserted on without one.
    void record_scroll_indicator(const RenderObject& node, const PaintEntry& box) {
        const auto* style = node.get_computed_style();
        const bool is_viewport = node.has_visible_size_override();
        // `hidden` clips without being scrollable, so it gets no indicator; only
        // `scroll`/`auto` (and the page itself) do.
        if (!is_viewport &&
            (!style || !node.is_scroll_container() || !Scroll::axis_is_user_scrollable(style->overflow_y))) {
            return;
        }
        // What the user can see: the window for the page, the padding box for a
        // container. The root's own box spans the whole document and says
        // nothing about how much of it is on screen, which is why the viewport
        // has to be substituted rather than derived.
        Rect visible = box.absolute;
        if (is_viewport) {
            if (!viewport_) {
                return;
            }
            visible = *viewport_;
        } else {
            const auto& border = style->border_width;
            visible = Rect{box.absolute.x + border.left, box.absolute.y + border.top,
                           std::max(0.0f, box.absolute.width - border.left - border.right),
                           std::max(0.0f, box.absolute.height - border.top - border.bottom)};
        }
        const auto thumb = Scroll::vertical_thumb_rect(visible, node.scroll_range(), node.scroll_offset());
        if (!thumb) {
            return;
        }
        PaintEntry entry;
        entry.node = &node;
        entry.absolute = *thumb;
        entry.alpha = box.alpha;
        // The container's OWN clip is deliberately absent: a box must not clip
        // away the indicator that says it is scrollable.
        entry.clip = box.clip;
        entry.kind = PaintEntry::Kind::ScrollIndicator;
        indicators_.push_back(entry);
    }

    const Rect* viewport_ = nullptr;
    std::vector<PaintEntry> indicators_;
};

}  // namespace

bool establishes_stacking_context(const Css::ComputedStyle* style) {
    if (!style) {
        return false;
    }
    // `opacity < 1` and a transform both group their subtree: the whole thing is
    // composited as one image, so nothing outside can be layered into the middle
    // of it. This is also why `PaintEntry::alpha` can be a single accumulated
    // float — no box between a context and its contents can carry an opacity.
    if (style->opacity < 1.0f || style->transform_has_translate) {
        return true;
    }
    // `fixed` and `sticky` always do, z-index or not (css-position-3 §4.1). For
    // fixed this is not a technicality: a header that scrolled away correctly but
    // painted UNDER the article would be indistinguishable from one that does not
    // work, which is why 10.3.1 had to land first.
    if (style->position == Position::Fixed || style->position == Position::Sticky) {
        return true;
    }
    // A positioned box makes a context only when it names a z-index. `auto` does
    // not, and conflating the two is the single most consequential error in a
    // z-index implementation: it walls off the element's descendants from the
    // sort they are supposed to take part in.
    return style->position != Position::Static && style->z_index.has_value();
}

std::vector<PaintEntry> build_paint_order(const RenderObject& root, const Rect* viewport) {
    Builder builder(viewport);
    return builder.build(root);
}

}  // namespace Hummingbird::Layout::Stacking
