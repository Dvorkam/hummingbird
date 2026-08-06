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
    float alpha = 1.0f;        // accumulated opacity
    std::optional<Rect> clip;  // every overflow clip in force, already intersected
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

std::optional<Visit> prepare(const RenderObject& node, const State& state, const Rect* viewport) {
    const auto* style = node.get_computed_style();

    // A translation moves the box and everything under it; folding it into the
    // offset here keeps `paint_self` unaware that transforms exist.
    Point offset = state.offset;
    if (style && style->transform_has_translate) {
        offset.x += style->transform_translate_x;
        offset.y += style->transform_translate_y;
    }
    const Rect& rect = node.get_rect();
    const Rect absolute{offset.x + rect.x, offset.y + rect.y, rect.width, rect.height};

    // Off-screen boxes are dropped with their subtree — unless they contain an
    // absolutely-positioned descendant, which may well be on screen even when
    // its ancestor is not.
    if (viewport && !rect_intersects(absolute, *viewport) && !node.has_absolute_descendant()) {
        return std::nullopt;
    }
    // Legacy `clip: rect(...)` collapsed to nothing is the accessibility
    // "visually hidden" pattern: the box and its subtree are gone, not merely
    // clipped.
    if (style && style->position == Position::Absolute && style->clip && style->clip->hides_content()) {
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
    visit.child_state.alpha = alpha;
    // The box's own clip applies to its contents, never to itself: CSS clips a
    // container's CONTENT, so its border and background stay whole.
    visit.child_state.clip = state.clip;
    if (const auto clip = Scroll::clip_rect_for(style, node.is_scroll_container(), node.has_absolute_descendant(),
                                                absolute, viewport)) {
        visit.child_state.clip = state.clip ? rect_intersection(*state.clip, *clip) : *clip;
    }
    return visit;
}

class Builder {
public:
    explicit Builder(const Rect* viewport) : viewport_(viewport) {}

    std::vector<PaintEntry> build(const RenderObject& root) {
        State state;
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
