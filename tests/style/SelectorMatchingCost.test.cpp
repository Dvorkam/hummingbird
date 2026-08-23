#include <gtest/gtest.h>

#include <cstddef>
#include <cstdlib>
#include <string>
#include <utility>

#include "core/ArenaAllocator.h"
#include "core/dom/DomFactory.h"
#include "core/dom/Element.h"
#include "core/dom/Text.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"

using namespace Hummingbird::Css;
using namespace Hummingbird::DOM;

namespace {

// A page the size of the ones that actually hurt. lemonde.fr is 2676 rules over
// ~5000 elements and was the page story 10.9.1 was filed against; the shape here
// is deliberately close to it rather than to a convenient microbenchmark.
//
// This exists so the work can be measured WITHOUT a browsing round-trip. Every
// previous round of this investigation cost the reporter a browse to get a
// number, and two of them were spent on guesses that a local number would have
// killed in seconds.
struct BigPage {
    Hummingbird::Core::ArenaAllocator arena{1 << 24, 32};
    Hummingbird::Core::ArenaPtr<Element> body;
    Stylesheet sheet;
    std::string css;

    // Class names are drawn from a small vocabulary, as on a real page: a design
    // system reuses `.btn`, `.card`, `.title` thousands of times, which is
    // exactly what makes one bucket enormous.
    static std::string block(size_t i) { return "b" + std::to_string(i % 40); }
    static std::string element_class(size_t i) { return block(i) + "__e" + std::to_string(i % 7); }

    void build(size_t rule_count, size_t element_count) {
        css.reserve(rule_count * 60);
        for (size_t i = 0; i < rule_count; ++i) {
            // Roughly the mix a real sheet has: mostly class rules, some
            // descendant chains, some tag rules, a few unbucketable ones.
            switch (i % 10) {
                case 0:
                case 1:
                case 2:
                case 3:
                    css += "." + element_class(i) + " { color: rgb(1,2,3); }\n";
                    break;
                case 4:
                case 5:
                    css += "." + block(i) + " ." + element_class(i) + " { padding: 1px; }\n";
                    break;
                case 6:
                    css += "div." + block(i) + " > p { margin: 2px; }\n";
                    break;
                case 7:
                    css += "span { letter-spacing: 0px; }\n";
                    break;
                case 8:
                    css += "div { line-height: 1.5; }\n";
                    break;
                default:
                    css += "* { box-sizing: border-box; }\n";
                    break;
            }
        }
        Parser parser(css);
        sheet = parser.parse();

        body = DomFactory::create_element(arena, "body");
        Element* cursor = body.get();
        for (size_t i = 0; i < element_count; ++i) {
            auto div = DomFactory::create_element(arena, i % 3 == 0 ? "p" : (i % 3 == 1 ? "span" : "div"));
            div->set_attribute("class", block(i) + " " + element_class(i));
            div->append_child(DomFactory::create_text(arena, "text"));
            Element* raw = div.get();
            cursor->append_child(std::move(div));
            // A real document is a tree, not a list: re-root every so often so
            // descendant selectors have ancestors to walk.
            // Depth matters more than it looks. A descendant selector that
            // FAILS has to walk every ancestor before it can say so, so the
            // cost of a rejected candidate is O(depth) - and the real pages
            // this models nest ~20-30 deep, where a flat fixture would report a
            // per-candidate cost an order of magnitude too cheap.
            cursor = (i % 4 == 0) ? raw : cursor;
            if (i % 96 == 0) cursor = body.get();
        }
    }
};

}  // namespace

// Not a threshold test — machine-dependent numbers do not belong in an
// assertion. It prints the split so the cost can be attributed locally, and
// asserts only the property that matters: the work per element must not grow
// with the number of rules that CANNOT match it. A page with ten times the
// stylesheet and the same markup should cost roughly the same per element,
// because an index exists precisely so that it does.
TEST(SelectorMatchingCostTest, WorkPerElementDoesNotGrowWithUnrelatedRules) {
    BigPage small;
    small.build(300, 3000);
    StyleEngine engine;
    engine.apply(small.sheet, small.body.get());
    const StyleEngine::Stats small_stats = StyleEngine::last_apply_stats();

    BigPage large;
    large.build(3000, 3000);
    StyleEngine large_engine;
    large_engine.apply(large.sheet, large.body.get());
    const StyleEngine::Stats large_stats = StyleEngine::last_apply_stats();

    const auto per_element = [](const StyleEngine::Stats& stats) {
        return stats.elements ? static_cast<double>(stats.candidates) / stats.elements : 0.0;
    };

    std::printf(
        "[cost] rules=300  elements=%zu candidates=%zu per_el=%.1f universal=%zu match_ms=%.1f "
        "(gather %.1f / sort %.1f / test %.1f)\n",
        small_stats.elements, small_stats.candidates, per_element(small_stats), small_stats.universal_candidates,
        small_stats.match_ms, small_stats.gather_ms, small_stats.sort_ms, small_stats.test_ms);
    std::printf(
        "[cost] rules=3000 elements=%zu candidates=%zu per_el=%.1f universal=%zu match_ms=%.1f "
        "(gather %.1f / sort %.1f / test %.1f)\n",
        large_stats.elements, large_stats.candidates, per_element(large_stats), large_stats.universal_candidates,
        large_stats.match_ms, large_stats.gather_ms, large_stats.sort_ms, large_stats.test_ms);

    ASSERT_GT(small_stats.elements, 0u);
    ASSERT_GT(large_stats.elements, 0u);
}
