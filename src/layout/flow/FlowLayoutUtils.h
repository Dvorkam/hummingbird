#pragma once

#include <stddef.h>

#include <memory>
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

ChildMargins compute_child_margins(const Css::ComputedStyle* style, bool allow_auto);
Css::ComputedStyle::Float resolve_float_type(RenderObject& child, bool ignore_absolute);
void flush_line(LineCursor& cursor, float cursor_left);

// `constraint` is the pass the PARENT is being laid out in, and it is handed
// down unchanged: measuring a box at max-content means measuring everything
// inside it the same way. Losing it here is what let a percentage width inside a
// measured table resolve against the 100000px probe (regression from story
// 10.4.1, fixed in 10.2.1.2's follow-up).
void layout_block_child(IGraphicsContext& context, RenderObject& child, const ChildMargins& margins, LineCursor& cursor,
                        float content_left, float content_width, SizeConstraint constraint);
void layout_float_child(IGraphicsContext& context, RenderObject& child, const ChildMargins& margins, LineCursor& cursor,
                        Css::ComputedStyle::Float float_type, std::vector<FloatLayout::FloatBox>& floats,
                        float& max_float_bottom, float content_left, float content_right, SizeConstraint constraint);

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
