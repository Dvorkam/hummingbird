#pragma once

#include <algorithm>
#include <optional>

#include "layout/RenderObject.h"
#include "layout/geometry/Geometry.h"
#include "layout/geometry/PositionPredicates.h"
#include "layout/geometry/SizeConstraint.h"
#include "layout/geometry/metrics/IntrinsicProbe.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Layout::Metrics {

enum class BoxWidthPolicy {
    Ignore,
    WidthOnly,
    WidthAndMax,
};

struct Insets {
    float left = 0.0f;
    float right = 0.0f;
    float top = 0.0f;
    float bottom = 0.0f;
};

struct BoxMetrics {
    Insets insets;
    float content_width = 0.0f;
};

inline Insets compute_insets(const Css::ComputedStyle* style) {
    float padding_left = style ? style->padding.left : 0.0f;
    float padding_right = style ? style->padding.right : 0.0f;
    float padding_top = style ? style->padding.top : 0.0f;
    float padding_bottom = style ? style->padding.bottom : 0.0f;
    float border_left = style ? style->border_width.left : 0.0f;
    float border_right = style ? style->border_width.right : 0.0f;
    float border_top = style ? style->border_width.top : 0.0f;
    float border_bottom = style ? style->border_width.bottom : 0.0f;
    return {padding_left + border_left, padding_right + border_right, padding_top + border_top,
            padding_bottom + border_bottom};
}

// What a percentage padding adds across the INLINE axis, against a basis.
//
// An intrinsic measurement resolves percentage padding to zero -- correctly, it
// has no containing block -- so any shrink-to-fit computation built on one has
// to add it back before the result is used as a width. `max-content` plus this
// is the width the box actually wants.
inline float percent_padding_inline(const Css::ComputedStyle* style, float basis) {
    if (!style || !style->has_percent_padding) {
        return 0.0f;
    }
    return (style->padding_percent.left + style->padding_percent.right) * 0.01f * basis;
}

// Insets for a style whose box has not been laid out yet, against a basis the
// caller supplies. Flex sizes its items and a replaced element sizes itself
// before either has a rect to read a used value from, and both still have to
// count a percentage padding.
inline Insets compute_insets(const Css::ComputedStyle* style, float percent_basis) {
    Insets insets = compute_insets(style);
    if (style && style->has_percent_padding) {
        const auto used = style->used_padding(percent_basis);
        insets.left += used.left - style->padding.left;
        insets.right += used.right - style->padding.right;
        insets.top += used.top - style->padding.top;
        insets.bottom += used.bottom - style->padding.bottom;
    }
    return insets;
}

// A box's own insets, with its percentage padding already resolved against the
// containing block it was laid out in.
//
// Prefer this over the style overload wherever the RenderObject is in hand. The
// style overload cannot see a percentage -- it has no containing block to
// resolve one against -- so it answers as if `padding-top: 56.25%` were zero,
// which is right for an intrinsic probe and wrong for anything reading a box
// that has already been laid out.
inline Insets compute_insets(const RenderObject& box) {
    const auto* style = box.get_computed_style();
    // Without a percentage there is no used value to speak of -- the computed
    // padding IS the used padding -- so read the style and keep one source of
    // truth. This is not an optimisation: `m_used_padding` is only refreshed by
    // `RenderObject::layout()`, and a box re-measured through a direct
    // `layout_impl` call (a table sizing its own columns) never passes through
    // it. Trusting the cached copy there dropped every table cell's 1px UA
    // padding and shrank four fixtures by exactly 2px.
    if (!style || !style->has_percent_padding) {
        return compute_insets(style);
    }
    const auto& padding = box.used_padding();
    const float border_left = style ? style->border_width.left : 0.0f;
    const float border_right = style ? style->border_width.right : 0.0f;
    const float border_top = style ? style->border_width.top : 0.0f;
    const float border_bottom = style ? style->border_width.bottom : 0.0f;
    return {padding.left + border_left, padding.right + border_right, padding.top + border_top,
            padding.bottom + border_bottom};
}

inline float content_width(float total_width, const Insets& insets, float extra = 0.0f) {
    float width = total_width - insets.left - insets.right - extra;
    if (width < 0.0f) {
        width = 0.0f;
    }
    return width;
}

inline float compute_available_width(const Rect& bounds, const Insets& insets) {
    float available = bounds.width - insets.left - insets.right;
    if (available < 0.0f) {
        available = 0.0f;
    }
    return available;
}

