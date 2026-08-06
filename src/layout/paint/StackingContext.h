#pragma once

#include <optional>
#include <vector>

#include "layout/geometry/Geometry.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Layout {
class RenderObject;
}

namespace Hummingbird::Layout::Stacking {

// CSS 2.1 Appendix E painting order, story 10.3.1.
//
// This REPLACES the sibling z-index sort that stood here since M5. That sort
// asked one question per node — "which of my direct children has the larger
// z-index?" — and four things a real page depends on cannot be expressed that
// way at all:
//
//   * `z-index: auto` and `z-index: 0` are not the same. Only the second makes
//     the element a stacking context; the first leaves its positioned children
//     competing with the element's own siblings.
//   * A `z-index: -1` child must paint BEHIND its (non-context) parent's
//     background. A sibling sort can only reorder children among themselves,
//     so the parent's own background is always underneath everything.
//   * A positioned descendant of a STATIC parent belongs to the nearest
//     ancestor stacking context, not to its immediate siblings — the parent is
//     not a sorting level at all, and pretending it is buries `z-index: 5`
//     under a `z-index: 3` element two levels up.
//   * Non-positioned content has an order of its own: block backgrounds, then
//     floats, then inline content. Text belongs above every block background
//     in its stacking context, not merely above the ones that precede it in
//     tree order.
//
// So the model is a flat list instead: walk the box tree once, assign every box
// to a bucket of its nearest stacking context, and concatenate the buckets in
// the seven-step order. The result is the exact sequence the page is painted
// in, which means HIT-TESTING is the same list walked backwards. Paint and
// hit-test agreement stops being a rule two walkers have to obey separately and
// becomes a property of there being one list — the failure it prevents (the
// user clicking something other than what is drawn under the cursor) has
// already shipped here twice.
//
// Four deliberate gaps, so the next reader does not mistake them for oversights:
//
//   * `position: fixed` and `sticky` do not exist yet (10.1.1). Both always
//     establish a stacking context; `establishes_stacking_context` gets one more
//     condition when they land, and nothing else here changes.
//   * `z-index` on a flex or grid ITEM applies without `position` (css-flexbox-1
//     §5.4). This implements the CSS 2.1 rule only, so such a z-index is a
//     silent no-op — `T-STACKING-FLEX-GRID-Z-1`.
//   * Step 5 is not subdivided. Appendix E orders an inline box's own background
//     before its text; here inline-level boxes and text paint in tree order
//     within the step, which differs only when inline backgrounds overlap.
//   * A static box with an absolutely-positioned descendant declines to clip at
//     all, rather than clipping everything except that subtree — which one
//     rectangle cannot express — `T-PAINT-ABSOLUTE-ESCAPES-CLIP-1`.
struct PaintEntry {
    enum class Kind {
        Box,             // draw the box: background, border, and its own content
        ScrollIndicator  // the overlay thumb for a scrollable box (story 10.2.3)
    };

    const RenderObject* node = nullptr;
    // Where the box lands on screen, with every ancestor's scroll offset and
    // translation already folded in.
    Rect absolute{};
    // The origin `paint_self` expects: `absolute` minus the box's own rect.
    Point offset{};
    // Accumulated `opacity` down the ancestor chain. No box between a stacking
    // context and its contents can carry one, because `opacity < 1` IS a
    // stacking context — which is why a single float suffices here.
    float alpha = 1.0f;
    // Every overflow clip in force, already intersected. Nullopt means unclipped.
    // Travels WITH the entry rather than being pushed and popped around a
    // subtree, because a hoisted box is painted nowhere near its DOM ancestors.
    std::optional<Rect> clip;
    Kind kind = Kind::Box;
};

// True when this box paints its subtree as one unit that sorts as a whole.
//
// Deliberately not "is positioned". `position: relative; z-index: auto` is the
// commonest declaration on the web and does NOT establish a context; treating
// it as one is the specific mistake that makes a `z-index: 1` deep inside jump
// over an unrelated `z-index: 2` elsewhere on the page.
//
// `position: fixed` and `sticky` will join this list unconditionally when 10.1.1
// adds them — a fixed element always establishes a context, z-index or not.
bool establishes_stacking_context(const Css::ComputedStyle* style);

// The whole document in paint order, back to front.
//
// `viewport` culls boxes that cannot be seen (nullptr disables culling). Culling
// happens here, once, rather than in each consumer — a consumer that culled
// differently would be looking at a different document than the painter.
std::vector<PaintEntry> build_paint_order(const RenderObject& root, const Rect* viewport);

}  // namespace Hummingbird::Layout::Stacking
