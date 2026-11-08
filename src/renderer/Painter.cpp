#include "renderer/Painter.h"

#include "core/platform_api/IGraphicsContext.h"
#include "layout/RenderObject.h"
#include "layout/geometry/ScrollContainer.h"
#include "layout/paint/PaintUtils.h"
#include "layout/paint/StackingContext.h"
#include "renderer/RenderCommandUtils.h"

namespace Hummingbird::Renderer {

namespace {
constexpr Color kOutlineColor{255, 0, 0, 100};
// Translucent grey reads on both light and dark pages without having to know
// anything about what is underneath.
constexpr Color kThumbColor{0, 0, 0, 90};
}  // namespace

void Painter::paint(const Layout::RenderObject& root, IGraphicsContext& context, const PaintOptions& options) {
    context.set_viewport(options.viewport);
    const Layout::Rect* viewport =
        (options.viewport.width > 0.0f && options.viewport.height > 0.0f) ? &options.viewport : nullptr;

    // Painting is now a linear replay of the order CSS 2.1 Appendix E defines
    // (story 10.3.1). The walk that used to live here — push a clip on the way
    // in, pop it on the way out, multiply opacity down the ancestor chain —
    // could only paint boxes in the order the tree held them, which is not the
    // order a page is painted in the moment anything is positioned.
    //
    // Everything ancestors imposed travels on the entry instead, so a box that
    // paints far from its DOM neighbours still carries their clip and opacity.
    const auto order = Layout::Stacking::build_paint_order(root, viewport);

    for (const auto& entry : order) {
        if (entry.clip) {
            context.push_clip(*entry.clip);
        }
        context.set_global_alpha(entry.alpha);
        if (entry.kind == Layout::Stacking::PaintEntry::Kind::ScrollIndicator) {
            if (options.scroll_indicators) {
                Layout::PaintUtils::draw_rounded_fill(context, entry.absolute, Layout::Scroll::ThumbMetrics::kRadius,
                                                      kThumbColor);
            }
        } else if (entry.node) {
            // `visibility` is inherited, so a hidden ancestor has already marked
            // its descendants hidden; a descendant that sets `visible` again
            // still gets its own entry and paints.
            const auto* style = entry.node->get_computed_style();
            if (!style || style->visibility == Css::ComputedStyle::Visibility::Visible) {
                entry.node->paint_self(context, entry.offset);
            }
            if (options.debug_outlines) {
                RenderCommandUtils::draw_outline(context, entry.absolute, kOutlineColor);
            }
        }
        if (entry.clip) {
            context.pop_clip();
        }
    }
    context.set_global_alpha(1.0f);
}

}  // namespace Hummingbird::Renderer
