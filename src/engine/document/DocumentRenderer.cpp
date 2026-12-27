#include "engine/document/DocumentRenderer.h"

#include <algorithm>
#include <cstdlib>
#include <sstream>
#include <string>
#include <typeinfo>
#include <vector>

#include "core/dom/Element.h"
#include "core/platform_api/IGraphicsContext.h"
#include "core/utils/Log.h"
#include "core/utils/Timing.h"
#include "engine/document/DocumentInteraction.h"
#include "engine/document/DocumentModel.h"
#include "html/HtmlAttributeNames.h"
#include "layout/RenderObject.h"
#include "layout/debug/LayoutInvariants.h"
#include "layout/geometry/PositioningUtils.h"

namespace Hummingbird::Engine {

namespace {
bool relayout_debug_enabled() {
    static const bool enabled = std::getenv("HB_DEBUG_LAYOUT_STATE") != nullptr;
    return enabled;
}

float compute_max_subtree_bottom(const Layout::RenderObject& node, float parent_abs_y) {
    const auto& rect = node.get_rect();
    float abs_y = parent_abs_y + rect.y;
    float max_bottom = abs_y + rect.height;
    for (const auto& child : node.get_children()) {
        max_bottom = std::max(max_bottom, compute_max_subtree_bottom(*child, abs_y));
    }
    return max_bottom;
}

// The render object's own class, which is the thing a layout-cost investigation
// is actually looking for. Tag and class name identify the box on the PAGE;
// they say nothing about which construct is laying it out, and the construct is
// what multiplies. Two rounds of T-PERF-LAYOUT-CALL-MULTIPLIER-1 were spent
// inferring that from class names and both inferred wrong.
std::string describe_layout_type(const Layout::RenderObject& box) {
    std::string name = typeid(box).name();
    const size_t last = name.rfind("::");
    if (last != std::string::npos) name = name.substr(last + 2);
    return name;
}

std::string describe_layout_box(const Layout::RenderObject& box) {
    const auto* element = dynamic_cast<const DOM::Element*>(box.get_dom_node());
    if (!element) return "<anon:" + describe_layout_type(box) + ">";
    std::string text = "<" + std::string(element->get_tag_name()) + ">";
    if (const auto* classes = element->find_attribute(Hummingbird::Html::AttributeNames::Class);
        classes && !classes->empty()) {
        std::string first(*classes);
        const size_t space = first.find(' ');
        if (space != std::string::npos) first = first.substr(0, space);
        text += "." + first;
    }
    return text;
}

float compute_content_height(const Layout::RenderObject& root) {
    const auto& root_rect = root.get_rect();
    float max_bottom = compute_max_subtree_bottom(root, 0.0f);
    return std::max(0.0f, max_bottom - root_rect.y);
}
}  // namespace

DocumentRenderer::DocumentRenderer(DocumentModel& model, DocumentInteraction& interaction)
    : model_(model), interaction_(interaction) {}

void DocumentRenderer::reset() {
    content_height_ = 0.0f;
    painter_.invalidate_display_list();
}

void DocumentRenderer::invalidate_display_list() {
    painter_.invalidate_display_list();
}

namespace {
size_t count_boxes(const Layout::RenderObject& box) {
    size_t total = 1;
    for (const auto& child : box.get_children()) {
        if (child) total += count_boxes(*child);
    }
    return total;
}

// The boxes laid out most often in the pass that just ran, and their ancestry.
//
// An average of 17.6 layouts per box says something is wrong and not WHICH
// construct — and every investigation this milestone that stopped at the
// aggregate cost another browsing round. The chain is here for the same reason
// the inspector grew one: a box laid out three hundred times is usually being
// re-measured BY an ancestor, so the ancestor is the answer.
void report_layout_hotspots(const Layout::RenderObject& root) {
    std::vector<const Layout::RenderObject*> boxes;
    const auto gather = [&boxes](const Layout::RenderObject& box, auto&& self) -> void {
        boxes.push_back(&box);
        for (const auto& child : box.get_children()) {
            if (child) self(*child, self);
        }
    };
    gather(root, gather);
    std::sort(boxes.begin(), boxes.end(),
              [](const auto* a, const auto* b) { return a->layout_calls_this_pass() > b->layout_calls_this_pass(); });

    const size_t shown = std::min<size_t>(5, boxes.size());
    for (size_t i = 0; i < shown; ++i) {
        const auto* box = boxes[i];
        if (box->layout_calls_this_pass() <= 1) break;
        std::ostringstream line;
        line << "[perf] hotspot calls=" << box->layout_calls_this_pass() << " " << describe_layout_box(*box) << "["
             << describe_layout_type(*box) << "]";
        int depth = 0;
        for (const auto* ancestor = box->get_parent(); ancestor && depth < 6;
             ancestor = ancestor->get_parent(), ++depth) {
            line << " < " << describe_layout_box(*ancestor) << "[" << describe_layout_type(*ancestor) << "]{"
                 << ancestor->layout_calls_this_pass() << "}";
        }
        HB_LOG_INFO(line.str());
    }
    for (auto* box : boxes) {
        const_cast<Layout::RenderObject*>(box)->clear_layout_calls();
    }
}
}  // namespace

void DocumentRenderer::relayout(IGraphicsContext& graphics, const Layout::Rect& viewport) {
    auto* render_tree = model_.render_tree();
    if (!render_tree) return;

    painter_.invalidate_display_list();

    const auto layout_start = Core::Clock::now();
    Layout::RenderObject::reset_layout_call_count();
    // The viewport IS the root's containing block, so it is also what a
    // percentage on the root element resolves against. Unstated, `padding: 5%`
    // on `<body>` came to nothing.
    // The initial containing block is the viewport, and it is definite on BOTH
    // axes — which is why `html { height: 100% }` means the window. Stated
    // explicitly: a percentage height resolves only against a basis someone
    // supplied, and the root is the one box whose basis has no parent to come
    // from (story 10.4.2).
    render_tree->layout(graphics, {viewport, Layout::SizeConstraint::Definite, viewport.width, viewport.height});
    Layout::Positioning::apply_positioning(*render_tree, graphics, viewport);
    const auto layout_end = Core::Clock::now();
    content_height_ = compute_content_height(*render_tree);
    // `calls` against `boxes` is the first question to ask of a slow layout, and
    // the one a millisecond figure cannot answer. Each box being laid out a
    // small constant number of times is the design — shrink-to-fit measures then
    // lays out again, intrinsic sizing asks for min- and max-content — but the
    // multiple must not grow with depth. It did once, and doubled per nesting
    // level until one fixture went from 0.033ms to 29ms.
    //
    // lemonde.fr: ~2000ms over ~15000 nodes is ~136us a box, which is far more
    // than a box's work. Either the multiple is wrong or the per-call cost is,
    // and this line says which without guessing.
    const uint64_t calls = Layout::RenderObject::layout_call_count();
    const size_t boxes = count_boxes(*render_tree);
    HB_LOG_INFO("[perf] layout ms=" << Core::duration_ms(layout_start, layout_end) << " viewport=" << viewport.width
                                    << "x" << viewport.height << " boxes=" << boxes << " layout_calls=" << calls
                                    << " calls_per_box=" << (boxes ? static_cast<double>(calls) / boxes : 0.0));
    // Tree-wide invariants over the page that was actually laid out, not over
    // a fixture someone authored (HB_DEBUG_LAYOUT_INVARIANTS). Off by default
    // and a single cached env read when off. This is the half the test suite
    // cannot do: every layout defect this milestone found was on a page nobody
    // had written a fixture for.
    if (relayout_debug_enabled()) {
        report_layout_hotspots(*render_tree);
    }
    Layout::Invariants::log_violations_if_enabled(*render_tree, viewport);
    if (relayout_debug_enabled()) {
        const auto& root = render_tree->get_rect();
        HB_LOG_INFO("[layout-debug] relayout root_rect=(" << root.x << "," << root.y << "," << root.width << ","
                                                          << root.height << ") content_h=" << content_height_);
    }
}

void DocumentRenderer::paint(IGraphicsContext& graphics, const PaintContext& context) {
    if (!model_.render_tree()) return;

    const auto paint_start = Core::Clock::now();
    painter_.paint(model_.render_tree(), graphics, context.viewport, context.debug_outlines,
                   interaction_.input_controller());
    const auto paint_end = Core::Clock::now();
    static int paint_log_counter = 0;
    if (++paint_log_counter % 5 == 0) {
        HB_LOG_DEBUG("[perf] paint ms=" << Core::duration_ms(paint_start, paint_end)
                                        << " scroll_y=" << context.scroll_y);
    }
}

void DocumentRenderer::paint_controls(IGraphicsContext& graphics, const PaintContext& context,
                                      bool repaint_background) {
    auto* render_tree = model_.render_tree();
    if (!render_tree) return;

    graphics.set_viewport(context.viewport);
    interaction_.paint_controls(render_tree, graphics, context.viewport, context.scroll_y, repaint_background);
}

}  // namespace Hummingbird::Engine
