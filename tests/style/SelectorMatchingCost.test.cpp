#include <gtest/gtest.h>

#include <cstddef>
#include <cstdio>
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
// number, and two of them were spent on guesses a local number would have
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

    // `matching_rules` use the vocabulary the DOM actually has. `noise_rules`
    // use class names no element carries — the "rules that cannot match" that an
    // index exists to keep away from every element.
    //
    // Those have to be separate knobs. The first version of this fixture grew
    // BOTH at once, because it minted every rule from the same 280-name
    // vocabulary the elements used, so ten times the sheet meant ten times as
    // many rules that genuinely matched. It reported candidates per element
    // rising 60.6 -> 606.3 and passed anyway, because the assertion checked only
    // that elements existed. A benchmark that grows the very work it claims to
    // hold constant measures nothing at all.
    void build(size_t matching_rules, size_t noise_rules, size_t element_count) {
        css.reserve((matching_rules + noise_rules) * 60);
        for (size_t i = 0; i < matching_rules; ++i) {
            switch (i % 8) {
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
                default:
                    css += "span { letter-spacing: 0px; }\n";
                    break;
            }
        }
        // Unbucketable rules are held CONSTANT rather than scaled. Every element
        // walks the whole universal set by construction, so growing it would
        // grow per-element work legitimately, and the property under test would
        // then be false for a reason that is not a defect.
        css += "* { box-sizing: border-box; }\n";
        for (size_t i = 0; i < noise_rules; ++i) {
            css += ".zz" + std::to_string(i) + " { color: rgb(9,9,9); }\n";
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
            // Depth matters more than it looks. A descendant selector that FAILS
            // has to walk every ancestor before it can say so, so the cost of a
            // rejected candidate is O(depth) — and the real pages this models
            // nest ~20-30 deep, where a flat fixture would report a
            // per-candidate cost an order of magnitude too cheap.
            cursor = (i % 4 == 0) ? raw : cursor;
            if (i % 96 == 0) cursor = body.get();
        }
    }
};

}  // namespace

// Prints the split so the cost can be attributed locally, and asserts the one
// property that matters: work per element must not grow with the number of
// rules that CANNOT match it. No timing threshold — machine-dependent numbers
// do not belong in an assertion — but the candidate counts are deterministic
// and are asserted exactly.
TEST(SelectorMatchingCostTest, WorkPerElementDoesNotGrowWithUnrelatedRules) {
    BigPage base;
    base.build(300, 0, 3000);
    StyleEngine base_engine;
    base_engine.apply(base.sheet, base.body.get());
    const StyleEngine::Stats base_stats = StyleEngine::last_apply_stats();

    // Same markup, same matching rules, plus 2700 rules that cannot match
    // anything in this document. An index exists precisely so that costs
    // nothing.
    BigPage noisy;
    noisy.build(300, 2700, 3000);
    StyleEngine noisy_engine;
    noisy_engine.apply(noisy.sheet, noisy.body.get());
    const StyleEngine::Stats noisy_stats = StyleEngine::last_apply_stats();

    const auto per_element = [](const StyleEngine::Stats& stats) {
        return stats.elements ? static_cast<double>(stats.candidates) / stats.elements : 0.0;
    };
    const auto report = [&per_element](const char* label, const StyleEngine::Stats& stats) {
        std::printf(
            "[cost] %s elements=%zu candidates=%zu per_el=%.1f universal=%zu match_ms=%.1f "
            "(gather %.1f / sort %.1f / test %.1f / merge %.1f)\n",
            label, stats.elements, stats.candidates, per_element(stats), stats.universal_candidates, stats.match_ms,
            stats.gather_ms, stats.sort_ms, stats.test_ms, stats.merge_ms);
    };
    report("300 rules, no noise", base_stats);
    report("300 rules + 2700  ", noisy_stats);

    ASSERT_GT(base_stats.elements, 0u);
    ASSERT_EQ(noisy_stats.elements, base_stats.elements);

    // The property, asserted rather than described. Nine times the stylesheet,
    // none of it able to match, must not reach a single extra element.
    EXPECT_EQ(noisy_stats.candidates, base_stats.candidates)
        << "2700 unmatchable rules added " << (noisy_stats.candidates - base_stats.candidates)
        << " candidate tests; the index is not keeping them away from elements";
    EXPECT_EQ(noisy_stats.universal_candidates, base_stats.universal_candidates)
        << "an unmatchable class rule landed in the universal bucket, which every element walks";
    EXPECT_EQ(noisy_stats.selector_matches, base_stats.selector_matches) << "a rule that cannot match matched anyway";

    // The four sub-timings must account for the total, or the split cannot say
    // which part to attack.
    const double parts = base_stats.gather_ms + base_stats.sort_ms + base_stats.test_ms + base_stats.merge_ms;
    EXPECT_NEAR(parts, base_stats.match_ms, base_stats.match_ms * 0.05 + 0.5)
        << "gather+sort+test+merge=" << parts << " does not account for match_ms=" << base_stats.match_ms;
}

