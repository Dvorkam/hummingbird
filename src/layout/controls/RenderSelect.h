#pragma once

#include <memory>
#include <string>

#include "layout/RenderObject.h"

namespace Hummingbird {
namespace DOM {
class Element;
}  // namespace DOM
}  // namespace Hummingbird

namespace Hummingbird::Layout {

// A `<select>` drop-down, story T-FORM-SELECT-CONTROL-1.
//
// Before this the engine had no idea `<select>` existed — no user-agent display
// rule, no render object — so it was a plain block and every `<option>` was a
// plain block containing text. DuckDuckGo's region picker therefore laid out as
// 67 stacked rows, `rect=(65,124 200x2252.8)`: a 2250px wall of country names
// with the search results pushed off below it.
//
// The control is drawn, not composed: its `<option>` children are `display: none`
// in the user-agent sheet, so no boxes exist for them and this box paints the
// selected option's label itself. That mirrors how the real thing works — a
// drop-down's list is not part of the document's box tree — and it means the
// 67 options cost one measurement pass each rather than 67 line boxes.
//
// **No popup.** Clicking it opens nothing yet; a drop-down list needs a layer
// above the document and an interaction model, which is `T-FORM-SELECT-POPUP-1`.
// The value it already carries is that the page LAYS OUT correctly, which is
// what was actually breaking pages.
class RenderSelect : public RenderObject {
public:
    static std::unique_ptr<RenderSelect> create(const DOM::Element* dom_node) {
        return std::unique_ptr<RenderSelect>(new RenderSelect(dom_node));
    }

    void layout_impl(IGraphicsContext& context, const LayoutInput& input) override;
    void paint_self(IGraphicsContext& context, const Point& offset) const override;
    bool is_inline_level() const override { return true; }

    // The label a user sees: the `selected` option's text, or the first option's
    // when none says so — which is what a browser shows for an untouched
    // `<select>`, and what DuckDuckGo relies on to display "All Regions".
    std::string selected_label() const;

private:
    explicit RenderSelect(const DOM::Element* dom_node);
};

}  // namespace Hummingbird::Layout
