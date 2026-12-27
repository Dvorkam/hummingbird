#include "layout/flex/FlexBox.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

#include "core/utils/Log.h"
#include "layout/debug/BoxDescription.h"
#include "layout/flow/FlowLayoutUtils.h"
#include "layout/geometry/PositioningUtils.h"
#include "layout/geometry/metrics/InlineBaselineUtils.h"
#include "layout/geometry/metrics/IntrinsicProbe.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird {
class IGraphicsContext;
}  // namespace Hummingbird

namespace Hummingbird::Layout {

namespace {

using Css::ComputedStyle;

struct FlexItem {
    RenderObject* box = nullptr;
    FlowLayout::ChildMargins margins;
    // The FLEX BASE SIZE (border-box), unclamped, and the HYPOTHETICAL main size,
    // which is the base held inside the item's min and max (CSS Flexbox §9.2
    // step 3, and §4.5 for the automatic minimum). Two values, not one: lines
    // are broken and grow-or-shrink is decided by the hypothetical size, but
    // free space is shared out from the BASE (§9.7). Folding the minimum into
    // the base gave every `flex: 1` item a head start of its own longest word,
    // so three equal cards came out 309.9 / 316.3 / 309.9 on novinky.cz where
    // Chrome has 312 each (T-LAYOUT-COMPRESSIBLE-REPLACED-MIN-CONTENT-1).
    float base_main = 0.0f;
    float hypothetical_main = 0.0f;
    float target_main = 0.0f;  // main size after grow/shrink
    // The used max main size, when there is one.
    std::optional<float> max_main;
    // The used MIN main size once it has been read: the authored
    // `min-width`/`min-height`, or else the automatic minimum, which costs a
    // layout and is read only where it can bind (see
    // `resolve_flexible_lengths`). Kept past the hypothetical size because
    // flexing has to respect it too: a shrink loop that floored at a literal 0
    // honoured `min-width: 50px` while sizing an item and ignored it while
    // squeezing it.
    std::optional<float> min_main;
    float cross = 0.0f;            // natural cross size (border-box)
    float baseline_ascent = 0.0f;  // border-box top -> first text baseline (row/baseline align)
    float grow = 0.0f;
    float shrink = 1.0f;
    int order = 0;
    bool has_explicit_cross = false;
    // This item will be laid out AGAIN once the line's cross size is known, so
    // stretch retries inside it can be deferred to that pass. Set before the
    // item is laid out, and honoured unconditionally afterwards -- a promise
    // that is not kept has silently thrown away every retry underneath it.
    bool restretch_promised = false;
    // The width this item CURRENTLY holds geometry from, or negative if the
    // geometry is not a layout at any known width. Not merely "the width the
    // basis pass used": anything that lays the item out again invalidates it,
    // and the probe below does exactly that. A COLUMN container measures an item by
    // laying it out at the available cross width and then, under the default
    // `align-items: stretch`, lays it out again at that same width - the
    // expressions are identical and nothing between them can change either. So
    // the second pass reproduced the rect the item already had at the cost of
    // its whole subtree, doubling per nesting level, which is what lemonde.fr's
    // card chain was made of (T-PERF-LAYOUT-CALL-MULTIPLIER-1).
    float measured_at_width = -1.0f;
    // Set when this item was laid out at a measuring width rather than a real
    // one, so its geometry is scratch and the final pass may not be skipped. The
    // same promise `measured_at_width = -1` makes for the column probe.
    bool measured_for_minimum = false;
    // Whether this item's flex base size came from an authored `width` or
    // `flex-basis` rather than from measuring its content.
    //
    // It decides whether the automatic minimum is worth asking for at all. A
    // basis derived from CONTENT is a max-content or shrink-to-fit width and is
    // therefore already at least the min-content width, so the floor could never
    // raise it; only an authored size can put the base below the item's own
    // content. That is what keeps the measurement off nearly every item on a
    // page.
    bool basis_is_authored = false;
    // Trace only (`HB_DEBUG_FLEX`): where the base size came from and the floor
    // the shrink loop was given, or negative if it never asked for one.
    const char* basis_source = "none";
    float shrink_floor = -1.0f;
};

// The border-box height a row gives an item it stretches: the room the line
// leaves it, held inside the item's own `min-height`/`max-height` (CSS Flexbox
// 9.4 step 11, "clamped according to the item's used min and max cross
// sizes"). Every stretch site goes through here because the height it imposes
// outranks whatever the item computes for itself, so the item's own layout
// never gets to apply those limits: a `min-height: 120px` item in an 80px row
// came out 80 (T-LAYOUT-FLEX-STRETCH-MINMAX-1).
float stretched_cross_height(const FlexItem& item, float line_room, std::optional<float> percent_height_basis) {
    return Metrics::clamp_border_box_height_to_min_max(item.box->get_computed_style(),
                                                       Metrics::compute_insets(*item.box), std::max(0.0f, line_room),
                                                       percent_height_basis);
}

// `HB_DEBUG_FLEX=<text>`: for every flex container whose tag, class or id
// contains <text>, log the sizes each line was resolved from -- the available
// main size and, per item, where the flex base size came from, the base, the
// floor the shrink loop used and the final main size.
//
// These are the numbers a "why is this item this wide" question is about, and
// none of them survive the pass: a dump of the finished tree shows the final
// width only. T-LAYOUT-FLEX-ITEM-NARROW-TEXT-1 named two suspects (the base
// size, or the min-content floor) that a rect cannot tell apart.
const std::string& flex_trace_filter() {
    static const std::string filter = [] {
        const char* value = std::getenv("HB_DEBUG_FLEX");
        return value ? std::string(value) : std::string{};
    }();
    return filter;
}

bool matches_flex_trace(const RenderObject& box) {
    if (flex_trace_filter().empty()) return false;
    return Debug::describe_box_identity(box).find(flex_trace_filter()) != std::string::npos;
}

const char* constraint_name(SizeConstraint constraint) {
    switch (constraint) {
        case SizeConstraint::Definite:
            return "definite";
        case SizeConstraint::MinContent:
            return "min-content";
        default:
            return "max-content";
    }
}

float main_margins(const FlexItem& item, bool row) {
    return row ? item.margins.left + item.margins.right : item.margins.top + item.margins.bottom;
}

float cross_margins(const FlexItem& item, bool row) {
    return row ? item.margins.top + item.margins.bottom : item.margins.left + item.margins.right;
}

// Whether the box can take part in an inline formatting context at all — not
// whether it is inline-LEVEL, which is a different question that
// `RenderObject::is_inline_level` now answers for painting order.
bool participates_in_inline_layout(RenderObject& box) {
    return static_cast<bool>(box.Inline());
}

// The floor `flex-shrink` may not squeeze an item below (CSS Flexbox §4.5,
// "Automatic Minimum Size of Flex Items").
//
// A flex item's `min-width: auto` is not zero: it resolves to the item's
// content-based minimum, so a row that runs out of room overflows rather than
// crushing its items. Without it, lemonde.fr's masthead rendered as
// `Interna/tional`, `Pla/nèt/e` and a left rail one character wide, because the
// shrink loop floored at a literal `0.0f` and every item was squeezed below its
// own longest word (T-LAYOUT-FLEX-AUTO-MIN-SIZE-1).
//
// Costly, and called accordingly. Measuring a content-based minimum means
// laying the subtree out again at a wrap width, which is precisely the per-item
// re-layout this milestone spent itself removing — so the caller asks only for
// items on a line that is ACTUALLY shrinking. A row with room to spare pays
// nothing, which is almost every row.
//
// ROW ONLY. The rule is written for both axes, but a content-based minimum
// HEIGHT is a different measurement — it depends on the width the item ends up
// with — and the reported defect is horizontal. Filed as
// T-LAYOUT-FLEX-AUTO-MIN-SIZE-COLUMN-1 rather than guessed at.
float automatic_minimum_main_size(IGraphicsContext& context, FlexItem& item, bool row, SizeConstraint constraint,
                                  float container_content_width) {
    if (!row) {
        return 0.0f;
    }
    const auto* child_style = item.box->get_computed_style();
    // Not while this container is itself being MEASURED.
    //
    // The floor protects geometry someone will look at; an intrinsic pass is
    // scratch, and a min-content pass is in the middle of defining what the
    // narrowest possible layout looks like — refusing to let its items shrink
    // would be answering the question with itself.
    //
    // It is also what keeps the cost linear. Measuring a minimum lays the item's
    // subtree out again, and a nested flex container inside that layout shrinks
    // too, and measures ITS items' minimums: the cost doubles per level, which
    // is the exact exponent this milestone removed. Measured at 3.3 layout calls
    // per box for three levels and 97.4 for nine before this line existed
    // (T-PERF-LAYOUT-CALL-MULTIPLIER-1 is the ticket that shape belongs to).
    if (is_intrinsic_measurement(constraint)) {
        return 0.0f;
    }
    // `overflow` other than `visible` switches the automatic minimum off — that
    // is the opt-out the spec gives an author who WANTS a crushable item, and
    // `min-width: 0` (an explicit minimum, handled by the caller) is the other.
    if (child_style && child_style->overflow_x != ComputedStyle::Overflow::Visible) {
        return 0.0f;
    }

    // Cached for the pass, because a container is laid out several times in one
    // — its own basis probe, its final pass, and again under every ancestor
    // that measures it — and re-measuring each time is what made this cost grow
    // with nesting depth rather than staying bounded.
    bool laid_out = false;
    // The probe measures min-content under an intrinsic pass, where a percentage
    // padding is correctly zero -- so it has to be added back before the result
    // is used as a border-box floor, exactly as the shrink-to-fit widths do.
    // Without it the floor came in under the padding it exists to protect, and
    // `force_rect_main` collapsed a 300px item to 114px in a 200px row.
    const float content_minimum = Metrics::probe_min_content(context, *item.box, &laid_out) +
                                  Metrics::percent_padding_inline(child_style, container_content_width);
    if (laid_out) {
        // Scratch geometry: the item is now laid out at 1px and the final pass
        // has to run, whatever else it would have concluded. A cache hit
        // touched nothing, so it makes no such claim.
        item.measured_for_minimum = true;
        item.measured_at_width = -1.0f;
    }
    // §4.5's "specified size suggestion" is the item's own `width` when that is
    // definite — NOT its flex base size, which is what this used to cap by.
    //
    // The difference is the whole point of the rule. `flex-basis: 20px` on a box
    // holding a 104px word says how big the item WANTS to be, and the automatic
    // minimum exists precisely to say it cannot have that: the floor is the
    // word. Capping by the base size made the floor 20px, so the basis silently
    // overrode the minimum meant to constrain it, and the text broke mid-word
    // again for items that had a basis at all.
    //
    // An authored `width` is different: it IS a statement about the box's size,
    // so an empty `width: 200px` item still has a content minimum of nothing and
    // may be squeezed to nothing.
    //
    // A PERCENTAGE counts, when it is definite. §4.5 defines the suggestion by
    // definiteness, not by spelling: `width: 10%` of a definite 400px container
    // is a definite 40px and caps a 104px word exactly as `width: 40px` does.
    // Testing `!has_percent` instead let the two disagree — 40 against 104 for
    // the same used width. Definiteness is not in doubt here: an intrinsic pass
    // returned above, so the container width this resolves against is a real
    // one.
    //
    // Both suggestions are held under the item's own max main size (§4.5:
    // "further clamped by the max main size if that is definite"), or the floor
    // outranks the maximum it exists alongside: a 300px picture with
    // `max-width: 100%` in a 200px row was floored at 300 and overflowed the row
    // (Chrome 200).
    float minimum = content_minimum;
    if (child_style && child_style->width.has_value()) {
        // With the percentage left out, the floor could come in UNDER the
        // padding it was supposed to protect, and `force_rect_main` then
        // collapsed the item below its own content: a 300px item with
        // `padding-left: 50%` shrank to 114px in a 200px row.
        const Metrics::Insets width_insets = Metrics::compute_insets(child_style, container_content_width);
        const float resolved = Metrics::resolve_axis_length(*child_style->width, container_content_width);
        const float specified = Metrics::resolve_border_box_width(child_style, resolved, width_insets);
        minimum = std::min(minimum, specified);
    }
    if (item.max_main) {
        minimum = std::min(minimum, *item.max_main);
    }
    return std::max(0.0f, minimum);
}

// CSS Flexbox §9.7, "Resolving Flexible Lengths", for one line: sets every
// item's `target_main`. `inner_main` is the space the items share, the
// container's inner main size less the line's gaps.
//
// Free space is shared out from each item's flex BASE size and the min/max are
// applied to the result, freezing the items they clamp and sharing again,
// until nothing more is clamped. Two things this replaced were not that:
// - The minimum was folded into the base before sharing, so a `flex: 1` item
//   holding a longer word started further ahead and stayed ahead: novinky.cz's
//   three cards were 309.9 / 316.3 / 309.9 where Chrome shares 936px into 312
//   each, and making a picture's min-content smaller (CSS Sizing 3 §5.2.2)
//   moved them further apart (310.2 / 322.7 / 303.2), because the cards'
//   minimums then differed more (T-LAYOUT-COMPRESSIBLE-REPLACED-MIN-CONTENT-1).
// - Growing never looked at `max-width`, so a growing item took its share and
//   overflowed its own maximum instead of handing the rest to its siblings.
//
// Clamping and freezing are what make the shares add up. Two 100px items in a
// 150px container, the first with `min-width: 100px`: one pass gives each 75,
// the first clamps back to 100, and the line is 175px wide inside a 150px box.
// The 50px the first item refused to give has to come out of the second, and
// only a second pass can move it there.
//
// `read_min_main` returns an item's used minimum, measuring the automatic
// minimum on first use. It is asked only where the answer can bind, because
// that measurement lays the item's subtree out again
// (`automatic_minimum_main_size`): an authored `min-width`, and an automatic
// minimum already measured for an authored basis, are always applied; any other
// item only once its share falls BELOW its base, since a base measured from the
// content is at least its min-content width. In practice that is a line that is
// actually shrinking, which is the cost profile the floor was written for.
template <typename ReadMinMain>
void resolve_flexible_lengths(FlexItem* items, size_t count, float inner_main, bool row, ReadMinMain&& read_min_main) {
    float sum_hypothetical = 0.0f;
    for (size_t i = 0; i < count; ++i) {
        sum_hypothetical += items[i].hypothetical_main + main_margins(items[i], row);
    }
    // Step 1: grow when the hypothetical sizes leave room, shrink otherwise.
    const bool growing = sum_hypothetical < inner_main;

    // Step 2: an item that cannot flex in that direction is frozen at its
    // hypothetical size -- a zero factor, or a base its own min (growing) or
    // max (shrinking) already moved the other way.
    std::vector<bool> frozen(count, false);
    for (size_t i = 0; i < count; ++i) {
        FlexItem& item = items[i];
        item.target_main = item.hypothetical_main;
        const float factor = growing ? item.grow : item.shrink;
        frozen[i] = factor <= 0.0f || (growing && item.base_main > item.hypothetical_main) ||
                    (!growing && item.base_main < item.hypothetical_main);
    }

    // Step 3: frozen items count at their target, the rest at their base.
    const auto free_space = [&] {
        float used = 0.0f;
        for (size_t i = 0; i < count; ++i) {
            used += (frozen[i] ? items[i].target_main : items[i].base_main) + main_margins(items[i], row);
        }
        return inner_main - used;
    };
    const float initial_free_space = free_space();

    // Step 4. Bounded by the item count: every pass that does not stop freezes
    // at least one item.
    std::vector<float> violation(count, 0.0f);
    for (size_t pass = 0; pass <= count; ++pass) {
        float sum_factors = 0.0f;
        float sum_scaled_shrink = 0.0f;
        bool any_unfrozen = false;
        for (size_t i = 0; i < count; ++i) {
            if (frozen[i]) {
                continue;
            }
            any_unfrozen = true;
            sum_factors += growing ? items[i].grow : items[i].shrink;
            sum_scaled_shrink += items[i].shrink * items[i].base_main;
        }
        if (!any_unfrozen) {
            break;
        }
        float remaining = free_space();
        // Factors summing to less than one share out only that fraction.
        if (sum_factors < 1.0f) {
            const float fraction = initial_free_space * sum_factors;
            if (std::abs(fraction) < std::abs(remaining)) {
                remaining = fraction;
            }
        }

        float total_violation = 0.0f;
        for (size_t i = 0; i < count; ++i) {
            violation[i] = 0.0f;
            if (frozen[i]) {
                continue;
            }
            FlexItem& item = items[i];
            float target = item.base_main;
            if (remaining != 0.0f) {
                if (growing) {
                    target += remaining * (item.grow / sum_factors);
                } else if (sum_scaled_shrink > 0.0f) {
                    target += remaining * (item.shrink * item.base_main / sum_scaled_shrink);
                }
            }
            float clamped = target;
            if (item.max_main) {
                clamped = std::min(clamped, *item.max_main);
            }
            if (item.min_main || clamped < item.base_main) {
                clamped = std::max(clamped, read_min_main(item));
            }
            clamped = std::max(0.0f, clamped);
            item.target_main = clamped;
            violation[i] = clamped - target;
            total_violation += violation[i];
        }

        // Nothing clamped, or the clamps cancel: every share stands.
        constexpr float kNoViolation = 1e-3f;
        if (std::abs(total_violation) < kNoViolation) {
            break;
        }
        // Otherwise freeze the side that won: the items held up by their
        // minimum when the clamps added space, those held down by their
        // maximum when they took it away.
        for (size_t i = 0; i < count; ++i) {
            if (!frozen[i] && (total_violation > 0.0f ? violation[i] > 0.0f : violation[i] < 0.0f)) {
                frozen[i] = true;
            }
        }
    }
}

void force_rect_main(RenderObject& box, bool row, float target) {
    Rect rect = box.get_rect();
    if (row) {
        if (std::abs(rect.width - target) > 0.5f) {
            rect.width = target;
            box.set_rect(rect);
        }
    } else {
        if (std::abs(rect.height - target) > 0.5f) {
            rect.height = target;
            box.set_rect(rect);
        }
    }
}

void apply_explicit_height(RenderObject& box, const ComputedStyle* style,
                           std::optional<float> container_content_height) {
    if (!style || !style->height.has_value()) {
        return;
    }
    if (style->height->has_percent && !container_content_height) {
        return;
    }
    float reference = container_content_height.value_or(0.0f);
    float resolved = Metrics::resolve_axis_length(*style->height, reference);
    Metrics::Insets insets = Metrics::compute_insets(style);
    Rect rect = box.get_rect();
    rect.height = std::max(rect.height, Metrics::resolve_border_box_height(style, resolved, insets));
    box.set_rect(rect);
}

}  // namespace

bool FlexBox::places_children_by_own_height() const {
    const auto* style = get_computed_style();
    if (!style) {
        return true;  // the defaults: a row whose items stretch
    }
    const bool row = style->flex_direction == ComputedStyle::FlexDirection::Row ||
                     style->flex_direction == ComputedStyle::FlexDirection::RowReverse;
    if (!row) {
        // The height is the main axis: `justify-content` and `flex-grow` both
        // hand out whatever of it the items do not use.
        return true;
    }
    return style->align_items == ComputedStyle::AlignItems::Center ||
           style->align_items == ComputedStyle::AlignItems::FlexEnd ||
           style->align_items == ComputedStyle::AlignItems::Stretch;
}

void FlexBox::layout_impl(IGraphicsContext& context, const LayoutInput& input) {
    const SizeConstraint constraint = input.constraint;
    // Read BEFORE any probe below opens a scope of its own, or it would report
    // this container's own scratch work rather than an ancestor's intent.
    const bool items_are_provisional = Metrics::geometry_is_provisional();
    const auto* style = get_computed_style();
    Metrics::BoxMetrics metrics =
        Metrics::compute_box_metrics(*this, input, m_rect, Metrics::BoxWidthPolicy::WidthAndMax);
    const Metrics::Insets insets = metrics.insets;

    const bool row = !style || style->flex_direction == ComputedStyle::FlexDirection::Row ||
                     style->flex_direction == ComputedStyle::FlexDirection::RowReverse;
    const bool reversed = style && (style->flex_direction == ComputedStyle::FlexDirection::RowReverse ||
                                    style->flex_direction == ComputedStyle::FlexDirection::ColumnReverse);

    const bool wrap = style && style->flex_wrap != ComputedStyle::FlexWrap::NoWrap;
    const bool wrap_reverse = style && style->flex_wrap == ComputedStyle::FlexWrap::WrapReverse;

    // `gap` is space the items do not get. It is subtracted before grow and
    // shrink divide what is left, exactly as a margin would be, and it has to
    // appear in every place that counts main-axis space or the parts disagree:
    // line breaking, free space, placement, the container's own cross size, and
    // the intrinsic measurement in `Metrics::intrinsic_content_right`.
    //
    // The properties have parsed, resolved and been stored on `ComputedStyle`
    // since grid needed them, and `GridBox` has used them all along — flex
    // simply never read the two fields, so every gapped flex row on the web
    // drew tighter than its author asked, silently and without a warning to say
    // so (T-LAYOUT-FLEX-GAP-1).
    //
    // Which field is which axis depends on direction: `column-gap` separates
    // things laid out along a row.
    const float main_gap = style ? (row ? style->column_gap : style->row_gap) : 0.0f;
    const float cross_gap = style ? (row ? style->row_gap : style->column_gap) : 0.0f;
    const auto gaps_between = [](size_t count, float gap) {
        return count > 1 ? gap * static_cast<float>(count - 1) : 0.0f;
    };

    // The container's own content height, when it has a definite one -- both the
    // cross extent items stretch into and the containing-block height they
    // resolve their percentages against. Shared with every other formatting
    // context rather than computed here: this was a private copy of the same
    // rule, and it read `bounds.height`, which no caller ever filled in
    // (story 10.4.2).
    const std::optional<float> definite_content_height = Metrics::offered_content_height(*this, input, insets);

    // Collect flex items. Out-of-flow boxes are not items: they reserve no
    // space and the line lays out as though they were not there.
    //
    // `is_out_of_flow`, not `is_absolute` — asking the narrower question left a
    // `position: fixed` child being grown and shrunk as an item, which is the
    // exact mistake that header warns about. `Metrics::intrinsic_content_right`
    // asks the same question through the same predicate, so the measurement
    // cannot describe a set of items the layout does not have.
    std::vector<FlexItem> items;
    items.reserve(m_children.size());
    for (auto& child : m_children) {
        const auto* child_style = child->get_computed_style();
        if (Positioning::is_out_of_flow(child_style)) {
            continue;
        }
        FlexItem item;
        item.box = child.get();
        item.margins = FlowLayout::compute_child_margins(child_style, false, metrics.content_width, constraint);
        if (child_style) {
            item.grow = child_style->flex_grow;
            item.shrink = child_style->flex_shrink;
            item.order = child_style->order;
            item.has_explicit_cross = row ? child_style->height.has_value() : child_style->width.has_value();
        }
        items.push_back(item);
    }
    std::stable_sort(items.begin(), items.end(),
                     [](const FlexItem& a, const FlexItem& b) { return a.order < b.order; });

    const float main_available =
        row ? metrics.content_width : (definite_content_height ? *definite_content_height : -1.0f);

    // Pass 1: flex base sizes from basis -> explicit size -> content, and the
    // hypothetical main sizes they clamp to.
    for (auto& item : items) {
        const auto* child_style = item.box->get_computed_style();
        // Against the CONTAINER's content box: the item's own flexed size is not
        // known yet, and would be the wrong basis anyway. Without this the item
        // was sized as if its percentage padding were zero, `force_rect_main`
        // then pinned it back to that size after the child had resolved 200px of
        // padding inside itself, and the next item was placed over the overlap.
        const Metrics::Insets child_insets = Metrics::compute_insets(child_style, metrics.content_width);

        std::optional<float> basis;
        if (child_style && child_style->flex_basis.has_value()) {
            const auto& fb = *child_style->flex_basis;
            // A percentage basis needs a definite main size; without one it falls
            // through to explicit size / content, like an auto basis.
            if (!fb.has_percent || main_available >= 0.0f) {
                float value = fb.resolve(main_available);
                basis = row ? Metrics::resolve_border_box_width(child_style, value, child_insets)
                            : Metrics::resolve_border_box_height(child_style, value, child_insets);
                item.basis_source = "flex-basis";
            }
        }
        if (!basis && child_style) {
            // `length_constrains`, not a bare resolve: a percentage needs a
            // definite containing block, and during an intrinsic pass there is
            // none — `metrics.content_width` is then a ~100000px probe. Without
            // this the item's basis becomes a fraction of the probe, which is
            // the same shape as the 22129px `<td>` story 10.4.1 was written to
            // fix (see doc/dev_guide/width_resolution.md).
            if (row && child_style->width.has_value() && Metrics::length_constrains(*child_style->width, constraint)) {
                float resolved = Metrics::resolve_axis_length(*child_style->width, metrics.content_width);
                basis = Metrics::resolve_border_box_width(child_style, resolved, child_insets);
                item.basis_source = "width";
            } else if (!row && child_style->height.has_value() &&
                       !(child_style->height->has_percent && !definite_content_height)) {
                float reference = definite_content_height.value_or(0.0f);
                float resolved = Metrics::resolve_axis_length(*child_style->height, reference);
                basis = Metrics::resolve_border_box_height(child_style, resolved, child_insets);
            }
        }
        if (!basis) {
            if (row) {
                if (participates_in_inline_layout(*item.box)) {
                    item.box->layout(context, {{0.0f, 0.0f, metrics.content_width, 0.0f},
                                               constraint,
                                               metrics.content_width,
                                               definite_content_height});
                    basis = item.box->get_rect().width;
                    item.basis_source = "inline-layout-at-container-width";
                } else {
                    // A display:block item stretches to fill this oversized probe
                    // box; derive its width from content instead, or it balloons
                    // to ~kIntrinsicProbeWidth (T-LAYOUT-SHRINK-TO-FIT-1, same
                    // bug as T-LAYOUT-TABLE-INTRINSIC-BLOCK-1).
                    //
                    // The probe is the shared, pass-cached one: a flex item that
                    // is measured here and laid out again below costs its whole
                    // subtree twice, and nested flex containers multiply that
                    // per level exactly as nested inline-blocks did
                    // (T-PERF-LAYOUT-CALL-MULTIPLIER-1). The item IS laid out
                    // again below, so everything measured under it is scratch.
                    Metrics::ProvisionalGeometryScope provisional(true);
                    //
                    // The width comes from the PROBE, never from the item's
                    // rects: on a cache hit the probe lays nothing out, and the
                    // rects are then whatever pass touched the item last.
                    basis = Metrics::probe_max_content(context, *item.box).max_content_width +
                            Metrics::percent_padding_inline(child_style, metrics.content_width);
                    item.basis_source = "max-content-probe";
                }
            } else {
                float available = std::max(0.0f, metrics.content_width - item.margins.left - item.margins.right);
                item.box->layout(
                    context,
                    {{0.0f, 0.0f, available, 0.0f}, constraint, metrics.content_width, definite_content_height});
                item.measured_at_width = available;
                basis = item.box->get_rect().height;
            }
        }

        // The base stays as it is; the hypothetical size is the base held
        // inside the main-axis min/max where they resolve.
        item.base_main = std::max(0.0f, *basis);
        float clamped = item.base_main;
        if (child_style) {
            auto resolve_constraint =
                [&](const std::optional<ComputedStyle::LengthValue>& value) -> std::optional<float> {
                if (!value.has_value()) {
                    return std::nullopt;
                }
                float reference = row ? metrics.content_width : definite_content_height.value_or(-1.0f);
                if (value->has_percent && reference < 0.0f) {
                    return std::nullopt;
                }
                float resolved = value->resolve(reference);
                return row ? Metrics::resolve_border_box_width(child_style, resolved, child_insets)
                           : Metrics::resolve_border_box_height(child_style, resolved, child_insets);
            };
            auto min_main =
                row ? resolve_constraint(child_style->min_width) : resolve_constraint(child_style->min_height);
            auto max_main =
                row ? resolve_constraint(child_style->max_width) : resolve_constraint(child_style->max_height);
            if (max_main) {
                clamped = std::min(clamped, *max_main);
            }
            if (min_main) {
                clamped = std::max(clamped, *min_main);
            }
            item.max_main = max_main;
            item.min_main = min_main;
        }
        // The automatic minimum floors the HYPOTHETICAL main size, not just the
        // shrunk one. An item with `flex-basis: 20px` around a 104px word is
        // 104px wide in a container with room to spare — the minimum is a real
        // minimum, not a limit on how far shrinking may go.
        //
        // Asked only where it can possibly bind, which is the whole reason this
        // is affordable. A basis derived from CONTENT — `width: auto` with no
        // `flex-basis`, which is nearly every item on a page — is a max-content
        // or shrink-to-fit width and therefore already at least the min-content
        // width, so the floor could never raise it. Only an authored `width` or
        // `flex-basis` can put the base below the item's own content.
        item.basis_is_authored =
            child_style && (child_style->flex_basis.has_value() ||
                            (row ? child_style->width.has_value() : child_style->height.has_value()));
        if (row && item.basis_is_authored && !item.min_main) {
            item.min_main = automatic_minimum_main_size(context, item, row, constraint, metrics.content_width);
            clamped = std::max(clamped, *item.min_main);
        }
        item.hypothetical_main = clamped;
    }

    // Break items into flex lines. Wrapping needs a definite main size to wrap
    // against; an indefinite main axis is treated as a single unbounded line.
    struct FlexLine {
        size_t begin = 0;
        size_t end = 0;
        float cross = 0.0f;
        float baseline = 0.0f;  // shared baseline offset for align-items: baseline
    };
    std::vector<FlexLine> lines;
    if (wrap && main_available >= 0.0f && !items.empty()) {
        size_t start = 0;
        float run = 0.0f;
        for (size_t i = 0; i < items.size(); ++i) {
            const float outer = items[i].hypothetical_main + main_margins(items[i], row);
            // The gap rides with the item that follows it: it is what an item
            // costs to ADD to a line that is already occupied, so it decides
            // wrapping as much as the item's own size does.
            const float cost = (i > start) ? outer + main_gap : outer;
            if (i > start && run + cost > main_available + 0.5f) {
                lines.push_back({start, i, 0.0f});
                start = i;
                run = outer;
                continue;
            }
            run += cost;
        }
        lines.push_back({start, items.size(), 0.0f});
    } else {
        lines.push_back({0, items.size(), 0.0f});
    }

    const auto align = style ? style->align_items : ComputedStyle::AlignItems::Stretch;
    const auto justify = style ? style->justify_content : ComputedStyle::JustifyContent::FlexStart;
    const float cross_axis_extent = row ? definite_content_height.value_or(0.0f) : metrics.content_width;

    // Phase A: per line, distribute free space and lay each item out at its
    // target main size, then measure the line's cross extent.
    for (auto& line : lines) {
        float sum_outer = 0.0f;
        for (size_t i = line.begin; i < line.end; ++i) {
            sum_outer += items[i].hypothetical_main + main_margins(items[i], row);
        }
        const float line_gaps = gaps_between(line.end - line.begin, main_gap);
        const float container_main = main_available >= 0.0f ? main_available : sum_outer + line_gaps;
        const float free_space = container_main - sum_outer - line_gaps;
        const auto read_min_main = [&](FlexItem& item) {
            if (!item.min_main) {
                item.min_main = automatic_minimum_main_size(context, item, row, constraint, metrics.content_width);
            }
            item.shrink_floor = *item.min_main;
            return *item.min_main;
        };
        resolve_flexible_lengths(items.data() + line.begin, line.end - line.begin, container_main - line_gaps, row,
                                 read_min_main);

        if (matches_flex_trace(*this)) {
            HB_LOG_INFO("[flex] " << Debug::describe_box_identity(*this) << " " << (row ? "row" : "column")
                                  << " constraint=" << constraint_name(constraint)
                                  << " main_available=" << main_available << " sum_outer=" << sum_outer
                                  << " free_space=" << free_space << " items=" << (line.end - line.begin));
            for (size_t i = line.begin; i < line.end; ++i) {
                const FlexItem& item = items[i];
                HB_LOG_INFO("[flex]   " << Debug::describe_box_identity(*item.box)
                                        << " basis_from=" << item.basis_source << " base=" << item.base_main
                                        << " hypothetical=" << item.hypothetical_main << " grow=" << item.grow
                                        << " shrink=" << item.shrink << " floor=" << item.shrink_floor
                                        << " final=" << item.target_main);
            }
        }

        for (size_t i = line.begin; i < line.end; ++i) {
            FlexItem& item = items[i];
            const auto* child_style = item.box->get_computed_style();
            if (row) {
                // When an ANCESTOR is going to lay this container out again,
                // its items' rects are discarded with it, so an item already
                // probed above is laid out for nothing. The probe stretched it
                // to the oversized available width, at which nothing wraps —
                // and the main size resolved while measuring is its max-content
                // size, at which nothing wraps either — so the height the probe
                // left is the height this pass would compute. `force_rect_main`
                // below supplies the width, the only part that differs.
                //
                // Same argument as `measure_atomic_inline`'s, and the same
                // exponent if it is missed: nested flex containers cost double
                // per level, measured at 2046 layout calls for nine levels of
                // 21 boxes (T-PERF-LAYOUT-CALL-MULTIPLIER-1).
                // `measured_for_minimum` overrides the skip. The skip's premise
                // is that the item still holds the probe geometry an ancestor
                // will overwrite; measuring its automatic minimum laid it out at
                // 1px, so that premise is false and the cache entry saying
                // otherwise is stale. Leaving it out is how the first probe leak
                // shipped — a skip is a promise that some other pass will redo
                // the work, and the promise has to be re-checked whenever
                // anything touches the box in between.
                // Will this item be laid out again once the line's cross size is
                // known? Only then can the stretch retries inside it be
                // deferred, and only then is deferring them free rather than
                // wrong. `align-items: stretch` is the default, so this is the
                // ordinary case rather than an exotic one.
                //
                // Two kinds of item need it: one with a percentage height
                // somewhere underneath, and one that places its own children
                // by its height (`places_children_by_own_height`), which
                // growing the rect afterwards leaves where the old height put
                // them (T-LAYOUT-FLEX-STRETCH-REALIGN-1). The second kind is
                // promised like the first rather than redone only when it
                // turns out to have grown: a redo that is not promised cannot
                // defer the redos underneath it, and nests of such items
                // (stretched, centred, stretched, ...) then double per level.
                //
                // NOT promised while a retry is already deferred above: inside
                // such a region every pass is going to be redone anyway, so
                // promising again would reintroduce the second pass at every
                // level, which is the exponent this exists to remove.
                //
                // And not promised when there is nothing to wait for. A row
                // that cannot wrap and has a definite height has one line, and
                // that line is as tall as the row (CSS Flexbox §9.4 step 8):
                // the stretched size is known before the item is laid out, so
                // it is laid out ONCE, at it. That is the cheap half of
                // T-LAYOUT-FLEX-STRETCH-REALIGN-1 and the reason its other
                // half cannot multiply: a stretched item laid out again at its
                // final height is a container with a definite height, so
                // everything stretched underneath it takes this path.
                const bool stretches = align == ComputedStyle::AlignItems::Stretch && !item.has_explicit_cross;
                const std::optional<float> stretched_up_front =
                    stretches && !wrap && definite_content_height.has_value()
                        ? std::optional<float>(stretched_cross_height(
                              item, *definite_content_height - item.margins.top - item.margins.bottom,
                              definite_content_height))
                        : std::nullopt;
                item.restretch_promised =
                    stretches && !stretched_up_front.has_value() &&
                    (item.box->subtree_needs_definite_height() || item.box->places_children_by_own_height()) &&
                    !Metrics::stretch_retry_is_deferred();
                if (item.measured_for_minimum || !items_are_provisional || !Metrics::has_probe_geometry(*item.box)) {
                    // A flex item's containing block is the flex container's
                    // CONTENT box, so that is the height its percentages resolve
                    // against -- not the item's own flexed main size.
                    //
                    // And its WIDTH is the flexed main size, imposed rather than
                    // handed over as space: as space, a `width: 50%` item
                    // resolved its percentage again against its own flexed size
                    // and laid its content out at a quarter of the row, and a
                    // `width: 300px; flex-grow: 1` item laid its content out at
                    // 300 inside a wider box (T-LAYOUT-PERCENT-WIDTH-BASIS-1).
                    Metrics::DeferredStretchScope deferred(item.restretch_promised);
                    LayoutInput final_pass{Rect{0.0f, 0.0f, item.target_main, 0.0f}, constraint, metrics.content_width,
                                           definite_content_height};
                    final_pass.imposed_width = item.target_main;
                    final_pass.imposed_height = stretched_up_front;
                    item.box->layout(context, final_pass);
                } else {
                    item.box->note_skipped_pass(RenderObject::SkippedPass::FlexRowFinal);
                }
                force_rect_main(*item.box, row, item.target_main);
                apply_explicit_height(*item.box, child_style, definite_content_height);
                item.cross = item.box->get_rect().height;
                // First-line baseline, measured from the item's border-box top
                // (approximated from the item's own font metrics).
                const Metrics::Insets child_insets = Metrics::compute_insets(*item.box);
                item.baseline_ascent = std::min(
                    item.cross, child_insets.top + InlineBaselineUtils::estimate_text_ascent(context, child_style));
            } else {
                float cross_avail = std::max(0.0f, metrics.content_width - item.margins.left - item.margins.right);
                float layout_width = cross_avail;
                bool has_width = child_style && child_style->width.has_value();
                if (align != ComputedStyle::AlignItems::Stretch && !has_width &&
                    !participates_in_inline_layout(*item.box)) {
                    {
                        Metrics::ProvisionalGeometryScope provisional(true);
                        layout_width =
                            std::min(cross_avail, Metrics::probe_max_content(context, *item.box).max_content_width);
                    }
                    // The probe just laid this item out at ~100000px, so
                    // whatever the basis pass measured it at no longer
                    // describes it. Forgetting that is what left a seznam.cz
                    // login button 100000px wide: the widths still matched, the
                    // final pass was skipped as redundant, and the item kept
                    // the probe geometry the probe had just written over it
                    // (T-LAYOUT-FLEX-ITEM-PROBE-LEAK-1).
                    item.measured_at_width = -1.0f;
                }
                // Only if this is not the width it was already measured at.
                // `force_rect_main` and `apply_explicit_height` below still run
                // either way - they act on the rect, not on the subtree.
                if (layout_width != item.measured_at_width) {
                    item.box->layout(
                        context,
                        {{0.0f, 0.0f, layout_width, 0.0f}, constraint, metrics.content_width, definite_content_height});
                } else {
                    item.box->note_skipped_pass(RenderObject::SkippedPass::FlexColumnFinal);
                }
                apply_explicit_height(*item.box, child_style, std::nullopt);
                force_rect_main(*item.box, row, item.target_main);
                item.cross = item.box->get_rect().width;
            }
        }

        float measured = 0.0f;
        for (size_t i = line.begin; i < line.end; ++i) {
            measured = std::max(measured, items[i].cross + cross_margins(items[i], row));
        }
        line.cross = measured;

        // For baseline alignment, items shift so their first-line baselines
        // coincide; the line height must cover the deepest resulting extent.
        if (row && align == ComputedStyle::AlignItems::Baseline) {
            float shared = 0.0f;
            for (size_t i = line.begin; i < line.end; ++i) {
                shared = std::max(shared, items[i].margins.top + items[i].baseline_ascent);
            }
            line.baseline = shared;
            float baseline_cross = 0.0f;
            for (size_t i = line.begin; i < line.end; ++i) {
                float top = shared - items[i].baseline_ascent;  // border-box top offset
                baseline_cross = std::max(baseline_cross, top + items[i].cross + items[i].margins.bottom);
            }
            line.cross = std::max(line.cross, baseline_cross);
        }
    }

    // A single line stretches to fill a definite cross extent (so align works
    // against the whole container); multiple lines keep their measured heights.
    float total_cross = gaps_between(lines.size(), cross_gap);
    for (const auto& line : lines) {
        total_cross += line.cross;
    }
    if (lines.size() == 1 && cross_axis_extent > total_cross) {
        lines.front().cross = cross_axis_extent;
        total_cross = cross_axis_extent;
    }

    // Phase B: assign each line a cross band (wrap-reverse stacks bottom-up),
    // then position items along the main axis and align them on the cross axis.
    const float main_start = row ? insets.left : insets.top;
    const float cross_start = row ? insets.top : insets.left;
    float cross_cursor = cross_start;
    for (size_t line_index = 0; line_index < lines.size(); ++line_index) {
        const FlexLine& line = lines[wrap_reverse ? lines.size() - 1 - line_index : line_index];
        const size_t count = line.end - line.begin;

        float leftover = (main_available >= 0.0f ? main_available : 0.0f);
        if (main_available >= 0.0f) {
            for (size_t i = line.begin; i < line.end; ++i) {
                leftover -= items[i].target_main + main_margins(items[i], row);
            }
            // Gaps are already spent, so `justify-content` may not hand them out
            // again. Without this, `space-between` on a gapped row distributes
            // the gutters a second time and the items drift apart.
            leftover -= gaps_between(count, main_gap);
        }

        float lead = 0.0f;
        float between = 0.0f;
        if (count > 0) {
            switch (justify) {
                case ComputedStyle::JustifyContent::FlexEnd:
                    lead = leftover;
                    break;
                case ComputedStyle::JustifyContent::Center:
                    lead = leftover / 2.0f;
                    break;
                case ComputedStyle::JustifyContent::SpaceBetween:
                    if (leftover > 0.0f && count > 1) {
                        between = leftover / static_cast<float>(count - 1);
                    }
                    break;
                case ComputedStyle::JustifyContent::SpaceAround:
                    if (leftover > 0.0f) {
                        between = leftover / static_cast<float>(count);
                        lead = between / 2.0f;
                    }
                    break;
                case ComputedStyle::JustifyContent::SpaceEvenly:
                    if (leftover > 0.0f) {
                        between = leftover / static_cast<float>(count + 1);
                        lead = between;
                    }
                    break;
                case ComputedStyle::JustifyContent::FlexStart:
                default:
                    break;
            }
        }

        float cursor = main_start + lead;
        for (size_t offset = 0; offset < count; ++offset) {
            FlexItem& item = items[line.begin + (reversed ? count - 1 - offset : offset)];
            const float main_margin_start = row ? item.margins.left : item.margins.top;
            const float main_margin_end = row ? item.margins.right : item.margins.bottom;
            const float cross_margin_start = row ? item.margins.top : item.margins.left;
            const float cross_margin_end = row ? item.margins.bottom : item.margins.right;

            float cross_offset = cross_cursor + cross_margin_start;
            const float item_cross_extent = item.cross + cross_margin_start + cross_margin_end;
            switch (align) {
                case ComputedStyle::AlignItems::Center:
                    cross_offset += std::max(0.0f, (line.cross - item_cross_extent) / 2.0f);
                    break;
                case ComputedStyle::AlignItems::FlexEnd:
                    cross_offset += std::max(0.0f, line.cross - item_cross_extent);
                    break;
                case ComputedStyle::AlignItems::Stretch:
                    if (row && !item.has_explicit_cross && item.restretch_promised) {
                        // The promised redo, and it runs whether or not the item
                        // actually grew: the pass that produced this geometry
                        // deferred every stretch retry underneath it on the
                        // strength of this call, so skipping it because the
                        // stretch turned out to be a no-op would leave those
                        // subtrees laid out for a height nobody ever confirmed.
                        const float stretched = stretched_cross_height(
                            item, line.cross - cross_margin_start - cross_margin_end, definite_content_height);
                        LayoutInput restretch{Rect{0.0f, 0.0f, item.target_main, 0.0f}, constraint,
                                              metrics.content_width, definite_content_height};
                        restretch.imposed_width = item.target_main;
                        if (stretched > item.box->get_rect().height) {
                            restretch.imposed_height = stretched;
                        }
                        item.box->layout(context, restretch);
                        force_rect_main(*item.box, row, item.target_main);
                        item.cross = item.box->get_rect().height;
                    } else if (row && !item.has_explicit_cross) {
                        // Nothing under here reads a height -- or a retry is
                        // already promised further up and will cover this one --
                        // so growing the rect IS the whole operation. This is
                        // the common case and it stays one pass.
                        //
                        // A stretched item has a definite cross size even though
                        // it never states one, the line supplied it; when
                        // something inside cares, the promised branch above lays
                        // the subtree out again knowing it. Growing the rect
                        // alone in THAT case is the stale-height shape the table
                        // row's stretch and the grid's had, and the one that
                        // shows on real pages: a `height: 100%` child of a
                        // stretched flex item came out zero.
                        Rect rect = item.box->get_rect();
                        const float stretched = stretched_cross_height(
                            item, line.cross - cross_margin_start - cross_margin_end, definite_content_height);
                        if (stretched > rect.height) {
                            rect.height = stretched;
                            item.box->set_rect(rect);
                            item.cross = rect.height;
                        }
                    }
                    break;
                case ComputedStyle::AlignItems::Baseline:
                    // Align first-line baselines (row only); shift each item so
                    // its baseline meets the line's shared baseline.
                    if (row) {
                        cross_offset = cross_cursor + std::max(0.0f, line.baseline - item.baseline_ascent);
                    }
                    break;
                case ComputedStyle::AlignItems::FlexStart:
                default:
                    break;
            }

            Rect rect = item.box->get_rect();
            if (row) {
                rect.x = cursor + main_margin_start;
                rect.y = cross_offset;
            } else {
                rect.x = cross_offset;
                rect.y = cursor + main_margin_start;
            }
            item.box->set_rect(rect);
            cursor += main_margin_start + item.target_main + main_margin_end + between + main_gap;
        }
        cross_cursor += line.cross + cross_gap;
    }

    // Container cross size (height for row, unchanged content model for column).
    //
    // A definite height IS the used height, on both axes: lines taller than it
    // overflow the container rather than growing it, exactly as a block's
    // content does. The row used to take `max(definite, lines)` -- a floor,
    // introduced with flex-wrap and never stated -- so a `height: 50px` header
    // holding a 200px item pushed the page down by 150px, while the same
    // header as a COLUMN did not.
    if (row) {
        float content_height = definite_content_height ? *definite_content_height : total_cross;
        m_rect.height = insets.top + content_height + insets.bottom;
    } else {
        float total_main = gaps_between(items.size(), main_gap);
        for (auto& item : items) {
            total_main += item.target_main + main_margins(item, row);
        }
        float content_height = definite_content_height ? *definite_content_height : total_main;
        m_rect.height = insets.top + content_height + insets.bottom;
    }

    // Honor min/max height like other boxes.
    m_rect.height =
        Metrics::clamp_border_box_height_to_min_max(style, insets, m_rect.height, input.percent_height_basis);
}

}  // namespace Hummingbird::Layout