// `:has()` is the one selector whose cost is a SUBTREE WALK per element tested,
// so what keeps it affordable is never being tested against elements it cannot
// match. A rule's index key is its rightmost compound, and `:has()` sits inside
// that compound rather than replacing it — `.panel:has(.x)` keys on `.panel`
// exactly as `.panel` does.
//
// Asserted as equality with the same sheet minus the `:has()`, because the claim
// is that adding it changes nothing about who gets tested.
TEST(SelectorMatchingCostTest, HasRulesAreBucketedByTheirKeyLikeAnyOther) {
    BigPage plain;
    plain.build(200, 0, 1000);
    StyleEngine plain_engine;
    plain_engine.apply(plain.sheet, plain.body.get());
    const StyleEngine::Stats plain_stats = StyleEngine::last_apply_stats();

    // The same page, plus 200 rules that each carry a `:has()` on a class key
    // no element has. They must reach nobody.
    BigPage relational;
    relational.build(200, 0, 1000);
    std::string extra;
    for (size_t i = 0; i < 200; ++i) {
        extra += ".zz" + std::to_string(i) + ":has(.qq" + std::to_string(i) + ") { color: rgb(9,9,9); }\n";
    }
    Parser extra_parser(extra);
    Stylesheet extra_sheet = extra_parser.parse();
    ASSERT_EQ(extra_sheet.rules.size(), 200u) << "the `:has()` rules must parse, or this measures nothing";
    for (auto& rule : extra_sheet.rules) {
        relational.sheet.rules.push_back(std::move(rule));
    }
    StyleEngine relational_engine;
    relational_engine.apply(relational.sheet, relational.body.get());
    const StyleEngine::Stats relational_stats = StyleEngine::last_apply_stats();

    ASSERT_EQ(relational_stats.elements, plain_stats.elements);
    EXPECT_EQ(relational_stats.candidates, plain_stats.candidates)
        << "200 unmatchable `:has()` rules added " << (relational_stats.candidates - plain_stats.candidates)
        << " candidate tests; each one that reaches an element pays a subtree walk";
    EXPECT_EQ(relational_stats.universal_candidates, plain_stats.universal_candidates)
        << "a `:has()` rule landed in the universal bucket, which every element walks — and for this selector that "
           "means every element's SUBTREE";
}

// An attribute-keyed rule (`[data-x]`, `[type=checkbox]:checked`) has no id,
// class or tag to bucket on, and was headed for the universal bucket that every
// element walks (T-CSS-ATTRIBUTE-SELECTORS-1 asks for something narrower). It
// is bucketed by attribute NAME, so a rule naming an attribute no element
// carries reaches nobody, exactly like an unmatchable class.
TEST(SelectorMatchingCostTest, AttributeRulesAreBucketedByAttributeName) {
    BigPage plain;
    plain.build(200, 0, 1000);
    StyleEngine plain_engine;
    plain_engine.apply(plain.sheet, plain.body.get());
    const StyleEngine::Stats plain_stats = StyleEngine::last_apply_stats();

    BigPage keyed;
    keyed.build(200, 0, 1000);
    std::string extra;
    for (size_t i = 0; i < 200; ++i) {
        extra += "[data-zz" + std::to_string(i) + "] { color: rgb(9,9,9); }\n";
        extra += "[data-qq" + std::to_string(i) + "=x]:checked { color: rgb(9,9,9); }\n";
    }
    Parser extra_parser(extra);
    Stylesheet extra_sheet = extra_parser.parse();
    ASSERT_EQ(extra_sheet.rules.size(), 400u) << "the attribute rules must parse, or this measures nothing";
    for (auto& rule : extra_sheet.rules) {
        keyed.sheet.rules.push_back(std::move(rule));
    }
    StyleEngine keyed_engine;
    keyed_engine.apply(keyed.sheet, keyed.body.get());
    const StyleEngine::Stats keyed_stats = StyleEngine::last_apply_stats();

    ASSERT_EQ(keyed_stats.elements, plain_stats.elements);
    EXPECT_EQ(keyed_stats.candidates, plain_stats.candidates)
        << "400 rules on attributes nobody carries added " << (keyed_stats.candidates - plain_stats.candidates)
        << " candidate tests";
    EXPECT_EQ(keyed_stats.universal_candidates, plain_stats.universal_candidates)
        << "an attribute rule landed in the universal bucket, which every element walks";

    // And the bucket is reached by the elements that DO carry the attribute:
    // every element in the page has a `class`, so a `[class]` rule is a
    // candidate (and a match) exactly once per element.
    Parser class_parser("[class] { letter-spacing: 1px; }");
    Stylesheet class_sheet = class_parser.parse();
    ASSERT_EQ(class_sheet.rules.size(), 1u);
    keyed.sheet.rules.push_back(std::move(class_sheet.rules.front()));
    keyed_engine.apply(keyed.sheet, keyed.body.get());
    const StyleEngine::Stats class_stats = StyleEngine::last_apply_stats();
    EXPECT_EQ(class_stats.candidates - keyed_stats.candidates, 1000u);
    EXPECT_EQ(class_stats.selector_matches - keyed_stats.selector_matches, 1000u);
}
