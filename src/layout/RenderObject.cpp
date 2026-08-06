#include "layout/RenderObject.h"

#include <algorithm>
#include <optional>

#include "core/dom/Element.h"
#include "core/platform_api/IGraphicsContext.h"
#include "core/platform_api/IImageDecoder.h"
#include "html/HtmlTagNames.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"
#include "layout/paint/PaintUtils.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Layout {

// Story 10.2.1.0. Children are positioned relative to this box's border-box
// origin (see the paint loop below, which offsets by `m_rect.x/y` before
// recursing), so the far edge of the content is simply the largest child edge in
// that same space. Subtracting the container's own content box gives how far it
// can scroll.
//
// Measured from the CONTENT box, not the border box: CSS scrollable overflow is
// content that escapes the padding box, and a container's own padding is space
// its content legitimately occupies rather than overflow to be scrolled to.
namespace {
// The tag of the element this box was built from, or "" for anonymous boxes and
// text.
std::string_view tag_of(const DOM::Node* node) {
    const auto* element = dynamic_cast<const DOM::Element*>(node);
    return element ? std::string_view{element->get_tag_name()} : std::string_view{};
}
}  // namespace

bool RenderObject::is_document_element_box() const {
    return tag_of(m_dom_node) == Hummingbird::Html::TagNames::Html;
}

bool RenderObject::is_body_box() const {
    return tag_of(m_dom_node) == Hummingbird::Html::TagNames::Body;
}

bool RenderObject::propagates_overflow_to_viewport() const {
    const std::string_view tag = tag_of(m_dom_node);
    if (tag == Hummingbird::Html::TagNames::Html) {
        return true;  // the root element always propagates
    }
    if (tag != Hummingbird::Html::TagNames::Body) {
        return false;
    }
    // `body` propagates only when the root did not already: if `html` sets an
    // overflow of its own, that one wins and body clips normally.
    const auto* html = m_parent;
    if (!html || tag_of(html->get_dom_node()) != Hummingbird::Html::TagNames::Html) {
        return false;
    }
    return !Scroll::establishes_scroll_container(html->get_computed_style());
}

bool RenderObject::is_scroll_container() const {
    if (!Scroll::establishes_scroll_container(get_computed_style())) {
        return false;
    }
    return !propagates_overflow_to_viewport();
}

Scroll::ScrollRange RenderObject::scroll_range() const {
    const auto* style = get_computed_style();
    const Metrics::Insets insets = Metrics::compute_insets(style);
    // The viewport's visible size is the window, not its own box — see
    // set_visible_size_override. Every other container sees its own content box.
    const float content_width = m_visible_size_override ? m_visible_size_override->width
                                                        : std::max(0.0f, m_rect.width - insets.left - insets.right);
    const float content_height = m_visible_size_override ? m_visible_size_override->height
                                                         : std::max(0.0f, m_rect.height - insets.top - insets.bottom);

    float far_right = 0.0f;
    float far_bottom = 0.0f;
    for (const auto& child : m_children) {
        if (!child) {
            continue;
        }
        const Rect& child_rect = child->get_rect();
        far_right = std::max(far_right, child_rect.x + child_rect.width);
        far_bottom = std::max(far_bottom, child_rect.y + child_rect.height);
    }
    // Child positions include this box's leading insets, so take them back off to
    // express the extent in content-box space.
    const float scrollable_width = std::max(0.0f, far_right - insets.left);
    const float scrollable_height = std::max(0.0f, far_bottom - insets.top);
    if (m_visible_size_override) {
        // The root's own box already spans the document, and a child may be
        // shorter than it (the document height comes from the flow, not from any
        // single child), so the box itself is the honest content extent.
        return Scroll::range_from(content_width, content_height, std::max(scrollable_width, m_rect.width),
                                  std::max(scrollable_height, m_rect.height));
    }
    return Scroll::range_from(content_width, content_height, scrollable_width, scrollable_height);
}

void RenderObject::layout_impl(IGraphicsContext& context, const LayoutInput& input) {
    const Rect& bounds = input.bounds;
    m_rect = bounds;
}

void RenderObject::paint(IGraphicsContext& context, const Point& offset) const {
    const auto* style = get_computed_style();
    Point paint_offset = offset;
    if (style && style->transform_has_translate) {
        paint_offset.x += style->transform_translate_x;
        paint_offset.y += style->transform_translate_y;
    }
    paint_self(context, paint_offset);

    // NOTE: overflow clipping is NOT done here. This function is not the
    // document's paint path — `Renderer::Painter` walks the tree itself and
    // calls `paint_self`, so a clip pushed here never ran in the browser
    // (discovered by story 10.2.1.2, which moved it to the painter where the
    // document is actually drawn). Only RenderListItem's marker still routes
    // through here.
    Point child_offset = {paint_offset.x + m_rect.x, paint_offset.y + m_rect.y};
    for (auto& child : m_children) {
        child->paint(context, child_offset);
    }
}

void RenderObject::paint_self(IGraphicsContext& context, const Point& offset) const {
    const auto* style = get_computed_style();
    Layout::Rect rect{offset.x + m_rect.x, offset.y + m_rect.y, m_rect.width, m_rect.height};
    PaintUtils::draw_box_decoration(context, rect, style, m_background_image);
}

}  // namespace Hummingbird::Layout