inline float resolve_axis_length(const Css::ComputedStyle::LengthValue& length, float reference) {
    return length.resolve(reference);
}

// A percentage needs a definite containing block. During an intrinsic pass there
// isn't one — the "reference" is a measurement probe — so a percentage does not
// constrain the box and it falls back to auto. This is the same rule the
// replaced-element path applies by passing no basis at all. A box resolving its
// OWN width asks `definite_percent_basis` instead; this is for a parent sizing
// a child against its own content width (a flex item's basis).
//
// Story 10.4.1 missed this, and the gap reached the user as a 22129px-wide <td>
// on Hacker News: the percentage resolved against the 100000px probe.
inline bool length_constrains(const Css::ComputedStyle::LengthValue& length, SizeConstraint constraint) {
    return !(length.has_percent && is_intrinsic_measurement(constraint));
}

// CSS 2.1 §10.4 applied to a TENTATIVE width, in the box's own box-sizing units:
// `max-width` clamps it, then `min-width` clamps that result. The ORDER is the
// rule rather than an implementation detail -- `min-width: 200px; max-width:
// 100px` is 200px, which is only true if the minimum is applied last.
//
// A percentage constrains only against a definite `percent_basis`. Absent means
// there is no containing block to be a percentage of -- an intrinsic pass, or a
// contribution measured outside one -- and an indefinite maximum is `none`
// while an indefinite minimum is zero, so neither applies (`length_constrains`).
//
// Returns nothing when neither declaration applied, so a caller can tell "the
// author constrained this" from "this is the tentative width unchanged".
inline std::optional<float> clamp_to_min_max_width(const Css::ComputedStyle* style, float tentative,
                                                   std::optional<float> percent_basis, bool apply_max = true) {
    if (!style) {
        return std::nullopt;
    }
    const auto applies = [&](const std::optional<Css::ComputedStyle::LengthValue>& length) {
        return length.has_value() && (!length->has_percent || percent_basis.has_value());
    };
    bool constrained = false;
    if (apply_max && applies(style->max_width)) {
        tentative = std::min(tentative, resolve_axis_length(*style->max_width, percent_basis.value_or(0.0f)));
        constrained = true;
    }
    if (applies(style->min_width)) {
        tentative = std::max(tentative, resolve_axis_length(*style->min_width, percent_basis.value_or(0.0f)));
        constrained = true;
    }
    return constrained ? std::optional<float>(tentative) : std::nullopt;
}

// The same clamp for a caller holding a BORDER-BOX width -- a shrink-to-fit
// result, or an intrinsic contribution -- rather than the box-sizing width the
// declarations are written in. Converts in, clamps, converts back.
inline float clamp_border_box_width_to_min_max(const Css::ComputedStyle* style, const Insets& insets,
                                               float border_box_width, std::optional<float> percent_basis) {
    const bool border_box = style && style->box_sizing == Css::ComputedStyle::BoxSizing::BorderBox;
    const float horizontal = insets.left + insets.right;
    const float tentative = border_box ? border_box_width : std::max(0.0f, border_box_width - horizontal);
    const auto clamped = clamp_to_min_max_width(style, tentative, percent_basis);
    if (!clamped.has_value()) {
        return border_box_width;
    }
    return border_box ? *clamped : *clamped + horizontal;
}

inline float compute_available_width(const Css::ComputedStyle* style, const Rect& bounds, const Insets& insets,
                                     SizeConstraint constraint = SizeConstraint::Definite) {
    float available = compute_available_width(bounds, insets);
    if (style && style->width.has_value() && length_constrains(*style->width, constraint)) {
        float resolved = resolve_axis_length(*style->width, bounds.width);
        available = resolved - insets.left - insets.right;
        if (available < 0.0f) {
            available = 0.0f;
        }
    }
    return available;
}

// A `width` / `height` in the box's own box-sizing, converted to a BORDER-BOX
// size. Under `border-box` the declared size includes padding and border, and
// the CONTENT size it leaves is floored at zero (CSS Box Sizing 3 §3.1), so the
// border box is never smaller than its padding plus border. Returning the
// declared size unfloored made `height: 0; padding-top: 56.25%; box-sizing:
// border-box` a box of height ZERO; that is every aspect-ratio thumbnail frame
// on seznam.cz, because the page sets `*, :before, :after { box-sizing:
// border-box }` and the frame is a `::before` declaring `height: 0`.
inline float resolve_border_box_width(const Css::ComputedStyle* style, float width, const Insets& insets) {
    if (style && style->box_sizing == Css::ComputedStyle::BoxSizing::BorderBox) {
        return std::max(width, insets.left + insets.right);
    }
    return width + insets.left + insets.right;
}

