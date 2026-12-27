#include "engine/document/DocumentInputPainter.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

#include "core/dom/Element.h"
#include "core/utils/Log.h"
#include "core/utils/TextEditBuffer.h"
#include "engine/document/DocumentInputUtils.h"
#include "engine/forms/FormControls.h"
#include "layout/RenderObject.h"
#include "layout/flow/TextStyleUtils.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"
#include "layout/paint/PaintUtils.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Engine {

namespace {
constexpr float kCaretWidth = 1.0f;
constexpr const char* kCaretFallbackGlyph = "A";
constexpr Color kFocusRingColor{66, 133, 244, 255};

struct InputPaintData {
    Layout::Rect absolute;
    Layout::Rect content;
    TextStyle text_style;
    std::string value;
    float text_x;
    float text_y;
    // Vertical advance per line, and the caret's height. For a multiline control
    // this must equal the per-row height layout reserved, or an N-row box cannot
    // hold N lines.
    float line_height;
    bool multiline = false;
};

// Splits a control's value on '\n'. A single-line value yields exactly one line,
// and a trailing newline yields a final empty line (where the caret belongs).
std::vector<std::string> split_lines(const std::string& value) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (true) {
        const size_t end = value.find('\n', start);
        if (end == std::string::npos) {
            lines.push_back(value.substr(start));
            return lines;
        }
        lines.push_back(value.substr(start, end - start));
        start = end + 1;
    }
}

// Inputs with `background: none` (DDG) paint nothing themselves, so erasing a
// deleted character needs the backdrop actually behind the control: the
// nearest ancestor with an opaque background, white as the last resort.
// The fill must stay inside that ancestor's padding box: chromeless inputs may
// intentionally overflow their styled container (DDG's input pokes past the
// form's border box), and an unclipped fill wipes the container's border and
// shadow from the cached document underneath.
struct Backdrop {
    Color color{255, 255, 255, 255};
    std::optional<Layout::Rect> clip;
};

Backdrop resolve_backdrop(const Layout::RenderObject& node, const Layout::Rect& absolute) {
    Layout::Rect current_abs = absolute;
    for (const auto* current = &node; current; current = current->get_parent()) {
        const auto* style = current->get_computed_style();
        if (style && style->background.has_value() && style->background->a == 255) {
            Layout::Rect padding_box{current_abs.x + style->border_width.left, current_abs.y + style->border_width.top,
                                     current_abs.width - style->border_width.left - style->border_width.right,
                                     current_abs.height - style->border_width.top - style->border_width.bottom};
            return {*style->background, padding_box};
        }
        // Hoist this box's rect into the parent's coordinate space before
        // walking up (child rects are parent-relative).
        const Layout::Rect relative = current->get_rect();
        const Layout::RenderObject* parent = current->get_parent();
        if (!parent) break;
        const Layout::Rect parent_relative = parent->get_rect();
        current_abs = {current_abs.x - relative.x, current_abs.y - relative.y, parent_relative.width,
                       parent_relative.height};
    }
    return {};
}

Layout::Rect intersect_rects(const Layout::Rect& a, const Layout::Rect& b) {
    float left = std::max(a.x, b.x);
    float top = std::max(a.y, b.y);
    float right = std::min(a.x + a.width, b.x + b.width);
    float bottom = std::min(a.y + a.height, b.y + b.height);
    return {left, top, std::max(0.0f, right - left), std::max(0.0f, bottom - top)};
}

Color high_contrast_text(Color background) {
    const int luma = (static_cast<int>(background.r) * 299 + static_cast<int>(background.g) * 587 +
                      static_cast<int>(background.b) * 114) /
                     1000;
    return luma >= 128 ? Color{0, 0, 0, 255} : Color{255, 255, 255, 255};
}

bool low_contrast(Color foreground, Color background) {
    const int dr = std::abs(static_cast<int>(foreground.r) - static_cast<int>(background.r));
    const int dg = std::abs(static_cast<int>(foreground.g) - static_cast<int>(background.g));
    const int db = std::abs(static_cast<int>(foreground.b) - static_cast<int>(background.b));
    return (dr + dg + db) < 48;
}

