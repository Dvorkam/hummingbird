#pragma once

#include <stddef.h>

#include <memory>
#include <vector>

#include "core/ResourceRef.h"
#include "core/dom/Element.h"
#include "core/platform_api/IGraphicsContext.h"
#include "layout/RenderObject.h"
#include "layout/flow/inline/IInlineParticipant.h"
#include "layout/flow/inline/InlineLayoutUtils.h"
#include "layout/geometry/Geometry.h"

namespace Hummingbird {
struct ImageBitmap;
}

namespace Hummingbird::Layout {

class RenderImage : public RenderObject, public IInlineParticipant {
public:
    static std::unique_ptr<RenderImage> create(const DOM::Element* dom_node) {
        return std::unique_ptr<RenderImage>(new RenderImage(dom_node));
    }

    void layout_impl(IGraphicsContext& context, const LayoutInput& input) override;
    void paint_self(IGraphicsContext& context, const Point& offset) const override;

    // The image is named, not held (T-RESOURCE-REF-1). A render object outlives
    // the store's decisions about a resource — decode, replacement, failure,
    // navigation — so holding the pixels was a use-after-free waiting for an
    // animation to widen the window. Sizing and painting both resolve through
    // the graphics context, and the resulting pointer dies with the call.
    bool set_image(ResourceRef image);
    ResourceRef image() const { return m_image_ref; }

    // The intrinsic size this box was last SIZED with, against the intrinsic
    // size available now. Equal means an arriving decode cannot move anything
    // and the relayout it would have triggered is pure cost
    // (T-PERF-RELAYOUT-ON-LOAD-1).
    bool intrinsic_size_changed(IGraphicsContext& context) const override;

    bool is_replaced() const override { return true; }

    IInlineParticipant* as_inline_participant() override;
    const IInlineParticipant* as_inline_participant() const override;

protected:
    void reset_inline_layout() override;
    void measure_inline(IGraphicsContext& context, const InlineMeasureContext& measure) override;
    void collect_inline_runs(IGraphicsContext& context, std::vector<InlineRun>& runs) override;
    void apply_inline_fragment(size_t index, const InlineFragment& fragment, const InlineRun& run) override;
    void finalize_inline_layout() override;
    void offset_inline_layout(float dx, float dy) override {
        m_rect.x += dx;
        m_rect.y += dy;
    }

private:
    explicit RenderImage(const DOM::Element* dom_node) : RenderObject(dom_node) {}

    bool should_inline() const;
    // Resolves the handle through the context, for the duration of one call.
    const ImageBitmap* resolve_image(IGraphicsContext& context) const;
    // What `compute_layout_size` was last given as the intrinsic size. Written
    // by both sizing paths — `layout_impl` and `measure_inline` — because either
    // may be the one that ran, and a value recorded by only one of them would
    // make the comparison lie for every inline image.
    void remember_intrinsic(bool has_size, float width, float height) const;
    mutable bool m_sized_with_intrinsic = false;
    mutable float m_sized_intrinsic_width = 0.0f;
    mutable float m_sized_intrinsic_height = 0.0f;

    float m_inline_measured_width = 0.0f;
    float m_inline_measured_height = 0.0f;
    InlineLayout::AtomicInlineMargins m_inline_margins{};
    ResourceRef m_image_ref{};
    mutable TextStyle alt_text_style_;
};

}  // namespace Hummingbird::Layout
