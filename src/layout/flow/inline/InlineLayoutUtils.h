#pragma once

#include <stddef.h>

#include <memory>
#include <vector>

#include "core/platform_api/IGraphicsContext.h"
#include "layout/RenderObject.h"
#include "layout/flow/inline/IInlineParticipant.h"
#include "layout/flow/inline/InlineTypes.h"
#include "layout/geometry/metrics/IntrinsicProbe.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird {
class IGraphicsContext;
namespace Layout {
class RenderObject;
}  // namespace Layout
}  // namespace Hummingbird

namespace Hummingbird::Layout::InlineLayout {

void append_static_position_run(RenderObject& box, std::vector<InlineRun>& runs);

// The width an atomic inline is measured at. Oversized on purpose: it is a
// PROBE, so inline content sits at its natural unwrapped position and the
// shrink-to-fit result is the max-content width. Nothing may compare against
// it or treat it as a real containing block — see `SizeConstraint`, which
// exists because two bugs did exactly that.
inline constexpr float kInlineAtomicProbeWidth = Metrics::kIntrinsicProbeWidth;

struct AtomicInlineSize {
    float width = 0.0f;
    float height = 0.0f;
};

// Measure an atomic inline (an inline-block, or an inline with insets) AND
// leave its subtree laid out at the width it will actually be painted at.
//
// The second pass is not an optimisation detail, it is the CSS model:
// shrink-to-fit DETERMINES a width, and the box is then laid out at that width
// (CSS 2.1 §10.3.5). Measuring alone leaves every descendant holding the
// geometry it was given at the probe — a block-level child stretched to fill
// 100000px stays 100000px wide, because only the atomic's own `m_rect` is
// patched up afterwards from the inline run.
//
// That was `T-LAYOUT-INLINE-BLOCK-STALE-DESCENDANTS-1`: six `<li>` rects at
// 99969px on old.reddit.com — the probe minus 31px of ancestor insets. It
// survived a long time because the atomic's OWN width was always correct, which
// is what a test or an inspector usually looks at.
// `percent_basis` is the CONTAINING BLOCK's content width, for the definite pass
// at the end. An atomic inline shrink-to-fits, but its percentage padding is
// still a fraction of the block it sits in -- not of the width it shrank to.
// `percent_height_basis` is the same for the vertical axis: an atomic inline
// with `height: 50%` needs the block's height, and the probe pass cannot supply
// one.
AtomicInlineSize measure_atomic_inline(IGraphicsContext& context, RenderObject& box,
                                       std::optional<float> percent_basis = std::nullopt,
                                       std::optional<float> percent_height_basis = std::nullopt);

// THE one place an atomic inline's margins meet the line.
//
// An atomic inline takes its MARGIN box's room on the line, and its border box
// is placed inside that. The four atomic participants (`AtomicInlineBox` for
// inline-block and inline-flex, `InlineBox` when it has insets, `RenderImage`,
// `RenderSvg`) each built their run from the border box and wrote the run's
// rect straight back, so a margin on any of them took no room: two
// `inline-block; margin-right: .5rem` tags on novinky.cz touched, and the next
// box sat at x=30 where Chrome has 36 (T-LAYOUT-ATOMIC-INLINE-MARGIN-1). Four
// copies of the same four lines is why it was wrong four times; they now all
// go through these three functions.
//
// `resolve_atomic_inline_margins` is called while MEASURING, the only step
// that knows the containing block a percentage margin is a fraction of (absent
// in an intrinsic pass, where it contributes nothing). `auto` is zero: an
// inline-level box has no free space to distribute (CSS 2.1 §10.3.2, §10.3.9).
struct AtomicInlineMargins {
    float left = 0.0f;
    float right = 0.0f;
    float top = 0.0f;
    float bottom = 0.0f;
};
AtomicInlineMargins resolve_atomic_inline_margins(const Css::ComputedStyle* style, const InlineMeasureContext& measure);

// The run of an atomic inline whose BORDER box is `width` x `height` with its
// baseline `ascent` below the border box's top. `ascent >= height` means the
// box has no baseline of its own and sits on the line by its bottom edge,
// which for an atomic inline is its bottom MARGIN edge (CSS 2.1 §10.8.1).
// A negative margin pulls the neighbours in, but the run never takes less
// than no room.
InlineRun make_atomic_inline_run(RenderObject& owner, float width, float height, float ascent,
                                 const AtomicInlineMargins& margins);

// The border box of the atomic inline that `run` belongs to, given the
// fragment the line gave that run.
Rect atomic_inline_border_box(const InlineFragment& fragment, const InlineRun& run);

struct InlineLayoutResult {
    std::vector<InlineFragment> fragments;
    std::vector<float> heights;
    float last_line_width = 0.0f;
};

struct GroupLayoutContext {
    float start_x = 0.0f;
    float base_x = 0.0f;
    float base_y = 0.0f;
    float content_width = 0.0f;
    Css::ComputedStyle::TextAlign align = Css::ComputedStyle::TextAlign::Left;
    float wrap_width = 0.0f;
    bool no_wrap = false;
    bool text_overflow_ellipsis = false;
    bool capture_fragments = false;
    // The containing block's content width, for participants that resolve a
    // percentage against it. NOT `content_width` above, which is the current
    // float band and narrows as floats intrude — a percentage resolves against
    // the block, not against however much of the block this line happens to
    // have left. Absent during an intrinsic pass.
    InlineMeasureContext measure;
};

void measure_inline_participants(IGraphicsContext& context, std::vector<std::unique_ptr<RenderObject>>& children,
                                 size_t& i, const InlineMeasureContext& measure);
void collect_inline_runs(IGraphicsContext& context, std::vector<std::unique_ptr<RenderObject>>& children, size_t& i,
                         std::vector<InlineRun>& runs);
InlineLayoutResult layout_inline_group(IGraphicsContext& context, std::vector<std::unique_ptr<RenderObject>>& children,
                                       size_t& i, const GroupLayoutContext& layout);
void align_inline_lines(std::vector<InlineLine>& lines, float available_width, Css::ComputedStyle::TextAlign align);
InlineLayoutResult apply_inline_fragments(const std::vector<InlineLine>& lines, const std::vector<InlineRun>& runs,
                                          float base_x, float base_y, bool capture_fragments);
void update_cursor_for_inline(float& cursor_x, float& cursor_y, float& cursor_line_height, float base_x, float base_y,
                              const InlineLayoutResult& layout);

}  // namespace Hummingbird::Layout::InlineLayout