std::optional<InputPaintData> build_input_paint_data(const DOM::Element& element, const Layout::RenderObject& node,
                                                     const Layout::Rect& absolute, IGraphicsContext& graphics) {
    const auto* style = node.get_computed_style();
    Layout::Metrics::Insets insets = Layout::Metrics::compute_insets(node);
    Layout::Rect content = {absolute.x + insets.left, absolute.y + insets.top,
                            absolute.width - insets.left - insets.right, absolute.height - insets.top - insets.bottom};
    if (content.width <= 0.0f || content.height <= 0.0f) {
        return std::nullopt;
    }

    TextStyle text_style = Layout::TextStyleUtils::build_text_style(style);
    if (style && style->background.has_value()) {
        const Color background = *style->background;
        if (text_style.color.a == 0 || low_contrast(text_style.color, background)) {
            text_style.color = high_contrast_text(background);
        }
    }
    const bool multiline = is_textarea_element(&element);
    std::string value = input_value(element);
    // A multiline value's newlines are line breaks, not glyphs: handing the whole
    // string to the shaper would ask it for a U+000A glyph it does not have. Only
    // a single-line control measures its own value.
    TextMetrics metrics = multiline ? TextMetrics{} : graphics.measure_text(value, text_style);
    float line_height = metrics.height;
    if (line_height <= 0.0f) {
        line_height = graphics.measure_text(kCaretFallbackGlyph, text_style).height;
    }
    // Layout reserved rows using the UA's computed line-height (StyleDefaults);
    // paint has to advance by the same amount to stay inside the box.
    if (multiline && style && style->line_height > 0.0f) {
        line_height = style->line_height;
    }
    float text_x = content.x;
    // A single-line value centers in its box; multiline text starts at the top.
    float text_y = multiline ? content.y : content.y + std::max(0.0f, (content.height - line_height) * 0.5f);
    if (!is_editable_input_element(&element)) {
        text_style.bold = true;
        text_x = content.x + std::max(0.0f, (content.width - metrics.width) * 0.5f);
    }

    return InputPaintData{
        absolute, content, std::move(text_style), std::move(value), text_x, text_y, line_height, multiline,
    };
}

void paint_input_value(const InputPaintData& data, IGraphicsContext& graphics) {
    if (!data.multiline) {
        if (!data.value.empty()) {
            graphics.draw_text(data.value, data.text_x, data.text_y, data.text_style);
        }
        return;
    }

    float line_y = data.text_y;
    for (const std::string& line : split_lines(data.value)) {
        // Stop once rows would spill past the control; internal scrolling is an
        // M11 follow-up (T-FORM-TEXTAREA-LAYOUT-1).
        if (line_y + data.line_height > data.content.y + data.content.height) {
            return;
        }
        if (!line.empty()) {
            graphics.draw_text(line, data.text_x, line_y, data.text_style);
        }
        line_y += data.line_height;
    }
}

void paint_input_caret(const InputPaintData& data, IGraphicsContext& graphics, size_t caret, float scroll_y,
                       bool repaint_background) {
    caret = Core::Utils::TextEditBuffer::clamp_caret_for(data.value, caret);
    std::string prefix = data.value.substr(0, caret);
    float caret_y = data.text_y;
    if (data.multiline) {
        // The caret sits on the line holding the text before it, indented by that
        // line's own width — so only the trailing partial line measures.
        const auto line_index = static_cast<float>(std::count(prefix.begin(), prefix.end(), '\n'));
        caret_y += line_index * data.line_height;
        if (const size_t line_start = prefix.rfind('\n'); line_start != std::string::npos) {
            prefix.erase(0, line_start + 1);
        }
    }
    float caret_offset = graphics.measure_text(prefix, data.text_style).width;
    float caret_x = data.text_x + caret_offset;
    float max_caret_x = data.content.x + std::max(0.0f, data.content.width - 1.0f);
    if (caret_x > max_caret_x) {
        caret_x = max_caret_x;
    }
    // Keep the caret inside the box until internal scrolling exists (M11).
    float max_caret_y = data.content.y + std::max(0.0f, data.content.height - data.line_height);
    caret_y = std::min(caret_y, max_caret_y);
    Layout::Rect caret_rect{caret_x, caret_y, kCaretWidth, data.line_height};
    graphics.fill_rect(caret_rect, data.text_style.color);
    HB_LOG_DEBUG("[input] paint focused rect=" << data.absolute.x << "," << data.absolute.y << " "
                                               << data.absolute.width << "x" << data.absolute.height
                                               << " content=" << data.content.x << "," << data.content.y << " "
                                               << data.content.width << "x" << data.content.height
                                               << " scroll_y=" << scroll_y << " repaint_bg=" << repaint_background);
}

