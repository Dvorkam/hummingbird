#include "layout/debug/LayoutInvariants.h"

#include <cstdlib>
#include <sstream>

#include "core/dom/Element.h"
#include "core/utils/Log.h"
#include "layout/geometry/PositioningUtils.h"
#include "layout/table/RenderTable.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Layout::Invariants {

namespace {

// Enough to find the box in the markup without dumping the tree.
const char* position_name(const Css::ComputedStyle* style) {
    if (!style) return "static";
    switch (style->position) {
        case Css::ComputedStyle::Position::Relative: return "relative";
        case Css::ComputedStyle::Position::Absolute: return "absolute";
        case Css::ComputedStyle::Position::Fixed: return "fixed";
        case Css::ComputedStyle::Position::Sticky: return "sticky";
        default: return "static";
    }
}

std::string describe_box(const RenderObject& box) {
    std::ostringstream out;
    const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(box.get_dom_node());
    out << "<" << (element ? std::string(element->get_tag_name()) : std::string("anonymous")) << ">";
    if (element) {
        if (const auto* id = element->find_attribute("id")) {
            out << " id='" << *id << "'";
        }
        if (const auto* classes = element->find_attribute("class")) {
            out << " class='" << *classes << "'";
        }
    }
    out << " position=" << position_name(box.get_computed_style());
    return out.str();
}

bool has_explicit_width(const RenderObject& box) {
    const auto* style = box.get_computed_style();
    return style && style->width.has_value();
}

// A scrolling ancestor makes overflow reachable, so a wide box inside one is
// doing what the author asked rather than ballooning.
bool inside_scroll_container(const std::vector<const RenderObject*>& ancestors) {
    for (const auto* ancestor : ancestors) {
        if (ancestor->is_scroll_container()) {
            return true;
        }
    }
    return false;
}

void visit(const RenderObject& box, const Rect& viewport, const Rect& document, const InvariantOptions& options,
           std::vector<const RenderObject*>& ancestors, float absolute_y, bool ancestor_displaced,
           bool inside_out_of_flow, std::vector<InvariantViolation>& violations) {
    const Rect& rect = box.get_rect();

    // A displaced box carries its whole subtree with it, and the displacement
    // has ONE cause. Reporting every descendant turns a single defect into a
    // wall of identical lines and buries the box that actually moved, so only
    // the outermost violator is reported.
    //
    // Widths are deliberately NOT suppressed this way: the reddit footer had a
    // correctly-sized `.col` at 52px containing a `<ul>` and `<li>` at 100000,
    // so there the violator was the DESCENDANT. Suppressing by depth would have
    // hidden exactly the bug this net exists to catch.
    // OUT-OF-FLOW boxes are exempt, and the distinction is the whole invariant:
    // an absolutely positioned box is placed exactly where the author asked, and
    // `position: absolute; top: -9999px` is the standard way to hide content
    // from sight while keeping it for screen readers. An IN-FLOW box is placed
    // by the flow, so one that lands thousands of pixels above the origin is a
    // layout failure — and all four boxes that motivated this check were
    // `position: relative`, which keeps its flow space.
    //
    // Without this the check fired 167 times on one novinky.cz load, every one
    // of them a correctly-placed `#accessibility-*` heading. A net that flags
    // correct layout does not get trusted, and an untrusted net gets deleted.
    // The exemption propagates into the subtree: everything inside an
    // off-screen box was carried there by the author's choice, not by the flow.
    // Only the box itself was exempt at first, and the check still fired on the
    // anonymous TEXT box inside a hidden `<h6>` — one line of noise per hidden
    // heading, which is most of them.
    const bool out_of_flow = inside_out_of_flow || Positioning::is_out_of_flow(box.get_computed_style());
    bool displaced = ancestor_displaced;
    if (options.check_above_document_origin && !ancestors.empty() && !ancestor_displaced && !out_of_flow) {
        // See the header: the tolerance is a viewport height, and it encodes
        // "a negative offset larger than the screen is never a technique".
        if (absolute_y < -viewport.height) {
            std::ostringstream detail;
            detail << "starts " << -absolute_y << "px above the document origin, which is more than one "
                   << viewport.height << "px viewport — that content cannot be scrolled to";
            violations.push_back({"box above document origin", describe_box(box), detail.str()});
            displaced = true;
        }
    }

    if (options.check_wider_than_document && !ancestors.empty() && document.width > 0.0f) {
        if (rect.width > document.width && !has_explicit_width(box) && !inside_scroll_container(ancestors)) {
            std::ostringstream detail;
            detail << "is " << rect.width << "px wide in a " << document.width
                   << "px document, with no explicit width and no scrolling ancestor";
            violations.push_back({"box wider than the document", describe_box(box), detail.str()});
        }
    }

    ancestors.push_back(&box);
    for (const auto& child : box.get_children()) {
        if (!child) continue;
        visit(*child, viewport, document, options, ancestors, absolute_y + child->get_rect().y, displaced,
              out_of_flow, violations);
    }
    ancestors.pop_back();
}

}  // namespace

std::vector<InvariantViolation> check_layout_invariants(const RenderObject& root, const Rect& viewport,
                                                        const InvariantOptions& options) {
    std::vector<InvariantViolation> violations;
    std::vector<const RenderObject*> ancestors;
    const Rect document{0.0f, 0.0f, viewport.width, root.get_rect().height};
    visit(root, viewport, document, options, ancestors, root.get_rect().y, false, false, violations);
    return violations;
}

std::string describe(const std::vector<InvariantViolation>& violations) {
    if (violations.empty()) {
        return "no layout invariant violations";
    }
    std::ostringstream out;
    out << violations.size() << " layout invariant violation(s):";
    for (const auto& violation : violations) {
        out << "\n  [" << violation.invariant << "] " << violation.box << " " << violation.detail;
    }
    return out.str();
}

bool invariant_logging_enabled() {
    static const bool enabled = std::getenv("HB_DEBUG_LAYOUT_INVARIANTS") != nullptr;
    return enabled;
}

void log_violations_if_enabled(const RenderObject& root, const Rect& viewport) {
    if (!invariant_logging_enabled()) {
        return;
    }
    const auto violations = check_layout_invariants(root, viewport);
    if (violations.empty()) {
        return;
    }
    // INFO, not WARN: this is a diagnostic someone opted into, and the default
    // log is already 87% gap notices (T-LOG-COMPAT-GAP-LEVEL-1). One line per
    // violation so the box is greppable.
    for (const auto& violation : violations) {
        HB_LOG_INFO("[layout-invariant] " << violation.invariant << ": " << violation.box << " " << violation.detail);
    }
}

}  // namespace Hummingbird::Layout::Invariants
