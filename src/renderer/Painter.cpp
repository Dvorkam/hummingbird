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

// Pushes the container's clip, if it has one. The RULE lives in
// Layout::Scroll::clip_rect_for so hit-testing applies exactly the same one —
// a painter that clips what the hit-test accepts lets the user click things
// they cannot see.
bool push_overflow_clip(const Layout::RenderObject& node, IGraphicsContext& context, const Layout::Rect& absolute,
                        const Layout::Rect* viewport) {
    const auto clip = Layout::Scroll::clip_rect_for(node.get_computed_style(), node.is_scroll_container(),
                                                    node.has_absolute_descendant(), absolute, viewport);
    if (!clip) {
        return false;
    }
    context.push_clip(*clip);
    return true;
}

// Draws a scroll indicator for a box the user can actually scroll.
//
// Overlaid on the content, not given a gutter — see Scroll::vertical_thumb_rect
// for why. Drawn on the way OUT of the node, after its own clip is popped, so
// the indicator is not clipped by the very container it belongs to.
void paint_scroll_indicator(const Layout::RenderObject& node, IGraphicsContext& context, const Layout::Rect& absolute,
                            const Layout::Rect* viewport) {
    const auto* style = node.get_computed_style();
    const bool is_viewport = node.has_visible_size_override();
    if (!is_viewport && (!style || !node.is_scroll_container())) {
        return;
    }
    // `hidden` clips without being scrollable, so it gets no indicator; only
    // `scroll`/`auto` (and the page itself) do.
    if (!is_viewport && !Layout::Scroll::axis_is_user_scrollable(style->overflow_y)) {
        return;
    }

    // What the user can see: the viewport for the page, the padding box for a
    // container.
    Layout::Rect visible = absolute;
    if (is_viewport) {
        if (!viewport) {
            return;
        }
        visible = *viewport;
    } else {
        const float bl = style->border_width.left;
        const float bt = style->border_width.top;
        const float br = style->border_width.right;
        const float bb = style->border_width.bottom;
        visible = Layout::Rect{absolute.x + bl, absolute.y + bt, std::max(0.0f, absolute.width - bl - br),
                               std::max(0.0f, absolute.height - bt - bb)};
    }

    const auto thumb = Layout::Scroll::vertical_thumb_rect(visible, node.scroll_range(), node.scroll_offset());
    if (!thumb) {
        return;
    }
    // Translucent grey reads on both light and dark pages without having to know
    // anything about what is underneath.
    constexpr Color kThumbColor{0, 0, 0, 90};
    Layout::PaintUtils::draw_rounded_fill(context, *thumb, Layout::Scroll::ThumbMetrics::kRadius, kThumbColor);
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
        [&](const Layout::RenderObject& current, const Layout::Rect& absolute, const Layout::Point&) {
            if (!mutable_context.clip_stack.empty()) {
                if (mutable_context.clip_stack.back()) {
                    context.pop_clip();
                }
                mutable_context.clip_stack.pop_back();
            }
            // After the clip is popped, so a container cannot clip its own
            // indicator away.
            paint_scroll_indicator(current, context, absolute, mutable_context.viewport);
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