inline float resolve_border_box_height(const Css::ComputedStyle* style, float height, const Insets& insets) {
    if (style && style->box_sizing == Css::ComputedStyle::BoxSizing::BorderBox) {
        return std::max(height, insets.top + insets.bottom);
    }
    return height + insets.top + insets.bottom;
}

// A vertical length resolved against the containing block's height, or nothing.
//
// The height axis has no equivalent of `bounds.width`: a containing block's
// height is only known when something stated it, so `basis` is absent far more
// often than it is present, and an absent basis means the percentage does not
// resolve AT ALL. It is not zero -- CSS 2.1 10.5 says the declaration computes
// to `auto`, i.e. the box keeps its content height. Returning 0 instead
// collapses every `height: 100%` on a page whose ancestors never stated one.
inline std::optional<float> resolve_percent_axis(const Css::ComputedStyle::LengthValue& length,
                                                 std::optional<float> basis) {
    if (length.has_percent && !basis.has_value()) {
        return std::nullopt;
    }
    return length.resolve(basis.value_or(0.0f));
}

// A border-box height held inside the box's own `min-height` and `max-height`.
//
// For a height somebody else decided -- a flex line stretching an item, a
// container closing over its content -- where the box's own layout is not the
// one applying its limits. Minimum last, so it wins a conflict (CSS 2.1 10.7).
// A percentage limit with no basis does not resolve and is skipped.
inline float clamp_border_box_height_to_min_max(const Css::ComputedStyle* style, const Insets& insets, float height,
                                                std::optional<float> percent_basis) {
    if (!style) {
        return height;
    }
    const auto border_box = [&](const std::optional<Css::ComputedStyle::LengthValue>& limit) -> std::optional<float> {
        if (!limit.has_value()) {
            return std::nullopt;
        }
        const auto resolved = resolve_percent_axis(*limit, percent_basis);
        return resolved.has_value() ? std::optional<float>(resolve_border_box_height(style, *resolved, insets))
                                    : std::nullopt;
    };
    if (const auto ceiling = border_box(style->max_height)) {
        height = std::min(height, *ceiling);
    }
    if (const auto floor = border_box(style->min_height)) {
        height = std::max(height, *floor);
    }
    return height;
}

// What a box offers its own children as a containing-block height: its content
// height, when that height is DEFINITE (story 10.4.2).
//
// Definite means "stated, and resolvable" -- an authored length, or a
// percentage whose own basis was definite. A height that came from CONTENT is
// not definite, and offering it anyway is the failure this engine has already
// met from the offset direction: resolving a percentage against a laid-out
// height put Wikipedia's `.mw-page-container` at y = -11994, because the taller
// the content grew the further the answer moved (T-LAYOUT-WIKIPEDIA-CONTAINER-1).
//
// `min-height`/`max-height` clamp the answer only when there is an answer to
// clamp: they constrain a used height, they do not make an auto one definite.
inline std::optional<float> definite_content_height(const Css::ComputedStyle* style, std::optional<float> basis,
                                                    const Insets& insets) {
    if (!style || !style->height.has_value()) {
        return std::nullopt;
    }
    const auto to_content = [&](float value) {
        return std::max(0.0f, resolve_border_box_height(style, value, insets) - insets.top - insets.bottom);
    };
    const auto resolved = resolve_percent_axis(*style->height, basis);
    if (!resolved.has_value()) {
        return std::nullopt;
    }
    float content = to_content(*resolved);
    if (style->min_height.has_value()) {
        if (const auto floor = resolve_percent_axis(*style->min_height, basis)) {
            content = std::max(content, to_content(*floor));
        }
    }
    if (style->max_height.has_value()) {
        if (const auto ceiling = resolve_percent_axis(*style->max_height, basis)) {
            content = std::min(content, to_content(*ceiling));
        }
    }
    return content;
}