// Pages that strip the input's native border (border:none) are drawing their
// own control chrome; a synthetic focus ring on top of it fights their design.
bool wants_synthetic_focus_ring(const Css::ComputedStyle* style) {
    if (!style) return true;
    if (!style->border_style.any_paints()) return false;
    const auto& width = style->border_width;
    return width.top > 0.0f || width.right > 0.0f || width.bottom > 0.0f || width.left > 0.0f;
}

void paint_input_focus_ring(const Layout::Rect& absolute, const Css::ComputedStyle* style, IGraphicsContext& graphics) {
    constexpr float kStroke = 1.0f;
    // Follow the control's corner radii so the ring hugs a rounded field instead
    // of showing sharp corners (reuses the rounded-stroke helper the CSS `outline`
    // painter uses; ResolvedCorners of all-zero degrade to a plain rectangle).
    const Layout::PaintUtils::ResolvedCorners corners =
        style ? Layout::PaintUtils::resolve_corners(style->border_radius, absolute.width, absolute.height)
              : Layout::PaintUtils::ResolvedCorners{};
    Layout::PaintUtils::draw_rounded_border_corners(graphics, absolute, corners, kStroke, kFocusRingColor);
}

// Draws a checkmark inside `box` as two stroked segments (axis-aligned fill_rect
// dabs stepped along each segment, since that is the only primitive available).
void draw_checkmark(const Layout::Rect& box, const Color& color, IGraphicsContext& graphics) {
    const float s = std::min(box.width, box.height);
    const float dab = std::max(1.5f, s * 0.13f);
    const auto pt = [&](float fx, float fy) { return Layout::Point{box.x + fx * s, box.y + fy * s}; };
    const auto stroke = [&](Layout::Point p0, Layout::Point p1) {
        const int steps = static_cast<int>(std::max(std::fabs(p1.x - p0.x), std::fabs(p1.y - p0.y))) + 1;
        for (int i = 0; i <= steps; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(steps);
            const float x = p0.x + (p1.x - p0.x) * t;
            const float y = p0.y + (p1.y - p0.y) * t;
            graphics.fill_rect({x - dab * 0.5f, y - dab * 0.5f, dab, dab}, color);
        }
    };
    stroke(pt(0.22f, 0.52f), pt(0.42f, 0.72f));  // short down-stroke
    stroke(pt(0.42f, 0.72f), pt(0.80f, 0.26f));  // long up-stroke
}

// The ring a focused checkbox or radio wears: without it nothing on screen
// says which box the Space key is about to toggle.
void paint_toggle_focus_ring(const Layout::Rect& box, float radius, IGraphicsContext& graphics) {
    const Layout::Rect ring{box.x - 2.0f, box.y - 2.0f, box.width + 4.0f, box.height + 4.0f};
    Layout::PaintUtils::draw_uniform_rounded_border(graphics, ring, radius, 1.0f, kFocusRingColor);
}

// A radio button: a ring, with a dot when it is the chosen one of its group.
// The UA style gives it the same 16px square as a checkbox; should a page's
// CSS make the box larger, the ring keeps that size at the box's left,
// vertically centred, instead of stretching into an ellipse.
void paint_radio_control(const DOM::Element& element, const Layout::RenderObject& node, const Layout::Rect& absolute,
                         IGraphicsContext& graphics, bool repaint_background, bool focused) {
    if (repaint_background) {
        Backdrop backdrop = resolve_backdrop(node, absolute);
        Layout::Rect fill = backdrop.clip ? intersect_rects(absolute, *backdrop.clip) : absolute;
        if (fill.width > 0.0f && fill.height > 0.0f) {
            graphics.fill_rect(fill, backdrop.color);
        }
    }
    constexpr float kRadioSize = 16.0f;
    const float size = std::min({kRadioSize, absolute.width, absolute.height});
    if (size <= 0.0f) {
        return;
    }
    const Layout::Rect circle{absolute.x, absolute.y + (absolute.height - size) * 0.5f, size, size};
    const bool checked = Forms::is_checked(element);
    const Color white{255, 255, 255, 255};
    const Color accent{66, 133, 244, 255};
    const Color border{140, 149, 168, 255};
    Layout::PaintUtils::draw_rounded_fill(graphics, circle, size * 0.5f, checked ? accent : border);
    const Layout::Rect inner{circle.x + 1.0f, circle.y + 1.0f, size - 2.0f, size - 2.0f};
    if (inner.width > 0.0f) {
        Layout::PaintUtils::draw_rounded_fill(graphics, inner, inner.width * 0.5f, white);
    }
    if (checked && size >= 8.0f) {
        const float dot = size * 0.5f;
        const Layout::Rect dot_rect{circle.x + (size - dot) * 0.5f, circle.y + (size - dot) * 0.5f, dot, dot};
        Layout::PaintUtils::draw_rounded_fill(graphics, dot_rect, dot * 0.5f, accent);
    }
    if (focused) {
        paint_toggle_focus_ring(circle, size * 0.5f + 2.0f, graphics);
    }
}

