#pragma once

#include <stddef.h>

#include <memory>
#include <optional>
#include <vector>

#include "core/platform_api/IGraphicsContext.h"
#include "layout/RenderObject.h"
#include "layout/block/FloatLayoutUtils.h"
#include "layout/flow/inline/InlineLayoutUtils.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird {
class IGraphicsContext;
namespace Layout {
class RenderObject;
}  // namespace Layout
}  // namespace Hummingbird

namespace Hummingbird::Layout::FlowLayout {

// Record an out-of-flow child's hypothetical margin edge without advancing flow.
//
// `anchor` is the START of the current line, and that is the only thing a block
// formatting context ever has to offer: an out-of-flow child sitting MID-line
// never reaches here, because `collect_inline_runs` continues an inline group
// straight through one and places it from the line itself (an inline-level box
// keeps its position in the line; a block-level one starts the next). Asserted
// the hard way -- a probe that aborted whenever the line start and the live
// cursor disagreed ran the whole suite without firing.
bool record_static_position(RenderObject& child, const Point& anchor);

// The width inline content may occupy before it wraps.
//
// **Zero is a SENTINEL meaning "never wrap"** — it is how `white-space: nowrap`
// is expressed, and `InlineLineBuilder::should_wrap` bails on `max_width <= 0`.
// A min-content pass therefore may never arrive at zero by arithmetic: measuring
// in zero width returns the WIDEST possible line rather than the narrowest,
// which is exactly backwards (T-LAYOUT-WRAP-WIDTH-SENTINEL-1).
//
// That is not hypothetical. A table cell with `padding: 4px 8px` measured at a
// 1px min-content probe has a content band of `1 - 16` clamped to 0, so its text
// laid out unwrapped and the cell reported a min-content of 1188px for one
// paragraph. The column then could not be shrunk below that and Wikipedia's
// message boxes overflowed a 1024px viewport by 215px.
//
// So a min-content pass asks for the smallest POSITIVE width: every run wraps at
// its first opportunity, each unbreakable unit lands on its own line, and the
// widest line IS the min-content width. Which is what the pass means.
constexpr float kMinContentWrapWidth = 0.01f;

inline float resolve_wrap_width(const Css::ComputedStyle* style, float band_width, SizeConstraint constraint) {
    if (style && style->whitespace == Css::ComputedStyle::WhiteSpace::NoWrap) {
        return 0.0f;  // the sentinel: content that cannot wrap at all
    }
    if (constraint == SizeConstraint::MinContent) {
        return kMinContentWrapWidth;
    }
    return band_width;
}

// Alignment NEVER affects an intrinsic size. It distributes free space, and an
// intrinsic measurement is asking how much space the content needs — a question
// whose answer cannot depend on where leftover space is placed. So it is
// neutralised for the whole measuring pass.
//
// This used to make an exception for a box with an explicit `width`, on the
// reasoning that such a box is measured at its real width rather than at a
// probe. That stopped being true for table cells, whose width declaration is
// owned by the column algorithm and therefore ignored during their own layout
// (T-LAYOUT-TABLE-CELL-DOUBLE-WIDTH-1): the cell is measured at the full
// 100000px probe while still carrying the `width` that suppressed the guard.
// Wikipedia's `.navbox-group` is `text-align: right; width: 1%`, so its label
// was pushed to x≈99948 and the column reported a max-content width of exactly
// 100000 (T-LAYOUT-ALIGN-INFLATES-INTRINSIC-1).
//
// Shared rather than copied because BlockBox and RenderListItem own separate
// inline-flow loops and must agree during table, flex and shrink-to-fit probes.
// They did not: the rule was fixed in BlockBox only, and RenderListItem carried
// the same defect until 2026-08-17 — a right-aligned `<li>` inflated its
// column exactly as the cell had (RightAlignedListItemDoesNotInflateIntrinsicWidths).
inline Css::ComputedStyle::TextAlign resolve_text_align(const Css::ComputedStyle* style, SizeConstraint constraint) {
    const auto align = style ? style->text_align : Css::ComputedStyle::TextAlign::Left;
    return is_intrinsic_measurement(constraint) ? Css::ComputedStyle::TextAlign::Left : align;
}

// What a participant may resolve a percentage against while it is being
// MEASURED — the containing block's content width, or nothing.
//
// Two ways to have nothing, and they must both answer `nullopt`:
//
//   - an intrinsic pass, where the available width is the 100000px probe. A
//     probe is not a containing block; that confusion is what `SizeConstraint`
//     was introduced to end.
//   - a containing block that collapsed to zero or less. A non-positive extent
//     is INDEFINITE, not a basis of zero — the same rule
//     `RenderImage::layout_impl` and `BlockBox::resolve_height_constraint` have
//     applied since story 8.5.1.
//
// The second is the one that bites. `max-width: 100%` against a zero basis
// clamps an image to ZERO and it disappears; the bug this replaced at least
// left it visible at 100px. Collapsed containers are what a badly broken page
// is made of, so getting this wrong turns one layout bug into a page with no
// images on it — which reads as a separate image bug and sends you looking in
// the wrong place. It did: the inline path shipped without this guard, and the
// symptom reported was "no pictures at all".
//
// Shared rather than copied for the same reason `resolve_wrap_width` above is:
// BlockBox and RenderListItem own separate inline-flow loops, and every rule
// that has been written twice here has eventually been fixed in only one.
inline std::optional<float> resolve_inline_percent_basis(float content_width, SizeConstraint constraint) {
    if (is_intrinsic_measurement(constraint) || content_width <= 0.0f) {
        return std::nullopt;
    }
    return content_width;
}

// What a block tells the inline content it lays out. Built here because a block
// and a list item each run their own copy of the inline loop and must say the
// same thing.
inline InlineMeasureContext make_inline_measure_context(float content_width, SizeConstraint constraint,
                                                        std::optional<float> percent_height_basis) {
    InlineMeasureContext measure;
    measure.percent_basis = resolve_inline_percent_basis(content_width, constraint);
    measure.percent_height_basis = percent_height_basis;
    measure.min_content = constraint == SizeConstraint::MinContent;
    return measure;
}

struct LineCursor {
    float x = 0.0f;
    float y = 0.0f;
    float line_height = 0.0f;
};

struct ChildMargins {
    float left = 0.0f;
    float right = 0.0f;
    float top = 0.0f;
    float bottom = 0.0f;
    bool left_auto = false;
    bool right_auto = false;
};

// `percent_basis` is the containing block's content width, which a percentage
// margin resolves against on EVERY side (CSS 2.1 8.3).
//
// `constraint` is here so the intrinsic rule lives in ONE place rather than in a
// ternary at each of the five call sites: during a min/max-content pass the
// basis is the 100000px probe, which is not a containing block, and a percentage
// of an indefinite width contributes nothing.
ChildMargins compute_child_margins(const Css::ComputedStyle* style, bool allow_auto, float percent_basis = 0.0f,
                                   SizeConstraint constraint = SizeConstraint::Definite);
Css::ComputedStyle::Float resolve_float_type(RenderObject& child, bool ignore_absolute);
void flush_line(LineCursor& cursor, float cursor_left);

// `constraint` is the pass the PARENT is being laid out in, and it is handed
// down unchanged: measuring a box at max-content means measuring everything
// inside it the same way. Losing it here is what let a percentage width inside a
// measured table resolve against the 100000px probe (regression from story
// 10.4.1, fixed in 10.2.1.2's follow-up).
//
// `height_basis` is the containing block's content HEIGHT, when it has a
// definite one -- what a percentage height on the child resolves against. Absent
// is the common case and means indefinite; see LayoutInput::percent_height_basis.
//
// `content_left`/`content_width` are the containing block's content box. Beside
// earlier `floats` the child is laid out in the band they leave free, but its
// percentages still resolve against the whole content box: the band is the
// space it gets, not the block it sits in (T-LAYOUT-PERCENT-WIDTH-BASIS-1).
// This was two copies, in `BlockBox` and `RenderListItem`, each passing the
// band as the basis.
void layout_block_child(IGraphicsContext& context, RenderObject& child, const ChildMargins& margins, LineCursor& cursor,
                        const std::vector<FloatLayout::FloatBox>& floats, float content_left, float content_width,
                        SizeConstraint constraint, std::optional<float> height_basis = std::nullopt);
void layout_float_child(IGraphicsContext& context, RenderObject& child, const ChildMargins& margins, LineCursor& cursor,
                        Css::ComputedStyle::Float float_type, std::vector<FloatLayout::FloatBox>& floats,
                        float& max_float_bottom, float content_left, float content_right, SizeConstraint constraint,
                        std::optional<float> height_basis = std::nullopt);

// `measure` carries the containing block down to participants that size
// themselves during measurement (replaced elements). It is deliberately separate
// from `content_width`, which is the float band for this line.
InlineLayout::InlineLayoutResult layout_inline_group(IGraphicsContext& context,
                                                     std::vector<std::unique_ptr<RenderObject>>& children, size_t& i,
                                                     LineCursor& cursor, float base_x, float content_width,
                                                     Css::ComputedStyle::TextAlign text_align, float wrap_width,
                                                     bool no_wrap, bool text_overflow_ellipsis, bool capture_fragments,
                                                     const InlineMeasureContext& measure);

}  // namespace Hummingbird::Layout::FlowLayout