// What a box offers its children as a containing-block height, taking an imposed
// height into account.
//
// An imposed height was decided by the box's PARENT formatting context -- a
// table cell stretched to its row, a box stretched between opposing insets --
// and is therefore definite whatever the box's own style says. Every formatting
// context asks this one question, so it is asked in one place.
inline std::optional<float> offered_content_height(const RenderObject& box, const LayoutInput& input,
                                                   const Insets& insets) {
    if (input.imposed_height.has_value()) {
        return std::max(0.0f, *input.imposed_height - insets.top - insets.bottom);
    }
    // The stand-in for the initial containing block states no height of its own
    // and establishes no containing block: it hands `<html>` the viewport it was
    // given, instead of answering "indefinite" and stopping the chain at its
    // very first step.
    //
    // That step is the whole `html, body, #app { height: 100% }` ladder. Every
    // rung is a percentage, so if the first does not resolve none of them do,
    // and `<html>`'s containing block IS the viewport (CSS 2.1 10.1). Swallowed
    // here, the ladder came out ZERO -- a blank page rather than a mis-sized
    // one, and invisible to any fixture that starts beneath a pixel height.
    if (box.is_initial_containing_block()) {
        return input.percent_height_basis;
    }
    return definite_content_height(box.get_computed_style(), input.percent_height_basis, insets);
}

// Which intrinsic size is being asked for. Both share one traversal because they
// differ only in what they ask of each child, and in whether a child's laid-out
// x means anything — not in how a box is decomposed.
//
// In BOTH cases the box must already have been laid out at the matching probe
// width, because these read the result of that layout rather than re-running it:
//
// MaxContent — the width the content takes if nothing wraps. Lay out at an
//   oversized probe first (RenderTableCell::measure_intrinsic_width, FlexBox's
//   row-direction basis probe, InlineBlockBox::measure_inline) so inline runs
//   sit at their natural unwrapped positions.
// MinContent — the narrowest the content can be, i.e. its longest unbreakable
//   unit. Lay out at the smallest POSITIVE width first, so every run has
//   wrapped as hard as it can. Not zero: a wrap width of 0 means "never wrap"
//   (see RenderTableCell::measure_min_intrinsic_width).
enum class IntrinsicSize { MinContent, MaxContent };

inline float intrinsic_width(RenderObject& box, IntrinsicSize which);

// How to size one child, for a caller that already knows.
//
// `intrinsic_width` answers by walking the child's whole subtree, which is the
// right thing when the answer is not known and quadratic when it is: a caller
// measuring every node in a subtree pays that walk once per node, so an N-deep
// chain of auto-sized blocks costs N + (N-1) + ... visits to produce N answers.
// A memoising caller passes its table in here instead and the same traversal
// becomes linear (T-LAYOUT-MIN-CONTENT-SUBTREE-COST-1).
//
// A plain function pointer rather than a std::function: the one caller keeps its
// table in file scope, and this sits in the middle of every intrinsic
// measurement in the engine.
using ChildIntrinsicWidthFn = float (*)(RenderObject&, IntrinsicSize);

