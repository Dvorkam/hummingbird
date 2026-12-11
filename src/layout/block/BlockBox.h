#pragma once

#include <stddef.h>

#include <memory>

#include "layout/RenderObject.h"
#include "layout/flow/inline/AtomicInlineBox.h"
#include "layout/flow/inline/IInlineParticipant.h"
#include "layout/geometry/Geometry.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"

namespace Hummingbird {
namespace DOM {
class Node;
}  // namespace DOM
}  // namespace Hummingbird

namespace Hummingbird::Layout {

class BlockBox : public RenderObject {
public:
    static std::unique_ptr<BlockBox> create(const DOM::Node* dom_node) {
        return std::unique_ptr<BlockBox>(new BlockBox(dom_node));
    }

    void layout_impl(IGraphicsContext& context, const LayoutInput& input) override;

    bool auto_width_fills_available() const override { return true; }

protected:
    explicit BlockBox(const DOM::Node* dom_node) : RenderObject(dom_node) {}

    // How this box's OWN `width`/`min-width`/`max-width` take part in its
    // layout. A table cell overrides this to `Ignore`, because the column
    // algorithm has already consumed those as sizing hints and the column width
    // it produced is now the cell's width — re-applying them here would resolve
    // the same declaration a second time, against a bound the declaration
    // itself created (T-LAYOUT-TABLE-CELL-DOUBLE-WIDTH-1).
    virtual Metrics::BoxWidthPolicy box_width_policy() const { return Metrics::BoxWidthPolicy::WidthAndMax; }
};

// An inline-level block container. Everything about taking part in a line comes
// from `AtomicInlineBox`, which `InlineFlexBox` shares; the only thing left here
// is the height resolution an inline-block does on top of `BlockBox::layout_impl`.
class InlineBlockBox : public AtomicInlineBox<BlockBox> {
public:
    static std::unique_ptr<InlineBlockBox> create(const DOM::Node* dom_node) {
        return std::unique_ptr<InlineBlockBox>(new InlineBlockBox(dom_node));
    }

    void layout_impl(IGraphicsContext& context, const LayoutInput& input) override;

private:
    explicit InlineBlockBox(const DOM::Node* dom_node) : AtomicInlineBox<BlockBox>(dom_node) {}
};

// A BLOCK-LEVEL block container whose auto width is SHRINK-TO-FIT rather than
// the width of its containing block: CSS 2.1 §10.3.5's
// min(max(min-content, available), max-content), clamped by min/max-width.
//
// It is the box `display: table` gets today (T-CSS-DISPLAY-TABLE-VALUE-1):
// what CSS 2.1 §17.2.1's table wrapper box amounts to for a table whose only
// content is one anonymous cell -- block-level, a new block formatting context,
// as wide as its content and no wider than the space unless the content cannot
// fit. Floats it contains stay inside it and lengthen it, as they do in every
// `BlockBox` (each lays its floats out in its own list). When the table layout
// serves the display values (T-LAYOUT-DISPLAY-TABLE-FAMILY-1), `display: table`
// moves to `RenderTable`; the sizing here is the general shrink-to-fit rule and
// is not table-specific.
class ShrinkToFitBlockBox : public BlockBox {
public:
    static std::unique_ptr<ShrinkToFitBlockBox> create(const DOM::Node* dom_node) {
        return std::unique_ptr<ShrinkToFitBlockBox>(new ShrinkToFitBlockBox(dom_node));
    }

    void layout_impl(IGraphicsContext& context, const LayoutInput& input) override;

    // It fits itself, in `layout_impl`.
    bool auto_width_fills_available() const override { return false; }

private:
    explicit ShrinkToFitBlockBox(const DOM::Node* dom_node) : BlockBox(dom_node) {}
};

}  // namespace Hummingbird::Layout