void paint_checkbox_control(const DOM::Element& element, const Layout::RenderObject& node, const Layout::Rect& absolute,
                            const Layout::Point& local_offset, IGraphicsContext& graphics, bool repaint_background,
                            bool focused) {
    if (repaint_background) {
        Backdrop backdrop = resolve_backdrop(node, absolute);
        Layout::Rect fill = backdrop.clip ? intersect_rects(absolute, *backdrop.clip) : absolute;
        if (fill.width > 0.0f && fill.height > 0.0f) {
            graphics.fill_rect(fill, backdrop.color);
        }
        node.paint_self(graphics, local_offset);
    }

    const bool checked = Forms::is_checked(element);
    const Color white{255, 255, 255, 255};
    const Color accent{66, 133, 244, 255};
    const Color border{140, 149, 168, 255};  // unchecked border
    const Color inset_shadow{214, 219, 229, 255};

    // White box in both states; a blue border + blue checkmark indicate checked.
    graphics.fill_rect(absolute, checked ? accent : border);
    Layout::Rect inner{absolute.x + 1.0f, absolute.y + 1.0f, std::max(0.0f, absolute.width - 2.0f),
                       std::max(0.0f, absolute.height - 2.0f)};
    if (inner.width > 0.0f && inner.height > 0.0f) {
        graphics.fill_rect(inner, white);
        // A little depth: a subtle darker edge along the inside bottom.
        if (inner.height >= 3.0f) {
            graphics.fill_rect({inner.x, inner.y + inner.height - 1.0f, inner.width, 1.0f}, inset_shadow);
        }
    }
    if (checked) {
        draw_checkmark(absolute, accent, graphics);
    }
    if (focused) {
        paint_toggle_focus_ring(absolute, 2.0f, graphics);
    }
}

}  // namespace

void paint_input_control(const DOM::Element& element, const Layout::RenderObject& node, const Layout::Rect& absolute,
                         const Layout::Point& local_offset, IGraphicsContext& graphics, bool repaint_background,
                         bool focused, size_t caret, float scroll_y) {
    // A checkbox renders as a box + checkmark, not as a text field (7.2.6).
    if (Forms::is_checkbox(element)) {
        paint_checkbox_control(element, node, absolute, local_offset, graphics, repaint_background, focused);
        return;
    }
    if (Forms::is_radio(element)) {
        paint_radio_control(element, node, absolute, graphics, repaint_background, focused);
        return;
    }
    if (repaint_background) {
        Backdrop backdrop = resolve_backdrop(node, absolute);
        Layout::Rect fill = backdrop.clip ? intersect_rects(absolute, *backdrop.clip) : absolute;
        if (fill.width > 0.0f && fill.height > 0.0f) {
            graphics.fill_rect(fill, backdrop.color);
        }
        node.paint_self(graphics, local_offset);
    }

    auto paint_data = build_input_paint_data(element, node, absolute, graphics);
    if (!paint_data.has_value()) {
        return;
    }

    paint_input_value(*paint_data, graphics);

    if (focused) {
        if (wants_synthetic_focus_ring(node.get_computed_style())) {
            paint_input_focus_ring(absolute, node.get_computed_style(), graphics);
        }
        HB_LOG_DEBUG("[input] draw focused value='" << paint_data->value << "' text_pos=" << paint_data->text_x << ","
                                                    << paint_data->text_y << " line_h=" << paint_data->line_height
                                                    << " color=(" << static_cast<int>(paint_data->text_style.color.r)
                                                    << "," << static_cast<int>(paint_data->text_style.color.g) << ","
                                                    << static_cast<int>(paint_data->text_style.color.b) << ","
                                                    << static_cast<int>(paint_data->text_style.color.a)
                                                    << ") font_size=" << paint_data->text_style.font_size << " content="
                                                    << paint_data->content.x << "," << paint_data->content.y << " "
                                                    << paint_data->content.width << "x" << paint_data->content.height);
        paint_input_caret(*paint_data, graphics, caret, scroll_y, repaint_background);
    }
}

}  // namespace Hummingbird::Engine