// The furthest right edge reached by `box`'s children, in `box`'s coordinates.
// Shared by max_content_width, BlockBox's shrink-to-fit and the table cell
// measurement, which each had their own copy of this loop and so each had their
// own copy of the balloon bug (T-LAYOUT-AUTO-WIDTH-BALLOON-1).
inline float intrinsic_content_right(RenderObject& box, const Insets& insets,
                                     IntrinsicSize which = IntrinsicSize::MaxContent,
                                     ChildIntrinsicWidthFn child_width_fn = nullptr) {
    const auto* box_style = box.get_computed_style();
    const auto display = box_style ? box_style->display : Css::ComputedStyle::Display::Block;
    const bool flex =
        display == Css::ComputedStyle::Display::Flex || display == Css::ComputedStyle::Display::InlineFlex;
    // Whether THIS box advances its children along a line. That is the property
    // that makes a child's x a running sum, and it belongs to the container, not
    // to the child — which is the distinction the guard below originally missed
    // (T-LAYOUT-FLEX-JUSTIFY-BALLOON-1). A flex container places items by
    // `justify-content` against the measurement width, so under a 100000px probe
    // a centred item sits at x ≈ 50000 exactly as a `margin: 0 auto` block does.
    //
    // GRID is deliberately NOT excluded here, though the same argument applies
    // to a track placement. Excluding it measured a fixed `100px 200px` grid as
    // 200px — the widest child instead of the sum of the tracks — because the
    // fallback below is a block's rule and a grid's intrinsic width is neither a
    // max nor a sum of children. That trade was measured, not reasoned: fixed
    // tracks go 300 -> 200 (wrong), and `1fr 1fr` merely goes 100000 -> 50000
    // (still a balloon). Half of a balloon is not a fix, and it is not worth a
    // correct case. Grid needs its own intrinsic sizing, filed as
    // T-LAYOUT-GRID-INTRINSIC-WIDTH-1 with both numbers.
    const bool advances_children_along_a_line = !flex;
    const bool row_flex = flex && (box_style->flex_direction == Css::ComputedStyle::FlexDirection::Row ||
                                   box_style->flex_direction == Css::ComputedStyle::FlexDirection::RowReverse);

    // FLOATS that sit side by side add up, in a max-content measurement of a
    // block container (CSS 2.1 §10.3.5 with CSS Sizing 3 §5.1: a float's
    // max-content contribution adds along the line its siblings share; its
    // min-content is the widest single one, which the plain max below already
    // gives). A float's laid-out x is NOT read for it: a right float sits
    // against the probe's far edge, ~100000px out, and a float that sizes
    // itself by filling (a floated grid) stretched to the probe. Its WIDTH is
    // summed instead, per side, in the order `BlockBox` places them:
    //
    // - consecutive floats accumulate, left and right separately;
    // - an in-flow block child, and a float with `clear`, start a new row, so
    //   the row so far is settled (its total compared with the widest) and the
    //   sums restart -- `clear` settles both sides, which overstates nothing:
    //   it only makes a row end earlier;
    // - inline content beside the floats already starts after the LEFT ones
    //   (its x is a running sum from the band's left edge), so only the right
    //   floats are added to it.
    //
    // Before this, the floats of a `li { float: left }` menu inside a float, an
    // inline-block or a table cell were measured as the widest one, and the box
    // they were measured for came out a column wide: the menu stacked
    // (T-LAYOUT-FLOAT-INTRINSIC-SUM-1, S084). Approximations, both on the
    // narrow side of Blink's: a block child that is a formatting-context root
    // and sits BESIDE the floats is not added to them, and inline content
    // before a float in the same block is not either, because this engine's
    // layout ends the line there and puts the float below
    // (`FlowLayout::layout_float_child` flushes the line).
    const bool sums_floats =
        which == IntrinsicSize::MaxContent && !flex && display != Css::ComputedStyle::Display::Grid;
    float left_floats = 0.0f;
    float right_floats = 0.0f;

    float content_right = insets.left;
    const auto settle_floats = [&] {
        content_right = std::max(content_right, insets.left + left_floats + right_floats);
        left_floats = 0.0f;
        right_floats = 0.0f;
    };
    // The main-axis sum, for a row flex container. Items sit side by side and
    // never stack, so its max-content main size is the sum of their outer sizes
    // — where a block's is the widest child. Taking the max here would fix the
    // balloon by making the box too NARROW instead, which is the same defect
    // wearing the opposite sign.
    float row_sum = insets.left;
    // `column-gap` is the main-axis gutter of a row, and `FlexBox` reads the
    // same field for the same axis.
    const float main_gap = box_style ? box_style->column_gap : 0.0f;
    size_t item_count = 0;
    for (const auto& child : box.get_children()) {
        const auto* child_style = child->get_computed_style();
        // A flex container's items are exactly the children `FlexBox` collects,
        // and it collects none that are out of flow. Measuring one would
        // describe a layout that never happened.
        //
        // Only the SUM was ever wrong: an out-of-flow child has not been laid
        // out when this runs, so its rect is empty and it contributes nothing to
        // a max. The contribution override below reads the declared width
        // instead of the rect, which resurrected it — an `position: absolute;
        // width: 500px` badge added a full 500px to a shrink-to-fit flex row it
        // was never part of. Skipped for the whole loop rather than inside the
        // sum, because a box that is not an item is not an item for either
        // question, and relying on an empty rect is relying on an accident.
        if (flex && Positioning::is_out_of_flow(child_style)) {
            continue;
        }
        const float margin_right = (child_style && !child_style->margin_right_auto) ? child_style->margin.right : 0.0f;
        const float child_width = child_width_fn ? child_width_fn(*child, which) : intrinsic_width(*child, which);
        const float margin_left = (child_style && !child_style->margin_left_auto) ? child_style->margin.left : 0.0f;

        if (sums_floats) {
            const auto side = Positioning::resolve_float_type(*child, /*ignore_absolute=*/true);
            if (side != Css::ComputedStyle::Float::None) {
                if (child_style && child_style->clear != Css::ComputedStyle::Clear::None) {
                    settle_floats();
                }
                (side == Css::ComputedStyle::Float::Left ? left_floats : right_floats) +=
                    margin_left + child_width + margin_right;
                continue;
            }
            if (!static_cast<bool>(child->Inline()) && !Positioning::is_out_of_flow(child_style)) {
                settle_floats();
            }
        }

        // A child's laid-out x is trusted ONLY where it encodes a running sum:
        // inline siblings advancing along an unwrapped line during a max-content
        // pass. A block child's x is a placement made against the measurement
        // width (`margin: 0 auto` centres it), and under a min-content pass
        // every child has wrapped onto its own line, so the answer is the widest
        // child rather than any sum.
        const bool position_is_meaningful =
            which == IntrinsicSize::MaxContent && static_cast<bool>(child->Inline()) && advances_children_along_a_line;
        const float child_left = position_is_meaningful ? child->get_rect().x : insets.left + margin_left;
        // Right floats share the line with inline content; a block child
        // settled them above, so this adds nothing for one.
        const float beside = position_is_meaningful ? right_floats : 0.0f;

        content_right = std::max(content_right, child_left + child_width + margin_right + beside);

        // An item's CONTRIBUTION, which is not its laid-out width. `flex-grow`
        // and `flex-shrink` resize an item against the space available, and in
        // a measurement that space is the 100000px probe — so a
        // `width: 30px; flex-grow: 1` item ends the probe pass ~100000px wide
        // and `intrinsic_width` hands that rect straight back, because an
        // explicit width normally means "the box was laid out to it". Here it
        // was laid out to something else entirely, and summing that reported an
        // inline-flex container at exactly 100000px.
        //
        // The specified width IS the contribution: growing needs free space,
        // and an intrinsic measurement has none by definition. This also fixes
        // the mirror case, where a shrunk item under-reported
        // (T-LAYOUT-FLEX-GROW-PROBE-SUM-1).
        float contribution = child_width;
        if (row_flex && child_style && child_style->width.has_value() && !child_style->width->has_percent) {
            const Insets child_insets = compute_insets(child_style);
            contribution = resolve_border_box_width(child_style, child_style->width->px, child_insets);
        }
        row_sum += margin_left + contribution + margin_right;
        ++item_count;
    }
    settle_floats();
    // Gutters are part of the main size, so a measurement that leaves them out
    // describes a narrower row than the one that will be drawn — and the box
    // gets shrink-wrapped to a width its own contents overflow. This is why
    // T-LAYOUT-FLEX-GAP-1 could not land separately from the sum: for as long as
    // `FlexBox` ignored `gap`, adding it here would have been the measurement
    // lying in the other direction.
    row_sum += item_count > 1 ? main_gap * static_cast<float>(item_count - 1) : 0.0f;
    // Min-content is a sum too, but only when the row CANNOT wrap.
    //
    // Items on a nowrap line sit side by side and never stack, so the narrowest
    // the row can be is the sum of the narrowest its items can be — the same
    // argument that makes max-content a sum, applied to a different question of
    // each item. Let it wrap and the argument fails outright: items may fold
    // onto later lines, and the narrowest the row can be is then the widest
    // single item (T-LAYOUT-FLEX-MIN-CONTENT-SUM-1).
    const bool nowrap = !box_style || box_style->flex_wrap == Css::ComputedStyle::FlexWrap::NoWrap;
    if (row_flex && (which == IntrinsicSize::MaxContent || nowrap)) {
        return row_sum;
    }
    return content_right;
}

