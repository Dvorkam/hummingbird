#pragma once

#include <stddef.h>

#include <memory>

#include "layout/RenderObject.h"
#include "layout/flow/inline/IInlineParticipant.h"
#include "layout/flow/inline/InlineLayoutUtils.h"
#include "layout/geometry/Geometry.h"

namespace Hummingbird {
namespace DOM {
class Node;
}  // namespace DOM
}  // namespace Hummingbird

namespace Hummingbird::Layout {

class InlineBox : public RenderObject, public IInlineParticipant {
public:
    static std::unique_ptr<InlineBox> create(const DOM::Node* dom_node) {
        return std::unique_ptr<InlineBox>(new InlineBox(dom_node));
    }

    void layout_impl(IGraphicsContext& context, const LayoutInput& input) override;

    IInlineParticipant* as_inline_participant() override { return this; }
    const IInlineParticipant* as_inline_participant() const override { return this; }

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
    explicit InlineBox(const DOM::Node* dom_node) : RenderObject(dom_node) {}

    bool m_inline_atomic = false;
    float m_inline_measured_width = 0.0f;
    float m_inline_measured_height = 0.0f;
    InlineLayout::AtomicInlineMargins m_inline_margins{};
};

}  // namespace Hummingbird::Layout
