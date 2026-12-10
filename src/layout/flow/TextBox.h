#pragma once

#include <stddef.h>

#include <memory>
#include <string>
#include <vector>

#include "core/dom/Text.h"
#include "core/platform_api/IGraphicsContext.h"
#include "layout/RenderObject.h"
#include "layout/flow/inline/IInlineParticipant.h"
#include "layout/flow/inline/InlineTypes.h"
#include "layout/geometry/Geometry.h"

namespace Hummingbird::Layout {

class TextBox : public RenderObject, public IInlineParticipant {
public:
    static std::unique_ptr<TextBox> create(const DOM::Text* dom_node) {
        return std::unique_ptr<TextBox>(new TextBox(dom_node));
    }

    void layout_impl(IGraphicsContext& context, const LayoutInput& input) override;
    void paint_self(IGraphicsContext& context, const Point& offset) const override;
    const std::string& rendered_text() const { return m_rendered_text; }

    const DOM::Text* get_dom_node() const { return static_cast<const DOM::Text*>(m_dom_node); }
    // The text this box is made from, before white-space processing and
    // `text-transform`: its DOM text node's, or, for the text of a `::before`
    // / `::after` box (which has no node), the pseudo-element's `content`
    // string. Read this, never `get_dom_node()->get_text()`.
    const std::string& source_text() const;

    IInlineParticipant* as_inline_participant() override { return this; }
    const IInlineParticipant* as_inline_participant() const override { return this; }

    // A text node inherits no `display`, so the base implementation would call
    // the page's text block-level and paint it under later block backgrounds.
    bool is_inline_level() const override { return true; }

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
    explicit TextBox(const DOM::Text* dom_node);

    void paint_fragments(IGraphicsContext& context, const TextStyle& text_style, float absolute_x, float absolute_y,
                         const Css::ComputedStyle* style, bool underline) const;
    void paint_lines(IGraphicsContext& context, const TextStyle& text_style, float absolute_x, float absolute_y,
                     const Css::ComputedStyle* style, bool underline) const;

    struct TextFragment {
        std::string text;
        Rect rect;
        size_t line_index = 0;
        float ascent = 0.0f;
    };

    std::string m_rendered_text;
    std::vector<std::string> m_lines;
    std::vector<float> m_line_widths;
    std::vector<float> m_line_x_offsets;
    std::vector<TextFragment> m_fragments;
    std::vector<InlineRun> m_inline_runs;
    float m_line_height = 0.0f;
    TextMetrics m_last_metrics{};
};

}  // namespace Hummingbird::Layout