// Reading a child's rendered rect width is wrong for a BLOCK-level child: it
// stretched to fill the measurement box, which balloons the measured width
// (T-LAYOUT-TABLE-INTRINSIC-BLOCK-1, T-LAYOUT-SHRINK-TO-FIT-1). Inline-level
// boxes (inline, inline-block, replaced, text) are already sized to their own
// content, so their width is trusted; only block-level boxes are derived from
// their children, and an empty block collapses to its own insets.
// The MIN-content contribution of a COMPRESSIBLE replaced element, or nothing
// when `box` is not one: a replaced box whose `width` or `max-width` is a
// percentage. CSS Sizing 3 §5.2.2: for this contribution the percentage
// resolves against ZERO, so the content box contributes nothing and the box
// only its padding and border (and a fixed `min-width`, which still applies).
//
// This is the responsive image: `img { max-width: 100% }` in a box that is
// itself sized from its content. Measured at its natural width instead, a 300px
// picture made the float around it 300 in a 200px column and overflowed it,
// where Chrome fits the float to the column and the picture to the float
// (S084). Its MAX-content contribution is still the natural width, so where
// there is room the picture is shown at its own size.
//
// Asked first by every min-content reader of a child, the memoised one in
// `IntrinsicProbe.cpp` included, because both answer for the same children.
inline std::optional<float> compressible_min_content(RenderObject& box) {
    const auto* style = box.get_computed_style();
    if (!style || !box.is_replaced()) {
        return std::nullopt;
    }
    const auto is_percent = [](const std::optional<Css::ComputedStyle::LengthValue>& length) {
        return length.has_value() && length->has_percent;
    };
    if (!is_percent(style->width) && !is_percent(style->max_width)) {
        return std::nullopt;
    }
    const Insets insets = compute_insets(style);
    return clamp_border_box_width_to_min_max(style, insets, insets.left + insets.right, std::nullopt);
}

