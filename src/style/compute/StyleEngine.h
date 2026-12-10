#pragma once

#include <cstddef>

#include "style/compute/FontFaceRegistry.h"
#include "style/compute/Stylesheet.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird {
namespace Core::Utils {
class CompatibilityWarnings;
}
namespace Css {
struct ComputedStyle;
struct Stylesheet;
class FontFaceRegistry;
}  // namespace Css
}  // namespace Hummingbird

namespace Hummingbird::DOM {
class Node;
}

namespace Hummingbird::Css {

class StyleEngine {
public:
    explicit StyleEngine(Core::Utils::CompatibilityWarnings* compatibility_warnings = nullptr)
        : compatibility_warnings_(compatibility_warnings) {}

    // `media` supplies the viewport for @media rule evaluation; with the zero
    // default, rules behind min-* conditions do not apply (headless/test mode).
    // `fonts`, when non-null, resolves each element's font-family against the
    // registered @font-face families and stamps ComputedStyle::font_src.
    void apply(const Stylesheet& sheet, DOM::Node* root, const MediaContext& media = {},
               const FontFaceRegistry* fonts = nullptr);

    // What the last `apply` actually spent itself on.
    //
    // A millisecond figure says a restyle is slow and not WHY, and that
    // distinction has already cost this milestone two browsing rounds on the
    // layout side: `calls_per_box` ended an investigation that a `ms=` line had
    // not, and the per-box counter with ancestry ended the next one. This is
    // the same instrument for style, added BEFORE the fix rather than after the
    // second wrong guess (T-PERF-STYLE-APPLY-COST-1).
    //
    // The split matters more than the totals. Selector matching and building
    // the computed style are different costs with different fixes, and the
    // candidate counts say whether the rule index is doing its job: an index
    // that buckets by id/class/tag is only worth having if `universal` stays
    // small, because every element walks all of that bucket.
    struct Stats {
        size_t nodes = 0;     // every DOM node visited
        size_t elements = 0;  // those that could match a selector
        // `::before` / `::after` rule lookups (the content-only probe and,
        // when it matches, the full cascade), and how many produced a box.
        size_t pseudo_elements = 0;
        size_t pseudo_element_boxes = 0;
        size_t candidates = 0;            // (rule, selector) pairs considered, summed
        size_t universal_candidates = 0;  // of those, ones from the unbucketed set
        size_t selector_matches = 0;      // candidates that actually matched
        // Entries actually COPIED, not entries inherited. Inheriting is the
        // thing that stopped costing anything, so counting it would sit at
        // 5.2 million and never move.
        size_t custom_property_copies = 0;
        double match_ms = 0.0;  // everything below, summed
        // ...and that total split four ways, because they have four different
        // fixes. Gathering is bucket lookups and a vector build per element;
        // sorting restores cascade order across the mixed buckets; testing is
        // `matches_selector` itself; merging folds the winners into the
        // cascade. Which one dominates decides whether the answer is a better
        // index, a cheaper ordering, a faster matcher or a cheaper cascade —
        // and guessing between them is how this ticket has already gone wrong
        // once (T-PERF-STYLE-APPLY-COST-1).
        double gather_ms = 0.0;
        double sort_ms = 0.0;
        double test_ms = 0.0;
        // Folding matched declarations into the cascade, including parsing the
        // inline `style` attribute. Split out so the four together account for
        // `match_ms` exactly: a partition that leaves a remainder cannot say
        // which part to attack, which is the only reason this split exists.
        double merge_ms = 0.0;
    };
    static const Stats& last_apply_stats();

    // Whether the last `apply` resolved any length in a viewport unit (`vw`,
    // `vh`, `vmin`, `vmax`). Those are absolute at computed-value time, so
    // the styles it produced are only right for the viewport size it was given:
    // when this is true, a resize must restyle, exactly as when a media
    // condition flips.
    bool viewport_dependent() const { return viewport_dependent_; }

private:
    Core::Utils::CompatibilityWarnings* compatibility_warnings_ = nullptr;
    bool viewport_dependent_ = false;
};

}  // namespace Hummingbird::Css
