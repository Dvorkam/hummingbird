#include "layout/debug/LayoutInvariants.h"

#include <cstdlib>
#include <functional>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "core/dom/Element.h"
#include "core/utils/Log.h"
#include "layout/geometry/PositioningUtils.h"
#include "layout/geometry/metrics/IntrinsicProbe.h"
#include "layout/replaced/RenderImage.h"
#include "layout/replaced/RenderSvg.h"
#include "layout/table/RenderTable.h"
#include "style/types/ComputedStyle.h"
#include "style/types/ComputedStyleNames.h"

namespace Hummingbird::Layout::Invariants {

namespace {

// Enough to find the box in the markup without dumping the tree.
const char* position_name(const Css::ComputedStyle* style) {
    if (!style) return "static";
    switch (style->position) {
        case Css::ComputedStyle::Position::Relative:
            return "relative";
        case Css::ComputedStyle::Position::Absolute:
            return "absolute";
        case Css::ComputedStyle::Position::Fixed:
            return "fixed";
        case Css::ComputedStyle::Position::Sticky:
            return "sticky";
        default:
            return "static";
    }
}

// What to call a box with no element of its own: a generated box names its
// pseudo-element, so a violation on `.wrap::before` does not read as some
// anonymous box nobody can find in the markup.
std::string unnamed_box_label(const RenderObject& box, const char* fallback) {
    switch (box.generated_box()) {
        case RenderObject::GeneratedBox::Before:
            return "::before";
        case RenderObject::GeneratedBox::After:
            return "::after";
        case RenderObject::GeneratedBox::BeforeText:
            return "::before text";
        case RenderObject::GeneratedBox::AfterText:
            return "::after text";
        case RenderObject::GeneratedBox::None:
        default:
            return fallback;
    }
}

std::string describe_box(const RenderObject& box) {
    std::ostringstream out;
    const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(box.get_dom_node());
    out << "<" << (element ? std::string(element->get_tag_name()) : unnamed_box_label(box, "anonymous")) << ">";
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

// The path from the document down to the box, with each ancestor's width. A
// balloon is a RELATIONSHIP — the first ancestor that is already too wide is
// the one that broke, and the class name alone does not say which that is.
// Two attempts to rebuild the Wikipedia infobox from its class names failed to
// reproduce anything, which is what this exists to stop.
std::string describe_chain(const std::vector<const RenderObject*>& ancestors) {
    std::ostringstream out;
    for (const auto* ancestor : ancestors) {
        const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(ancestor->get_dom_node());
        if (!element) continue;
        out << " > " << element->get_tag_name();
        // The id matters as much as the class: an element identified only by id
        // was anonymous in the chain, which is exactly the identity a fixture
        // needs to anchor to.
        if (const auto* id = element->find_attribute("id")) {
            out << "#" << *id;
        }
        if (const auto* classes = element->find_attribute("class")) {
            std::string first(*classes);
            const size_t space = first.find(' ');
            if (space != std::string::npos) first = first.substr(0, space);
            out << "." << first;
        }
        out << "[" << ancestor->get_rect().width << "]";
    }
    return out.str();
}

// A CAPTURE of the failing subtree: the declarations that decide geometry, for
// the violating box, its ancestors and its descendants. Enough to rebuild the
// case as a fixture without owning the page.
//
// This exists because reconstructing from class names does not work. Three
// hand-built fixtures for the Wikipedia infobox all laid out correctly, and
// three did for the navbox before it. Guessing what a page has is the slow
// path; reading it is the fast one.
std::string style_digest(const RenderObject& box) {
    const auto* style = box.get_computed_style();
    if (!style) return " (no style)";
    std::ostringstream out;
    const auto length = [](const std::optional<Css::ComputedStyle::LengthValue>& value) {
        if (!value) return std::string("auto");
        std::ostringstream os;
        if (value->has_percent)
            os << value->percent << "%";
        else
            os << value->px << "px";
        return os.str();
    };
    out << " display=" << Css::Names::display(style->display) << " position=" << Css::Names::position(style->position)
        << " overflow=" << Css::Names::overflow(style->overflow_x) << "/" << Css::Names::overflow(style->overflow_y)
        << " width=" << length(style->width) << " min-w=" << length(style->min_width)
        << " max-w=" << length(style->max_width) << " height=" << length(style->height) << " box-sizing="
        << (style->box_sizing == Css::ComputedStyle::BoxSizing::BorderBox ? "border-box" : "content-box")
        << " float=" << static_cast<int>(style->float_type) << " pad=(" << style->padding.top << ","
        << style->padding.right << "," << style->padding.bottom << "," << style->padding.left << ")"
        << " bord=(" << style->border_width.top << "," << style->border_width.right << "," << style->border_width.bottom
        << "," << style->border_width.left << ")"
        << " marg=(" << style->margin.top << "," << style->margin.right << "," << style->margin.bottom << ","
        << style->margin.left << ")";
    // The flex facts, for the same reason the inspector line now carries them:
    // a capture exists so a fixture can be rebuilt from it, and a fixture
    // rebuilt without `flex-direction` is a different layout. Reconstructing the
    // lemonde.fr badge needed a five-way sweep over the directions this digest
    // did not print (T-DIAG-FLEX-PROPERTIES-1).
    if (style->display == Css::ComputedStyle::Display::Flex ||
        style->display == Css::ComputedStyle::Display::InlineFlex) {
        out << " flex-flow=" << Css::Names::flex_direction(style->flex_direction) << "/"
            << Css::Names::flex_wrap(style->flex_wrap)
            << " justify=" << Css::Names::justify_content(style->justify_content)
            << " align-items=" << Css::Names::align_items(style->align_items) << " gap=" << style->row_gap << "/"
            << style->column_gap;
    }
    // All THREE components. A capture exists so a fixture can be rebuilt from
    // it, and `flex: 0 1 auto` and `flex: 0 1 20px` lay out differently — the
    // basis is the item's whole starting size, so omitting it left the one
    // number a reader most needs to reproduce the case. The interactive
    // inspector already printed all three; this had drifted from it.
    out << " flex=" << style->flex_grow << " " << style->flex_shrink << " "
        << (style->flex_basis ? length(style->flex_basis) : std::string("auto"));
    return out.str();
}

void capture_subtree(const RenderObject& box, int depth, int max_depth, int& budget) {
    if (budget <= 0 || depth > max_depth) return;
    --budget;
    std::ostringstream line;
    line << "[layout-capture] " << std::string(static_cast<size_t>(depth) * 2, ' ');
    const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(box.get_dom_node());
    line << "<" << (element ? std::string(element->get_tag_name()) : unnamed_box_label(box, "#anon")) << ">";
    if (element) {
        if (const auto* id = element->find_attribute("id")) line << " id='" << *id << "'";
        if (const auto* classes = element->find_attribute("class")) line << " class='" << *classes << "'";
    }
    const Rect& rect = box.get_rect();
    line << " rect=(" << rect.x << "," << rect.y << " " << rect.width << "x" << rect.height << ")" << style_digest(box);
    HB_LOG_INFO(line.str());
    for (const auto& child : box.get_children()) {
        if (child) capture_subtree(*child, depth + 1, max_depth, budget);
    }
}

// Names the skip outstanding on a box, for the violation detail.
const char* skip_name(RenderObject::SkippedPass which) {
    switch (which) {
        case RenderObject::SkippedPass::AtomicInlineTidyUp:
            return "atomic-inline tidy-up";
        case RenderObject::SkippedPass::FlexRowFinal:
            return "flex row final pass";
        case RenderObject::SkippedPass::FlexColumnFinal:
            return "flex column final pass";
        case RenderObject::SkippedPass::None:
            break;
    }
    return nullptr;
}

// The skip that abandoned this box, looking UP the chain as well as at the box
// itself. A skipped pass leaves a whole subtree unvisited, so the box wearing
// the symptom is usually not the one the decision was made about.
//
// The ancestor is NAMED, not just counted. "skipped pass on an ancestor" says a
// skip is outstanding somewhere above and leaves the reader to guess which of a
// ten-deep chain it was — and the guess is the expensive part: the tag is a
// LEAD, because an ancestor that skipped legitimately can sit above a box that
// ballooned for an unrelated reason. Naming the box, its width and its distance
// up the chain is what lets a reader check that in one step instead of
// reasoning about the whole chain (T-LAYOUT-FLEX-COLUMN-SKIP-BALLOON-1).
std::string describe_outstanding_skip(const RenderObject& box, const std::vector<const RenderObject*>& ancestors) {
    if (const char* own = skip_name(box.skipped_pass())) {
        return std::string(", skipped pass on this box: ") + own;
    }
    int up = 1;
    for (auto it = ancestors.rbegin(); it != ancestors.rend(); ++it, ++up) {
        if (const char* inherited = skip_name((*it)->skipped_pass())) {
            std::ostringstream out;
            out << ", skipped pass " << up << " level(s) up on " << describe_box(**it) << " [width "
                << (*it)->get_rect().width << "]: " << inherited;
            return out.str();
        }
    }
    return {};
}

bool has_explicit_width(const RenderObject& box) {
    const auto* style = box.get_computed_style();
    return style && style->width.has_value();
}

// Does this box hold a resource that is meant to paint pixels?
//
// Asked of the two replaced kinds directly rather than through a virtual, so
// the checker stays a pure observer of the layout tree: adding a
// `has_visible_content()` to RenderObject would put a diagnostic's question
// into the interface every render object implements.
//
// `RenderImage` names its image (T-RESOURCE-REF-1) and the ref being valid
// means the resource store handed it one. `RenderSvg` owns its bitmap. Neither
// answer needs a graphics context, which matters: this runs where there is no
// resolver to ask.
bool holds_decoded_content(const RenderObject& box) {
    if (const auto* image = dynamic_cast<const RenderImage*>(&box)) {
        return image->image().valid();
    }
    if (const auto* svg = dynamic_cast<const RenderSvg*>(&box)) {
        return svg->image() != nullptr;
    }
    return false;
}

// An author may legitimately ask for nothing: `width: 0` is a real way to hide
// a tracking pixel or collapse a slot. The invariant is about a box that was
// given content and got no room WITHOUT being asked to have none.
bool asked_for_zero(const Css::ComputedStyle* style) {
    const auto is_zero = [](const std::optional<Css::ComputedStyle::LengthValue>& value) {
        return value.has_value() && !value->has_percent && value->px <= 0.0f;
    };
    if (!style) return false;
    return is_zero(style->width) || is_zero(style->height) || is_zero(style->max_width) || is_zero(style->max_height);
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
           std::vector<const RenderObject*>& ancestors, float absolute_x, float absolute_y, bool ancestor_displaced,
           float origin_x, float origin_y, std::vector<InvariantViolation>& violations) {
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
    // The displacement is measured against the nearest POSITIONING ORIGIN — the
    // document, or the nearest out-of-flow ancestor — rather than against the
    // document origin. Three things fall out of that, and all three are needed:
    //
    //  * An out-of-flow box is placed exactly where the author asked, so it is
    //    exempt: `position: absolute; top: -9999px` is the standard way to hide
    //    content from sight while keeping it for screen readers. Checking it
    //    fired 167 times on one novinky.cz load, every one correct layout.
    //  * Its DESCENDANTS are measured from it, so the text inside a hidden
    //    `<h6>` sits at offset 0 and stays quiet — but a descendant genuinely
    //    displaced within that subtree is still caught.
    //  * A blanket subtree exemption would have been the easy version and is
    //    wrong: one absolutely positioned wrapper high in a portal page would
    //    switch the check off for almost the whole document. It did exactly
    //    that, and was caught by an inspector line showing a `position: relative`
    //    box at y = -5433 that this checker had reported nothing about.
    const bool out_of_flow = Positioning::is_out_of_flow(box.get_computed_style());
    const float next_origin = out_of_flow ? absolute_y : origin_y;
    const float next_origin_x = out_of_flow ? absolute_x : origin_x;
    bool displaced = ancestor_displaced;
    if (options.check_above_document_origin && !ancestors.empty() && !ancestor_displaced && !out_of_flow) {
        // See the header: the tolerance is a viewport height, and it encodes
        // "a negative offset larger than the screen is never a technique".
        const float above = absolute_y - origin_y;
        if (above < -viewport.height) {
            std::ostringstream detail;
            detail << "starts " << -above << "px above its positioning origin, which is more than one "
                   << viewport.height << "px viewport — that content cannot be scrolled to";
            violations.push_back({"box above document origin", describe_box(box), detail.str(), &box});
            displaced = true;
        }
    }

    // Left of the document origin, for the same reason as above the origin:
    // scrollable overflow does not extend in the negative direction, so that
    // content is unreachable. Missing until 2026-08-19, when a user reported
    // the Wikipedia LA page "exploding LEFTWARD" — a 100238px box floated right
    // in a 960px container lands at x = -99246, and the checker had nothing to
    // say about it because it only ever looked at y.
    if (options.check_left_of_document_origin && !ancestors.empty() && !ancestor_displaced && !out_of_flow) {
        const float leftward = absolute_x - origin_x;
        if (leftward < -viewport.width) {
            std::ostringstream detail;
            detail << "starts " << -leftward << "px left of the document origin, which is more than one "
                   << viewport.width
                   << "px viewport — that content cannot be scrolled to; chain:" << describe_chain(ancestors);
            violations.push_back({"box left of document origin", describe_box(box), detail.str(), &box});
            displaced = true;
        }
    }

    if (options.check_wider_than_document && !ancestors.empty() && document.width > 0.0f) {
        // A few pixels over is ordinary: a negative margin for a full-bleed
        // gutter makes a viewport-width block a couple of pixels wider, and
        // sub-pixel rounding adds fractions. A BALLOON is orders of magnitude —
        // the real ones were 2000px, 22129px, 99969px, 100238px — so a small
        // absolute slack loses nothing and stops the check crying over a 2px
        // gutter, which it did the first time it was pointed at one.
        constexpr float kWidthSlack = 8.0f;
        if (rect.width > document.width + kWidthSlack && !has_explicit_width(box) &&
            !inside_scroll_container(ancestors)) {
            std::ostringstream detail;
            detail << "is " << rect.width << "px wide in a " << document.width
                   << "px document, with no explicit width and no scrolling ancestor";
            // Name the cause when the number gives it away. A rect at exactly
            // the intrinsic probe was not merely mis-sized, it was MEASURED and
            // never laid out again, which is a different bug with a different
            // fix — and 619 identical lines saying only "wider than the
            // document" do not distinguish the two.
            // A BAND around the probe, not everything above it. The probe
            // arrives either whole or reduced by a box's own insets, so a
            // little below it still means the probe — but a box far ABOVE it is
            // just enormous, and claiming it was measured and forgotten would
            // send a reader after the wrong bug. Nothing legitimate lands on
            // the probe from above, so the upper slack is tiny; the lower slack
            // covers plausible insets (the old.reddit case was 99969px, the
            // probe less 31px of ancestor padding).
            constexpr float kProbeSlackAbove = 1.0f;
            constexpr float kProbeSlackBelow = 2000.0f;
            if (rect.width <= Metrics::kIntrinsicProbeWidth + kProbeSlackAbove &&
                rect.width >= Metrics::kIntrinsicProbeWidth - kProbeSlackBelow) {
                detail << ", and that width is the intrinsic measurement probe (or the probe less this box's insets): "
                          "this box was measured and never laid out again";
            }
            detail << describe_outstanding_skip(box, ancestors) << "; chain:" << describe_chain(ancestors);
            violations.push_back({"box wider than the document", describe_box(box), detail.str(), &box});
        }
    }

    // Collapse, not balloon — see the header. Deliberately NOT suppressed by
    // `displaced`: a page whose every image is zero-sized has one cause, but it
    // is the COUNT that says so, and reporting only the first would hide the
    // difference between "one broken image" and "the whole page".
    if (options.check_zero_area_replaced && holds_decoded_content(box) && (rect.width <= 0.0f || rect.height <= 0.0f) &&
        !asked_for_zero(box.get_computed_style())) {
        std::ostringstream detail;
        detail << "holds a decoded image but laid out to " << rect.width << "x" << rect.height
               << ", with no zero width or height asked for; chain:" << describe_chain(ancestors);
        violations.push_back(
            {"replaced element with content laid out to zero area", describe_box(box), detail.str(), &box});
    }

    ancestors.push_back(&box);
    for (const auto& child : box.get_children()) {
        if (!child) continue;
        visit(*child, viewport, document, options, ancestors, absolute_x + child->get_rect().x,
              absolute_y + child->get_rect().y, displaced, next_origin_x, next_origin, violations);
    }
    ancestors.pop_back();
}

}  // namespace

std::vector<InvariantViolation> check_layout_invariants(const RenderObject& root, const Rect& viewport,
                                                        const InvariantOptions& options) {
    std::vector<InvariantViolation> violations;
    std::vector<const RenderObject*> ancestors;
    const Rect document{0.0f, 0.0f, viewport.width, root.get_rect().height};
    visit(root, viewport, document, options, ancestors, root.get_rect().x, root.get_rect().y, false, 0.0f, 0.0f,
          violations);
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

const InvariantViolation* select_violation_to_capture(const std::vector<InvariantViolation>& violations,
                                                      std::string_view filter) {
    if (violations.empty()) {
        return nullptr;
    }
    if (filter.empty()) {
        return &violations.front();
    }
    for (const auto& violation : violations) {
        if (violation.invariant.find(filter) != std::string::npos) {
            return &violation;
        }
    }
    return nullptr;
}

bool invariant_logging_enabled() {
    static const bool enabled = std::getenv("HB_DEBUG_LAYOUT_INVARIANTS") != nullptr;
    return enabled;
}

// Capture is separate from reporting, and fires ONCE per process. A violating
// page produces hundreds of violations per layout and dozens of layouts per
// load; dumping every time is how a diagnostic becomes the reason the page is
// slow. One capture is all a fixture needs.
bool capture_enabled() {
    static const bool enabled = std::getenv("HB_DEBUG_LAYOUT_CAPTURE") != nullptr;
    return enabled;
}

// WHICH violation to capture, as a substring of the invariant name. Empty (or
// `1`) keeps the original behaviour of taking whichever violation came first.
//
// Firing on the first one is only useful when a page has one kind of defect. A
// seznam.cz load reports four zero-area `<svg>`s before it reports the 24982px
// tag, so a capture aimed at the balloon spent its single shot on an unrelated
// image and the browse it cost bought nothing
// (T-LAYOUT-FLEX-COLUMN-SKIP-BALLOON-1). The names are stable strings the
// checks already carry, so `HB_DEBUG_LAYOUT_CAPTURE=wider` is enough to aim it.
const std::string& capture_filter() {
    static const std::string filter = [] {
        const char* value = std::getenv("HB_DEBUG_LAYOUT_CAPTURE");
        if (!value) return std::string{};
        std::string text(value);
        return text == "1" ? std::string{} : text;
    }();
    return filter;
}

void capture_first_violation(const RenderObject& root, const Rect& viewport,
                             const std::vector<InvariantViolation>& violations) {
    static bool captured = false;
    if (captured || violations.empty()) return;

    // No match is not a miss to report — this layout simply holds none of the
    // kind being hunted, and a later one may. Returning without setting
    // `captured` is what saves the single shot for it.
    const InvariantViolation* chosen = select_violation_to_capture(violations, capture_filter());
    if (!chosen) return;
    captured = true;

    HB_LOG_INFO("[layout-capture] ==== violation: " << chosen->invariant << " on " << chosen->box << " ====");
    HB_LOG_INFO("[layout-capture] " << chosen->detail);

    // Walk to the violating box, printing the full style of every ancestor on
    // the way: the fixture needs the chain that produced the geometry, not just
    // the box that ended up wrong.
    //
    // Matched by IDENTITY, not by description. A page's cards come from one
    // template, so `<div> class='ds-card__title' position=static` names dozens
    // of boxes and the walk stopped at whichever came first — dumping a
    // correctly-sized twin and spending the one shot on it. The description is
    // for a reader; the pointer is what says WHICH.
    const RenderObject* target = nullptr;
    const RenderObject* parent = nullptr;
    std::vector<const RenderObject*> path;
    std::function<bool(const RenderObject&)> find = [&](const RenderObject& box) {
        path.push_back(&box);
        if (&box == chosen->node && !target) {
            target = &box;
            return true;
        }
        for (const auto& child : box.get_children()) {
            if (child && find(*child)) {
                if (!parent) parent = &box;
                return true;
            }
        }
        path.pop_back();
        return false;
    };
    find(root);

    HB_LOG_INFO("[layout-capture] --- ancestors ---");
    for (const auto* ancestor : path) {
        int one = 1;
        capture_subtree(*ancestor, 0, 0, one);
    }
    // The SIBLINGS, one line each. A box's width is decided by the formatting
    // context it shares with them — a flex line distributes free space across
    // the whole line, and an anonymous box wrapping the inline run next door
    // never appears in the ancestor chain because it has no element to name
    // (`describe_chain` skips those). The failing box alone cannot show either.
    if (parent) {
        HB_LOG_INFO("[layout-capture] --- siblings (parent's children) ---");
        int budget = 20;
        for (const auto& child : parent->get_children()) {
            if (child) capture_subtree(*child, 0, 0, budget);
        }
    }
    if (target) {
        HB_LOG_INFO("[layout-capture] --- failing subtree (depth<=4, 60 boxes) ---");
        int budget = 60;
        capture_subtree(*target, 0, 4, budget);
    }
    HB_LOG_INFO("[layout-capture] ==== end ====");
}

namespace {
// `HB_DEBUG_LAYOUT_DUMP=<text>`: print the boxes of every element whose class
// or id contains <text>, with the declarations that decide geometry, their
// parent and their subtree. A capture that needs no violation.
//
// The invariant capture answers "what is this broken box"; nothing answered
// "what did the engine compute for THAT element" on a page that violates
// nothing, and the inspector only works under a mouse. The question that asked
// for it: is seznam's `.f_ix` tag an inline-block with a margin, or something
// else (T-LAYOUT-ATOMIC-INLINE-MARGIN-1)? Reading the stylesheet answers what
// was WRITTEN; this prints what was COMPUTED and where the box ended up.
//
// Printed on every layout that holds a match (a page lays out before and after
// its stylesheets arrive, and only the last dump is the page as shown), capped
// per layout so a class shared by a hundred cards cannot flood the log.
const std::string& dump_filter() {
    static const std::string filter = [] {
        const char* value = std::getenv("HB_DEBUG_LAYOUT_DUMP");
        return value ? std::string(value) : std::string{};
    }();
    return filter;
}

bool matches_dump_filter(const RenderObject& box) {
    const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(box.get_dom_node());
    if (!element) return false;
    for (const char* name : {"class", "id"}) {
        const auto* value = element->find_attribute(name);
        if (value && value->find(dump_filter()) != std::string::npos) return true;
    }
    return false;
}

void dump_matching(const RenderObject& box, const RenderObject* parent, int& matches_left) {
    if (matches_left <= 0) return;
    if (matches_dump_filter(box)) {
        --matches_left;
        HB_LOG_INFO("[layout-dump] ==== match for '" << dump_filter() << "' (rects are relative to the parent) ====");
        if (parent) {
            int one = 1;
            capture_subtree(*parent, 0, 0, one);
        }
        int budget = 30;
        capture_subtree(box, 1, 4, budget);
        return;  // its subtree is printed; a nested match would repeat it
    }
    for (const auto& child : box.get_children()) {
        if (child) dump_matching(*child, &box, matches_left);
    }
}

void dump_matching_boxes_if_enabled(const RenderObject& root) {
    if (dump_filter().empty()) return;
    int matches_left = 8;
    dump_matching(root, nullptr, matches_left);
    if (matches_left == 8) {
        HB_LOG_INFO("[layout-dump] no element with class or id containing '" << dump_filter() << "' in this layout");
    }
}

}  // namespace

void log_violations_if_enabled(const RenderObject& root, const Rect& viewport) {
    // Rides on this entry point because it is the one place the engine hands
    // layout/debug a finished tree; it is independent of the two flags below.
    dump_matching_boxes_if_enabled(root);
    if (!invariant_logging_enabled() && !capture_enabled()) {
        return;
    }
    // Say ONCE that the net is up, before saying anything about what it caught.
    //
    // Silence from a diagnostic has two readings — "switched off" and "nothing
    // to report" — and a log cannot be read without knowing which. A seznam.cz
    // session run to capture a 24982px tag came back with no invariant lines at
    // all, and there was no way to tell from the log whether the flag had failed
    // to reach the process or the page had come out clean; the browse had to be
    // repeated to find out. With this line present, silence means clean
    // (T-LAYOUT-FLEX-COLUMN-SKIP-BALLOON-1).
    static bool announced = false;
    if (!announced) {
        announced = true;
        std::ostringstream banner;
        banner << "[layout-invariant] checks enabled; reporting=" << (invariant_logging_enabled() ? "on" : "off")
               << ", capture=";
        if (!capture_enabled()) {
            banner << "off";
        } else if (capture_filter().empty()) {
            banner << "armed for the first violation of any kind";
        } else {
            banner << "armed for the first violation matching '" << capture_filter() << "'";
        }
        // The promise is only true when reporting is ON. With capture alone,
        // violations are suppressed by design and a non-matching filter prints
        // nothing either, so silence would mean three different things — which
        // is the ambiguity this banner exists to remove, not to relocate.
        if (invariant_logging_enabled()) {
            banner << ". No further [layout-invariant] lines means no violations.";
        } else {
            banner << ". Reporting is off, so violations are NOT listed; silence here says nothing about whether the "
                      "page has any. Set HB_DEBUG_LAYOUT_INVARIANTS=1 to list them.";
        }
        HB_LOG_INFO(banner.str());
    }
    const auto violations = check_layout_invariants(root, viewport);
    if (violations.empty()) {
        return;
    }
    if (capture_enabled()) {
        capture_first_violation(root, viewport, violations);
    }
    if (!invariant_logging_enabled()) {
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