inline float intrinsic_width(RenderObject& box, IntrinsicSize which) {
    if (which == IntrinsicSize::MinContent) {
        if (const auto compressible = compressible_min_content(box)) {
            return *compressible;
        }
    }
    const auto* style = box.get_computed_style();
    // An explicit, non-percentage width is authoritative; the box was laid out to it.
    if (style && style->width.has_value() && !style->width->has_percent) {
        return box.get_rect().width;
    }
    // Inline-level content does not stretch at the measurement width — trust it.
    if (static_cast<bool>(box.Inline())) {
        return box.get_rect().width;
    }
    // Nor does a replaced element, at any display: it sized itself, and it has
    // no content boxes to be derived from (`RenderObject::is_replaced`).
    if (box.is_replaced()) {
        return box.get_rect().width;
    }
    // Block-level: it stretched to fill, so size it from its content instead --
    // and that content size is only the TENTATIVE width. The box's own
    // `min-width`/`max-width` clamp its contribution exactly as they clamp its
    // used width (CSS Sizing 3 §5.1), or a `min-width: 300px` child reading "hi"
    // tells its shrink-to-fit parent it needs 16px and is then laid out at 300.
    // No percentage basis: a contribution is measured without a containing
    // block, so a percentage min/max does not apply (§5.2.1).
    //
    // A box that was PROBED in this pass answers from the probe's record, not
    // from its rects. Deriving from rects is only right while they are a
    // max-content layout, and a probed box is exactly the one whose rects may
    // not be: a later provisional pass skips laying it out again on the
    // strength of that probe, whatever has touched its subtree in between --
    // an ancestor's min-content measurement, for one. novinky.cz's byline was
    // measured as its longest NAME that way (138px for a 266px row), one level
    // above the item whose own probe had the right number.
    if (which == IntrinsicSize::MaxContent) {
        if (const auto recorded = recorded_max_content_width(box)) {
            return *recorded;
        }
    }
    Insets insets = compute_insets(style);
    return clamp_border_box_width_to_min_max(style, insets, intrinsic_content_right(box, insets, which) + insets.right,
                                             std::nullopt);
}

inline float max_content_width(RenderObject& box) {
    return intrinsic_width(box, IntrinsicSize::MaxContent);
}
inline float min_content_width(RenderObject& box) {
    return intrinsic_width(box, IntrinsicSize::MinContent);
}

// The basis a percentage WIDTH (or min-/max-width, padding, margin) of the box
// being laid out resolves against in this pass, or nothing when it has none.
//
// Two ways to have none: an intrinsic measurement, where there is no containing
// block by definition (story 10.4.1), and a definite pass whose caller could
// not state one -- an atomic inline tidied up inside an ancestor's measurement.
// Both mean the same thing to a percentage: it does not apply.
inline std::optional<float> definite_percent_basis(const LayoutInput& input) {
    return is_intrinsic_measurement(input.constraint) ? std::nullopt : input.percent_basis;
}

