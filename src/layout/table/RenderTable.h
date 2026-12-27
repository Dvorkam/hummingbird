#pragma once

#include <memory>
#include <vector>

#include "layout/block/BlockBox.h"

namespace Hummingbird {
class IGraphicsContext;
namespace DOM {
class Node;
}  // namespace DOM
}  // namespace Hummingbird

namespace Hummingbird::Layout {

class RenderTable : public BlockBox {
public:
    static std::unique_ptr<RenderTable> create(const DOM::Node* dom_node) {
        return std::unique_ptr<RenderTable>(new RenderTable(dom_node));
    }

    void layout_impl(IGraphicsContext& context, const LayoutInput& input) override;

    // Block-level whatever the element computes. An HTML `<table>` gets this box
    // from its TAG, so `<table style="display:inline-table">` (or `inline-block`)
    // is still laid out as a block -- and a box that answered "inline-level"
    // from its style would stop an inline around it from splitting, leaving the
    // table a child of an inline that never lays it out. The display values get
    // the table layout, inline-level included, with
    // T-LAYOUT-DISPLAY-TABLE-FAMILY-1.
    bool is_inline_level() const override { return false; }

    // An auto-width table is as wide as its columns need (CSS 2.1 §17.5.2),
    // which `resolve_table_target_width` and the column algorithm decide.
    bool auto_width_fills_available() const override { return false; }

private:
    explicit RenderTable(const DOM::Node* dom_node) : BlockBox(dom_node) {}
};

class RenderTableSection : public BlockBox {
public:
    static std::unique_ptr<RenderTableSection> create(const DOM::Node* dom_node) {
        return std::unique_ptr<RenderTableSection>(new RenderTableSection(dom_node));
    }

    void layout_rows(IGraphicsContext& context, const Rect& bounds, const std::vector<float>& column_widths,
                     SizeConstraint constraint);

private:
    explicit RenderTableSection(const DOM::Node* dom_node) : BlockBox(dom_node) {}
};

class RenderTableRow : public BlockBox {
public:
    static std::unique_ptr<RenderTableRow> create(const DOM::Node* dom_node) {
        return std::unique_ptr<RenderTableRow>(new RenderTableRow(dom_node));
    }

    void layout_row(IGraphicsContext& context, const Rect& bounds, const std::vector<float>& column_widths,
                    SizeConstraint constraint);

private:
    explicit RenderTableRow(const DOM::Node* dom_node) : BlockBox(dom_node) {}
};

class RenderTableCell : public BlockBox {
public:
    static std::unique_ptr<RenderTableCell> create(const DOM::Node* dom_node) {
        return std::unique_ptr<RenderTableCell>(new RenderTableCell(dom_node));
    }

    void layout_impl(IGraphicsContext& context, const LayoutInput& input) override;
    void paint_self(IGraphicsContext& context, const Point& offset) const override;
    float measure_intrinsic_width(IGraphicsContext& context);
    // The narrowest this cell can be — the other half automatic table layout
    // needs when the max-content sum does not fit (T-LAYOUT-TABLE-NO-SHRINK-1).
    float measure_min_intrinsic_width(IGraphicsContext& context);

protected:
    // The COLUMN owns a cell's width. `width` on a `<td>`/`<th>` is a hint the
    // column algorithm already read; applying it again while laying the cell out
    // resolves it twice — and for a percentage, the second resolution is against
    // the column width the first one produced. `width: 1%` then collapsed a
    // Wikipedia navbox group cell to 1% of its own column
    // (T-LAYOUT-TABLE-CELL-DOUBLE-WIDTH-1).
    Metrics::BoxWidthPolicy box_width_policy() const override { return Metrics::BoxWidthPolicy::Ignore; }

private:
    explicit RenderTableCell(const DOM::Node* dom_node) : BlockBox(dom_node) {}
};

}  // namespace Hummingbird::Layout
