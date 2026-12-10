#include "layout/geometry/PositioningUtils.h"

#include <algorithm>
#include <optional>

#include "layout/RenderObject.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"

namespace Hummingbird::Layout::Positioning {

namespace {
struct ContainingBlock {
    Rect rect;
    bool valid = false;
};

float resolve_inset(const Css::ComputedStyle::LengthValue& value, float reference) {
    return value.resolve(reference);
}

// `margins` are USED values: an out-of-flow box's percentage margin resolves
// against its containing block's WIDTH, on the vertical sides too, so both
// resolvers are handed the answer rather than reading `style->margin` -- which
// is only the px half and made `position: absolute; margin-left: 25%` a no-op.
std::optional<float> resolve_horizontal_offset(const Css::ComputedStyle* style, const Css::EdgeSizes& margins,
                                               float container_width, float box_width) {
    if (!style) {
        return 0.0f;
    }
    // Opposing insets + auto side margins center the box (the auto margins
    // absorb the leftover space equally): `left:0; right:0; margin:auto`.
    if (style->left.has_value() && style->right.has_value() && style->margin_left_auto && style->margin_right_auto) {
        float left = resolve_inset(*style->left, container_width);
        float right = resolve_inset(*style->right, container_width);
        float free = container_width - left - right - box_width;
        return left + std::max(0.0f, free) / 2.0f;
    }
    // Explicit margins shift the box away from the anchoring inset; DDG's
    // search button uses `right:2px; margin-right:-3px` to sit flush against
    // the form border. Auto margins on a single-inset axis resolve to 0.
    if (style->left.has_value()) {
        float margin_left = style->margin_left_auto ? 0.0f : margins.left;
        return resolve_inset(*style->left, container_width) + margin_left;
    }
    if (style->right.has_value()) {
        float margin_right = style->margin_right_auto ? 0.0f : margins.right;
        return container_width - resolve_inset(*style->right, container_width) - margin_right - box_width;
    }
    return std::nullopt;
}

std::optional<float> resolve_vertical_offset(const Css::ComputedStyle* style, const Css::EdgeSizes& margins,
                                             float container_height, float box_height) {
    if (!style) {
        return 0.0f;
    }
    // `top:0; bottom:0; margin:auto` centers vertically (DDG search button).
    if (style->top.has_value() && style->bottom.has_value() && style->margin_top_auto && style->margin_bottom_auto) {
        float top = resolve_inset(*style->top, container_height);
        float bottom = resolve_inset(*style->bottom, container_height);
        float free = container_height - top - bottom - box_height;
        return top + std::max(0.0f, free) / 2.0f;
    }
    if (style->top.has_value()) {
        float margin_top = style->margin_top_auto ? 0.0f : margins.top;
        return resolve_inset(*style->top, container_height) + margin_top;
    }
    if (style->bottom.has_value()) {
        float margin_bottom = style->margin_bottom_auto ? 0.0f : margins.bottom;
        return container_height - resolve_inset(*style->bottom, container_height) - margin_bottom - box_height;
    }
    return std::nullopt;
}

float sole_item_alignment(Css::ComputedStyle::JustifyContent justify) {
    using Justify = Css::ComputedStyle::JustifyContent;
    switch (justify) {
        case Justify::FlexEnd:
            return 1.0f;
        case Justify::Center:
        case Justify::SpaceAround:
        case Justify::SpaceEvenly:
            return 0.5f;
        default:
            return 0.0f;
    }
}

Point resolve_static_position(const RenderObject& node, const Css::EdgeSizes& margins) {
    const auto* style = node.get_computed_style();
    Point anchor = node.static_position();
    const auto* parent = node.get_parent();
    const auto* parent_style = parent ? parent->get_computed_style() : nullptr;
    using Style = Css::ComputedStyle;
    const bool flex = parent_style && (parent_style->display == Style::Display::Flex ||
                                       parent_style->display == Style::Display::InlineFlex);
    if (parent_style && (flex || parent_style->display == Style::Display::Grid)) {
        // The parent is already laid out, so this reads its resolved padding
        // rather than the px half: an abspos child of a percentage-padded flex
        // or grid container anchored at the border edge instead.
        const auto insets = Metrics::compute_insets(*parent);
        anchor = {insets.left, insets.top};
        if (flex) {
            // Flex abspos children align as the sole fixed-size item, after
            // the container and child have their used sizes (Flexbox §4.1).
            const auto direction = parent_style->flex_direction;
            const bool row = direction == Style::FlexDirection::Row || direction == Style::FlexDirection::RowReverse;
            const bool reverse =
                direction == Style::FlexDirection::RowReverse || direction == Style::FlexDirection::ColumnReverse;
            float main = sole_item_alignment(parent_style->justify_content);
            if (reverse) main = 1.0f - main;
            float cross = parent_style->align_items == Style::AlignItems::Center    ? 0.5f
                          : parent_style->align_items == Style::AlignItems::FlexEnd ? 1.0f
                                                                                    : 0.0f;
            if (parent_style->flex_wrap == Style::FlexWrap::WrapReverse) cross = 1.0f - cross;
            const auto& size = node.get_rect();
            const float free_x =
                parent->get_rect().width - insets.left - insets.right - size.width - margins.left - margins.right;
            const float free_y =
                parent->get_rect().height - insets.top - insets.bottom - size.height - margins.top - margins.bottom;
            anchor.x += free_x * (row ? main : cross);
            anchor.y += free_y * (row ? cross : main);
        }
    }
    // Static position describes the margin edge. Auto margins are zero when
    // the corresponding insets are auto; explicit negative margins still move it.
    anchor.x += style->margin_left_auto ? 0.0f : margins.left;
    anchor.y += style->margin_top_auto ? 0.0f : margins.top;
    return anchor;
}

// Whether a box's own height is DEFINITE — authored, rather than derived from
// its content. A percentage height is definite only if the thing it resolves
// against is, which is why this takes the answer for the containing block and
// returns the answer for this box.
bool height_is_definite(const Css::ComputedStyle* style, bool containing_is_definite) {
    if (!style || !style->height.has_value()) {
        return false;
    }
    return !style->height->has_percent || containing_is_definite;
}

// What a subtree holds out of flow, as its PARENT needs to know it.
struct OutOfFlowBelow {
    // Any `absolute` or `fixed` box, the subtree's root included.
    bool any = false;
    // An `absolute` box, the root included, whose containing block is above
    // the subtree's root. A positioned box is the containing block of the
    // absolutes under it, so it reports none of theirs -- only itself, if it
    // is absolute. `fixed` is left out on purpose: paint drops every ancestor
    // clip for a fixed box by its own rule, so it needs no exemption from one.
    bool escaping = false;
};

OutOfFlowBelow apply_positioning_recursive(RenderObject& node, IGraphicsContext& context, const Rect& viewport,
                                           const Rect& parent_abs, const ContainingBlock& containing,
                                           bool containing_height_definite) {
    const auto* style = node.get_computed_style();
    Rect rect = node.get_rect();
    Rect abs{parent_abs.x + rect.x, parent_abs.y + rect.y, rect.width, rect.height};

    ContainingBlock next_containing = containing;

    if (is_out_of_flow(style)) {
        // A fixed box's containing block is the VIEWPORT, never the nearest
        // positioned ancestor — that is the whole difference between the two,
        // and it is why a fixed header ignores whatever wraps it.
        Rect base = (is_fixed(style) || !containing.valid) ? viewport : containing.rect;
        // The HEIGHT is passed too, and that is not incidental. An out-of-flow
        // box always has a DEFINITE containing block — the viewport for `fixed`,
        // the nearest positioned ancestor's padding box for `absolute` (CSS 2.1
        // §10.1) — so a percentage height on it always resolves. Nothing about
        // it is indefinite, which is exactly what a zero here used to claim.
        //
        // This was `{0, 0, base.width, 0.0f}`: the width taken from the
        // containing block and the height hard-coded to zero. `height: 100%`
        // then had nothing to resolve against and fell through to auto, and for
        // a REPLACED element auto means the intrinsic ratio decides the height
        // from the used width — which is not a small error when the used width
        // is the whole viewport. super.cz's full-screen overlay `<img
        // style="position:fixed; width:100%; height:100%">` laid out 1024x1536
        // in a 768px viewport, twice the screen, covering the article.
        // An out-of-flow box's containing block is `base` -- the viewport for
        // `fixed`, the nearest positioned ancestor's padding box for `absolute`
        // -- so that is what its percentages resolve against. Left unstated,
        // `position: absolute; padding-left: 50%` lost its padding entirely.
        const Css::EdgeSizes used_margins = style->used_margin(base.width);
        Rect layout_bounds{0.0f, 0.0f, base.width, base.height};
        // The containing block's HEIGHT, stated rather than left in the bounds
        // for someone to infer. An out-of-flow box's containing block is always
        // definite -- the viewport for `fixed`, the nearest positioned
        // ancestor's padding box for `absolute` -- so a percentage height under
        // it always resolves, and so does one on the box itself.
        //
        // A box between opposing insets is stretched to the gap AFTER this
        // layout, so this pass is the one that stretch discards -- the same
        // promise the flex line, the grid track and the table row make, for the
        // same reason. Made on what is knowable now (two insets, no authored
        // height, and something under here able to read one) and honoured
        // unconditionally below.
        const bool stretch_promised = style->top.has_value() && style->bottom.has_value() &&
                                      !style->height.has_value() && node.subtree_needs_definite_height() &&
                                      !Metrics::stretch_retry_is_deferred();
        {
            Metrics::DeferredStretchScope deferred(stretch_promised);
            node.layout(context, {layout_bounds, SizeConstraint::Definite, base.width, base.height});
        }
        rect = node.get_rect();

        // `width: auto` with only ONE inset on an axis is SHRINK-TO-FIT, not
        // "fill the containing block" (CSS 2.1 §10.3.7). Filling looks harmless
        // until an inset is measured back from the result: a `right: 16px` badge
        // that first grew to the full viewport is then placed at x = -16, hanging
        // off the opposite edge. Two insets is the other case and stretches, which
        // the block below handles.
        //
        // Asking for the max-content width is only expressible because story
        // 10.4.1 made the measurement mode a real signal; before that this needed
        // a sentinel width and a threshold to detect it.
        const bool both_horizontal_insets = style->left.has_value() && style->right.has_value();
        if (!style->width.has_value() && !both_horizontal_insets) {
            const float preferred =
                Metrics::max_content_width(node) + Metrics::percent_padding_inline(style, base.width);
            const float fitted = std::max(0.0f, std::min(preferred, base.width));
            if (fitted < rect.width) {
                node.layout(context, LayoutInput{Rect{0.0f, 0.0f, fitted, 0.0f}, SizeConstraint::Definite, base.width,
                                                 base.height});
                rect = node.get_rect();
            }
        }

        // An auto size between two opposing insets stretches to fill the gap:
        // `top:0; bottom:0; height:auto` makes the box as tall as its container
        // (the DDG search button/magnifier). Auto margins on that axis count as 0.
        //
        // Both axes are resolved BEFORE either is applied, because applying one
        // means re-entering layout, which recomputes the other from content.
        std::optional<float> stretched_height;
        if (style->top.has_value() && style->bottom.has_value() && !style->height.has_value()) {
            float top = resolve_inset(*style->top, base.height);
            float bottom = resolve_inset(*style->bottom, base.height);
            float mt = style->margin_top_auto ? 0.0f : used_margins.top;
            float mb = style->margin_bottom_auto ? 0.0f : used_margins.bottom;
            float stretched = base.height - top - bottom - mt - mb;
            // The gap is only the TENTATIVE height (CSS 2.1 §10.6.4); §10.7 then
            // clamps it, max first and min last, in the box's box-sizing units.
            // The stretch is imposed below and overrules whatever the box
            // computed for itself, so its own clamp never gets a say unless it
            // is applied here: `top:0; bottom:0; max-height:200px` filled the
            // whole containing block. The width needs none of this -- it
            // re-enters layout through `compute_box_metrics`, which clamps it.
            const Metrics::Insets node_insets = Metrics::compute_insets(node);
            const auto border_box_limit = [&](const Css::ComputedStyle::LengthValue& limit) {
                return Metrics::resolve_border_box_height(style, limit.resolve(base.height), node_insets);
            };
            if (style->max_height.has_value()) {
                stretched = std::min(stretched, border_box_limit(*style->max_height));
            }
            if (style->min_height.has_value()) {
                stretched = std::max(stretched, border_box_limit(*style->min_height));
            }
            if (stretched > 0.0f) {
                stretched_height = stretched;
            }
        }
        std::optional<float> stretched_width;
        if (style->left.has_value() && style->right.has_value() && !style->width.has_value()) {
            float left = resolve_inset(*style->left, base.width);
            float right = resolve_inset(*style->right, base.width);
            float ml = style->margin_left_auto ? 0.0f : used_margins.left;
            float mr = style->margin_right_auto ? 0.0f : used_margins.right;
            float stretched = base.width - left - right - ml - mr;
            if (style->min_width.has_value()) {
                stretched = std::max(stretched, resolve_inset(*style->min_width, base.width));
            }
            if (stretched > 0.0f) {
                stretched_width = stretched;
            }
        }

        // Stretching used to be `rect.width = stretched; node.set_rect(rect)` —
        // which resizes the BOX and leaves its contents laid out for the old
        // size. Wrapped text kept its old line breaks and a percentage child
        // resolved against a width the box no longer has
        // (T-POSITION-STRETCH-RELAYOUT-1).
        //
        // Same defect as T-LAYOUT-INLINE-BLOCK-STALE-DESCENDANTS-1, fixed the
        // same way and in the same change: a width decided after the children
        // were laid out has invalidated them, so lay them out again. The
        // shrink-to-fit branch above already did this; the stretch branch was
        // the copy that did not.
        //
        // BOTH axes now re-enter layout. This used to re-enter for the width
        // alone, on the reasoning that a height does not feed back into flow so
        // a second pass would be cost with no effect — and it left a note saying
        // this is the line to change once 10.4.2 propagates definite heights.
        // This is that change: a box stretched between opposing insets has a
        // DEFINITE height even though it never states one, the insets supplied
        // it, and `height: 50%` on a child of it now reads that height. Setting
        // it on the rect afterwards would leave every such child sized against
        // the height the box had before it was stretched.
        // The HEIGHT re-enters when the redo was promised above -- which already
        // required something under here able to notice one, so a subtree with no
        // percentage length in it still costs a single layout and
        // `top: 0; bottom: 0` stays free on the pages that use it for framing
        // alone. A width stretch re-enters either way: it always changes where
        // the content wraps.
        if (stretched_width.has_value() || stretch_promised) {
            LayoutInput stretch{Rect{0.0f, 0.0f, stretched_width.value_or(rect.width), 0.0f}, SizeConstraint::Definite,
                                base.width, base.height};
            stretch.imposed_height = stretched_height;
            node.layout(context, stretch);
            rect = node.get_rect();
            node.set_rect(rect);
        } else if (stretched_height.has_value()) {
            rect.height = *stretched_height;
            node.set_rect(rect);
        }

        const Point static_position = resolve_static_position(node, used_margins);
        const auto horizontal = resolve_horizontal_offset(style, used_margins, base.width, rect.width);
        const auto vertical = resolve_vertical_offset(style, used_margins, base.height, rect.height);
        float x = horizontal ? base.x + *horizontal : parent_abs.x + static_position.x;
        float y = vertical ? base.y + *vertical : parent_abs.y + static_position.y;
        rect.x = x - parent_abs.x;
        rect.y = y - parent_abs.y;
        node.set_rect(rect);
        abs = {x, y, rect.width, rect.height};
    } else if (style && style->position == Css::ComputedStyle::Position::Relative) {
        float dx = 0.0f;
        float dy = 0.0f;
        if (style->left.has_value()) {
            dx += style->left->resolve(parent_abs.width);
        } else if (style->right.has_value()) {
            float right = style->right->resolve(parent_abs.width);
            dx -= right;
        }
        // CSS 2.1 §9.4.3: a percentage `top`/`bottom` on a relatively
        // positioned box refers to the CONTAINING BLOCK'S HEIGHT — and when
        // that height depends on content rather than being authored, the
        // percentage cannot resolve and the offset is treated as auto, i.e. 0.
        //
        // Resolving it against the laid-out height anyway is how a box ends up
        // thousands of pixels above the document: `bottom: 50%` inside an
        // 8000px-tall auto-height parent shifted a box up by 4010px in the
        // reproduction, and on en.wikipedia.org it put `.mw-page-container` at
        // y = -11994 (T-LAYOUT-WIKIPEDIA-CONTAINER-1). Every box the logs
        // caught with a large negative y was `position: relative`, which is the
        // signature of exactly this.
        //
        // Percentage `left`/`right` are NOT gated: they resolve against the
        // containing block's WIDTH, which is definite in essentially every case
        // this engine produces.
        const auto vertical_offset = [&](const Css::ComputedStyle::LengthValue& length) -> float {
            if (length.has_percent && !containing_height_definite) {
                return 0.0f;
            }
            return length.resolve(parent_abs.height);
        };
        if (style->top.has_value()) {
            dy += vertical_offset(*style->top);
        } else if (style->bottom.has_value()) {
            dy -= vertical_offset(*style->bottom);
        }
        rect.x += dx;
        rect.y += dy;
        node.set_rect(rect);
        abs = {parent_abs.x + rect.x, parent_abs.y + rect.y, rect.width, rect.height};
    }

    if (is_positioned(style)) {
        // The containing block for absolute descendants is the padding box,
        // not the border box: insets are measured from inside the border.
        Rect padding_box = abs;
        padding_box.x += style->border_width.left;
        padding_box.y += style->border_width.top;
        padding_box.width -= style->border_width.left + style->border_width.right;
        padding_box.height -= style->border_width.top + style->border_width.bottom;
        next_containing = {padding_box, true};
    }

    // What this box offers its children as a containing-block height. An
    // out-of-flow box stretched between opposing insets has a definite height
    // even without an authored one — the insets supplied it.
    const bool stretched_by_insets = is_out_of_flow(style) && style && style->top.has_value() &&
                                     style->bottom.has_value() && !style->height.has_value();
    const bool own_height_definite = height_is_definite(style, containing_height_definite) || stretched_by_insets;

    bool has_absolute = is_out_of_flow(style);
    bool child_escapes = false;
    for (const auto& child : node.get_children()) {
        const OutOfFlowBelow below =
            apply_positioning_recursive(*child, context, viewport, abs, next_containing, own_height_definite);
        has_absolute = has_absolute || below.any;
        child_escapes = child_escapes || below.escaping;
    }
    node.set_has_absolute_descendant(has_absolute);
    // Two flags, not one: "holds something out of flow" was also being read as
    // "holds something my clip must let out", and a static `overflow: hidden`
    // box stopped clipping as soon as anything under it was absolute, however
    // deep and whatever it was positioned against. seznam.cz's collapsed TV
    // programme (a 0px-high clip around 270px of rows, each row `relative`
    // with three absolutes of its own) was painted over the next box
    // (T-SEZNAM-RIGHT-COLUMN-OVERLAP-1).
    node.set_has_escaping_absolute_descendant(child_escapes);
    // Positioning MOVED boxes after layout computed their overflow, so the value
    // layout left behind is stale for anything out of flow. Recomputing on the
    // way out costs O(1) per box — the children above are already current — and
    // it is what lets an absolutely positioned descendant extend the scroll
    // range of the container it escapes into.
    node.update_visual_overflow();
    return {has_absolute, is_absolute(style) || (child_escapes && !is_positioned(style))};
}
}  // namespace

void apply_positioning(RenderObject& root, IGraphicsContext& context, const Rect& viewport) {
    ContainingBlock containing{};
    Rect parent_abs{0.0f, 0.0f, 0.0f, 0.0f};
    // The viewport has an authored height, so a percentage offset against the
    // root resolves normally.
    apply_positioning_recursive(root, context, viewport, parent_abs, containing, true);
}

}  // namespace Hummingbird::Layout::Positioning
