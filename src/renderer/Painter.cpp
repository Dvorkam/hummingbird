#include "renderer/Painter.h"

#include <algorithm>
#include <vector>

#include "core/platform_api/IGraphicsContext.h"
#include "layout/RenderObject.h"
#include "layout/geometry/GeometryUtils.h"
#include "layout/geometry/PositioningUtils.h"
#include "layout/geometry/ScrollContainer.h"
#include "layout/paint/PaintUtils.h"
#include "renderer/RenderCommandUtils.h"

namespace Hummingbird::Renderer {

namespace {
constexpr Color kOutlineColor{255, 0, 0, 100};

struct PaintContext {
    Layout::Point offset;
    const Layout::Rect* viewport = nullptr;
    bool debug_outlines = false;
    std::vector<float> alpha_stack;
    // One entry per entered node: did it push a clip that exit must pop? Kept
    // parallel to the traversal rather than counted, so an early SkipChildren
    // cannot leave the graphics context's clip stack unbalanced.
    std::vector<bool> clip_stack;
};

// Clips a scroll container's content to its padding box, which is where CSS
// overflow clips — the border painted just before this stays visible.
//
// A `visible` axis must not be constrained, and a rectangle cannot express
// "unbounded". M8.5 read that as a reason to decline single-axis clipping
// entirely, which left `overflow-x: hidden` unclipped. The way out is that
// nothing outside the VIEWPORT is visible anyway, so the viewport's extent is a
// perfectly good stand-in for infinity on the free axis — and it is a real
// bound rather than a large magic number.
bool push_overflow_clip(const Layout::RenderObject& node, IGraphicsContext& context, const Layout::Rect& absolute,
                        const Layout::Rect* viewport) {
    const auto* style = node.get_computed_style();
    // `is_scroll_container` rather than the raw style check: `html`/`body`
    // propagate their overflow to the viewport and must not clip themselves.
    if (!style || !node.is_scroll_container()) {
        return false;
    }
    // An absolutely-positioned box is clipped by an ancestor's overflow only if
    // that ancestor is in its containing-block chain — CSS 2.1 §11.1.1. A STATIC
    // box is not the containing block of any absolute, so its overflow must not
    // clip one; such a descendant is positioned against the viewport (or some
    // ancestor further up) and legitimately escapes.
    //
    // The clip stack is a plain push/pop, so it cannot express "clip everything
    // here EXCEPT that subtree". Until it can, a static box with an escaping
    // descendant declines to clip: over-clipping hides content permanently,
    // while under-clipping merely lets some overflow show.
    //
    // This is not hypothetical — it is what rendered DuckDuckGo's homepage
    // blank. `body { overflow: hidden }` with all visible content
    // `position: absolute` gave a zero-height clip over the entire page, which
    // still hit-tested (so the search field accepted typing) but drew nothing.
    // Tracked as T-PAINT-ABSOLUTE-ESCAPES-CLIP-1.
    if (style->position == Css::ComputedStyle::Position::Static && node.has_absolute_descendant()) {
        return false;
    }
    const float bl = style->border_width.left;
    const float bt = style->border_width.top;
    const float br = style->border_width.right;
    const float bb = style->border_width.bottom;
    Layout::Rect clip{absolute.x + bl, absolute.y + bt, std::max(0.0f, absolute.width - bl - br),
                      std::max(0.0f, absolute.height - bt - bb)};

    const bool free_x = style->overflow_x == Css::ComputedStyle::Overflow::Visible;
    const bool free_y = style->overflow_y == Css::ComputedStyle::Overflow::Visible;
    if ((free_x || free_y) && viewport) {
        if (free_x) {
            clip.x = viewport->x;
            clip.width = viewport->width;
        }
        if (free_y) {
            clip.y = viewport->y;
            clip.height = viewport->height;
        }
    } else if (free_x || free_y) {
        // No viewport to fall back on (an off-screen measure pass): declining to
        // clip is the safe answer, since over-clipping hides content for good.
        return false;
    }
    context.push_clip(clip);
    return true;
}

void paint_tree(const Layout::RenderObject& node, IGraphicsContext& context, const PaintContext& paint_context) {
    PaintContext mutable_context = paint_context;
    mutable_context.alpha_stack.push_back(1.0f);
    context.set_global_alpha(1.0f);
    Layout::Positioning::traverse_render_tree_z_order(
        node, mutable_context.offset,
        [&](const Layout::RenderObject& current, const Layout::Rect& absolute, const Layout::Point& local_offset) {
            if (mutable_context.viewport && !Layout::rect_intersects(absolute, *mutable_context.viewport) &&
                !current.has_absolute_descendant()) {
                return Layout::Traversal::TraverseAction::SkipChildren;
            }
            // Legacy `clip: rect(...)` that collapses to an empty region hides the
            // element and its subtree (the accessibility "visually hidden"
            // pattern). Skip before pushing alpha so enter/exit stays balanced.
            if (const auto* clip_style = current.get_computed_style()) {
                if (clip_style->position == Css::ComputedStyle::Position::Absolute && clip_style->clip &&
                    clip_style->clip->hides_content()) {
                    return Layout::Traversal::TraverseAction::SkipChildren;
                }
            }
            float local_opacity = 1.0f;
            bool visible = true;
            if (const auto* style = current.get_computed_style()) {
                local_opacity = std::clamp(style->opacity, 0.0f, 1.0f);
                // `visibility` is inherited, so a hidden ancestor already marked
                // its descendants hidden; skip this box's own paint but keep
                // walking, since a child may re-set `visibility:visible`.
                visible = style->visibility == Css::ComputedStyle::Visibility::Visible;
            }
            const float parent_opacity = mutable_context.alpha_stack.back();
            const float node_opacity = parent_opacity * local_opacity;
            mutable_context.alpha_stack.push_back(node_opacity);
            context.set_global_alpha(node_opacity);
            if (visible) {
                current.paint_self(context, local_offset);
            }
            // Overflow clipping belongs HERE, on the path the document is
            // actually painted by. M8.5 put it in `RenderObject::paint`, which
            // this walker never calls — so `overflow: hidden` clipped nothing in
            // the browser until story 10.2.1.2, and no test noticed because the
            // only coverage went through the unused entry point.
            //
            // Pushed after the box paints itself, so its own border and
            // background stay visible: CSS clips a container's CONTENT, not the
            // container.
            const bool clipped = push_overflow_clip(current, context, absolute, mutable_context.viewport);
            mutable_context.clip_stack.push_back(clipped);
            if (mutable_context.debug_outlines) {
                RenderCommandUtils::draw_outline(context, absolute, kOutlineColor);
            }
            return Layout::Traversal::TraverseAction::Continue;
        },
        [&](const Layout::RenderObject&, const Layout::Rect&, const Layout::Point&) {
            if (!mutable_context.clip_stack.empty()) {
                if (mutable_context.clip_stack.back()) {
                    context.pop_clip();
                }
                mutable_context.clip_stack.pop_back();
            }
            if (!mutable_context.alpha_stack.empty()) {
                mutable_context.alpha_stack.pop_back();
            }
            const float restore_alpha = mutable_context.alpha_stack.empty() ? 1.0f : mutable_context.alpha_stack.back();
            context.set_global_alpha(restore_alpha);
            return Layout::Traversal::TraverseAction::Continue;
        });
    context.set_global_alpha(1.0f);
}

}  // namespace

void Painter::paint(const Layout::RenderObject& root, IGraphicsContext& context, const PaintOptions& options) {
    context.set_viewport(options.viewport);
    // Start the recursive paint process from the root with scroll offset applied.
    PaintContext paint_context;
    // Every scroll container's offset, the viewport's included, is applied by the
    // traversal (story 10.2.1.2), so painting starts at the origin.
    paint_context.offset = {0.0f, 0.0f};
    paint_context.viewport =
        (options.viewport.width > 0.0f && options.viewport.height > 0.0f) ? &options.viewport : nullptr;
    paint_context.debug_outlines = options.debug_outlines;
    paint_tree(root, context, paint_context);
}

}  // namespace Hummingbird::Renderer