// A box resolving its own width: CSS 2.1 §10.3.3 and §10.4.
//
// `input.bounds.width` is the SPACE this box is laid out into, which is what an
// auto width fills. `input.percent_basis` is the CONTAINING BLOCK's content
// width, which is what a percentage is a percentage of. They differ whenever
// the caller has taken something out of the space -- this box's own margins,
// a float band, a flex item's flexed size -- and resolving against the first
// is T-LAYOUT-PERCENT-WIDTH-BASIS-1: `width: 50%; margin-left: 200px` in a
// 1000px block came out 400 wide, and a `width: 50%` flex item laid its
// content out at a quarter of the row.
inline BoxMetrics compute_box_metrics_with_insets(const Css::ComputedStyle* style, const Insets& insets,
                                                  const LayoutInput& input, Rect& rect, BoxWidthPolicy width_policy,
                                                  float extra_width) {
    const Rect& bounds = input.bounds;
    rect.x = bounds.x;
    rect.y = bounds.y;

    // The caller decided this box's width; nothing of the box's own applies.
    if (input.imposed_width.has_value()) {
        rect.width = *input.imposed_width;
        return {insets, content_width(rect.width, insets, extra_width)};
    }

    // `bounds.width` is the available border box. Width constraints apply to
    // the sizing box selected by box-sizing, so normalize the auto tentative
    // width before comparing it with min/max. Otherwise a content-box child
    // with any min/max declaration adds its padding and borders to the already
    // border-box-sized available width a second time.
    const bool border_box = style && style->box_sizing == Css::ComputedStyle::BoxSizing::BorderBox;
    float target_width = border_box ? bounds.width : content_width(bounds.width, insets);
    bool constrained = false;
    const std::optional<float> percent_basis = definite_percent_basis(input);

    // CSS 2.1 §10.3.3: an explicit `width` IS the used width. It is NOT capped
    // by the space available — a wider child simply overflows its parent, which
    // is one of the ordinary ways a page produces a horizontal scrollbar. This
    // used to be `std::min(target_width, resolved)`, which silently overrode the
    // author: a `width: 500px` child of a 100px parent laid out at 100px
    // (T-LAYOUT-EXPLICIT-WIDTH-CLAMP-1).
    //
    // A percentage applies only against a definite basis; without one it is
    // `auto` and the box fills the space, which is how an intrinsic pass avoids
    // resolving against the ~100000px probe.
    if (style && width_policy != BoxWidthPolicy::Ignore && style->width.has_value() &&
        (!style->width->has_percent || percent_basis.has_value())) {
        target_width = resolve_axis_length(*style->width, percent_basis.value_or(0.0f));
        constrained = true;
    }

    // §10.4: max-width, then min-width, in that order (see the helper), against
    // the same basis.
    //
    // Except `max-width` on an AUTO width in a MAX-CONTENT pass. That pass asks
    // how wide the content is when nothing wraps, and §10.4 clamps the answer,
    // not the content it is measured from: laid out at its own max-width, the
    // content wrapped first and the box reported its wrapped lines, so a
    // `max-width: 80px` float around two 50px words was fitted to 50 (Chrome
    // 80), and an inline-block or `display: table` box with `padding: 0 20px;
    // max-width: 100px` to 90 (Chrome 100) (S084). Every reader of a
    // max-content measurement clamps the contribution afterwards
    // (`intrinsic_width`, `apply_atomic_inline_sizing`), and an atomic inline
    // whose max-width bit is laid out again at the clamped width
    // (`measure_atomic_inline`). A STATED width is the used width and is
    // clamped as always: the box is that wide in every pass.
    const bool measuring_auto_width = input.constraint == SizeConstraint::MaxContent && !constrained;
    if (width_policy != BoxWidthPolicy::Ignore) {
        if (const auto clamped =
                clamp_to_min_max_width(style, target_width, percent_basis,
                                       width_policy == BoxWidthPolicy::WidthAndMax && !measuring_auto_width)) {
            target_width = *clamped;
            constrained = true;
        }
    }

    rect.width = constrained ? resolve_border_box_width(style, target_width, insets) : bounds.width;

    float width = content_width(rect.width, insets, extra_width);
    return {insets, width};
}

// A box measuring ITSELF, with its percentage padding already resolved: a
// `padding-top: 56.25%` container has no height at all if measured from its
// style alone, because a style on its own cannot say what the percentage is a
// percentage OF. (A style-only overload existed beside this one; it had no
// callers left and was removed with T-LAYOUT-PERCENT-WIDTH-BASIS-1.)
inline BoxMetrics compute_box_metrics(const RenderObject& box, const LayoutInput& input, Rect& rect,
                                      BoxWidthPolicy width_policy = BoxWidthPolicy::WidthOnly,
                                      float extra_width = 0.0f) {
    return compute_box_metrics_with_insets(box.get_computed_style(), compute_insets(box), input, rect, width_policy,
                                           extra_width);
}

}  // namespace Hummingbird::Layout::Metrics
