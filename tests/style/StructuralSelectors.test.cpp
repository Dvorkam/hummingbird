#include <gtest/gtest.h>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "core/ArenaAllocator.h"
#include "core/GraphicsTypes.h"
#include "core/dom/Element.h"
#include "core/dom/Node.h"
#include "html/HtmlParser.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"

using namespace Hummingbird::Css;
using namespace Hummingbird::DOM;

// The structural pseudo-classes (T-CSS-STRUCTURAL-PSEUDO-1), driven end to end:
// real HTML through the real HTML parser, real CSS through the real CSS parser,
// and the assertion is on the COMPUTED STYLE the element ends up with.
//
// Hand-built `SelectorPart` fixtures would exercise the matcher without ever
// proving the parser produces the selector the matcher expects, and this feature
// is split evenly across the two. The pipeline is the unit under test.
namespace {

// The marker has to be a NON-INHERITED property, and it has to be one no
// element already has.
//
// `color` was the first choice and it silently broke the `:not()` cases:
// `:not(li)` matches <ul>, every <li> INHERITS the colour from it, and the test
// reported that `:not(li)` had matched the li elements. An inherited marker
// answers "was this element or an ancestor matched", which is a different
// question from the one every test here is asking.
//
// The second trap took the `:checked` tests: asking only whether a background is
// PRESENT reports every `<input>` as matched, because the user-agent sheet gives
// form controls one. So the check is on the VALUE — a box counts as marked only
// if its background is this exact colour. That keeps the harness honest for
// elements the UA sheet has opinions about, which is most of the interesting
// ones.
constexpr const char* kMarker = "background: rgb(1, 2, 3)";
constexpr Hummingbird::Color kMarkerColor{1, 2, 3, 255};

class StructuralSelectorTest : public ::testing::Test {
protected:
    // Returns the ids of the elements the rule matched, in document order.
    // `before_style`, when given, runs on the parsed tree before it is styled
    // (to put an element into a state markup cannot express).
    std::vector<std::string> matched(std::string_view selector, std::string_view body_html,
                                     const std::function<void(Node*)>& before_style = {}) {
        // Order matters: the previous document's nodes live IN the previous
        // arena, so they have to be torn down before it is. Replacing the arena
        // first freed the memory out from under the old DOM's destructor and
        // crashed with an access violation — and only under ctest, which runs
        // each test in its own process; in a batch run the freed pages were
        // still mapped and the test passed. Same shape as the teardown-order
        // invariant in `DocumentPipeline::reset` (see T-CI-ASAN-LEG-1).
        m_parsed = {};
        m_arena = std::make_unique<Hummingbird::Core::ArenaAllocator>(65536);
        const std::string html = "<html><body>" + std::string(body_html) + "</body></html>";
        Hummingbird::Html::Parser html_parser(*m_arena, html);
        m_parsed = html_parser.parse();
        EXPECT_TRUE(m_parsed.dom != nullptr);
        if (before_style && m_parsed.dom) before_style(m_parsed.dom.get());

        const std::string css = std::string(selector) + " { " + kMarker + " }";
        Parser css_parser(css);
        auto sheet = css_parser.parse();
        StyleEngine engine;
        engine.apply(sheet, m_parsed.dom.get());

        std::vector<std::string> ids;
        collect_marked(m_parsed.dom.get(), ids);
        return ids;
    }

private:
    static void collect_marked(const Node* node, std::vector<std::string>& ids) {
        if (const auto* element = dynamic_cast<const Element*>(node)) {
            const auto style = element->get_computed_style();
            const auto* id = element->find_attribute("id");
            if (style && id && style->background.has_value() && style->background->r == kMarkerColor.r &&
                style->background->g == kMarkerColor.g && style->background->b == kMarkerColor.b) {
                ids.push_back(*id);
            }
        }
        for (const auto& child : node->get_children()) {
            collect_marked(child.get(), ids);
        }
    }

    std::unique_ptr<Hummingbird::Core::ArenaAllocator> m_arena;
    Hummingbird::Html::Parser::Result m_parsed;
};

// Five list items, so every position question has a distinct answer.
constexpr const char* kList =
    "<ul>"
    "<li id='a'>a</li>"
    "<li id='b'>b</li>"
    "<li id='c'>c</li>"
    "<li id='d'>d</li>"
    "<li id='e'>e</li>"
    "</ul>";

// A mixed run, for the of-type variants: the type index and the child index
// deliberately disagree at every element after the first.
constexpr const char* kMixed =
    "<div>"
    "<p id='p1'>1</p>"
    "<span id='s1'>1</span>"
    "<p id='p2'>2</p>"
    "<span id='s2'>2</span>"
    "<p id='p3'>3</p>"
    "</div>";

using Ids = std::vector<std::string>;

}  // namespace

TEST_F(StructuralSelectorTest, FirstAndLastChildSelectTheEnds) {
    EXPECT_EQ(matched("li:first-child", kList), (Ids{"a"}));
    EXPECT_EQ(matched("li:last-child", kList), (Ids{"e"}));
}

TEST_F(StructuralSelectorTest, NthChildCountsFromTheStart) {
    EXPECT_EQ(matched("li:nth-child(2)", kList), (Ids{"b"}));
    EXPECT_EQ(matched("li:nth-child(odd)", kList), (Ids{"a", "c", "e"}));
    EXPECT_EQ(matched("li:nth-child(even)", kList), (Ids{"b", "d"}));
    EXPECT_EQ(matched("li:nth-child(2n+1)", kList), (Ids{"a", "c", "e"}));
    EXPECT_EQ(matched("li:nth-child(-n+2)", kList), (Ids{"a", "b"}));
    EXPECT_EQ(matched("li:nth-child(0n+1)", kList), (Ids{"a"}));
}

TEST_F(StructuralSelectorTest, NthLastChildCountsFromTheEnd) {
    EXPECT_EQ(matched("li:nth-last-child(1)", kList), (Ids{"e"}));
    EXPECT_EQ(matched("li:nth-last-child(2)", kList), (Ids{"d"}));
    // From the end, so on five items "odd" picks e, c, a — not a, c, e by luck:
    // the fifth item is the first counted.
    EXPECT_EQ(matched("li:nth-last-child(odd)", kList), (Ids{"a", "c", "e"}));
    EXPECT_EQ(matched("li:nth-last-child(even)", kList), (Ids{"b", "d"}));
}

TEST_F(StructuralSelectorTest, OfTypeCountsOnlySiblingsOfTheSameElement) {
    // The whole point of the of-type family: `#p2` is the SECOND <p> but the
    // THIRD child, so a matcher that ignored the tag would style the wrong one.
    EXPECT_EQ(matched("p:nth-of-type(2)", kMixed), (Ids{"p2"}));
    EXPECT_EQ(matched("p:nth-child(2)", kMixed), (Ids{}));
    EXPECT_EQ(matched("span:nth-of-type(2)", kMixed), (Ids{"s2"}));
    EXPECT_EQ(matched("p:first-of-type", kMixed), (Ids{"p1"}));
    EXPECT_EQ(matched("p:last-of-type", kMixed), (Ids{"p3"}));
    EXPECT_EQ(matched("span:last-of-type", kMixed), (Ids{"s2"}));
    EXPECT_EQ(matched("p:nth-last-of-type(1)", kMixed), (Ids{"p3"}));
}

TEST_F(StructuralSelectorTest, OnlyChildNeedsBothEnds) {
    EXPECT_EQ(matched("li:only-child", kList), (Ids{}));
    EXPECT_EQ(matched("li:only-child", "<ul><li id='solo'>x</li></ul>"), (Ids{"solo"}));
    // A lone element among siblings of other types is an only-OF-TYPE but not
    // an only child.
    EXPECT_EQ(matched("span:only-of-type", "<div><p id='p'>p</p><span id='s'>s</span></div>"), (Ids{"s"}));
    EXPECT_EQ(matched("span:only-child", "<div><p id='p'>p</p><span id='s'>s</span></div>"), (Ids{}));
}

TEST_F(StructuralSelectorTest, TextBetweenElementsDoesNotCountAsASibling) {
    // Whitespace and text nodes are not children for CSS's purposes. Formatted
    // markup has a text node between every pair of tags, so a matcher that
    // counted raw children would find `:first-child` matched nothing at all on
    // any real page.
    EXPECT_EQ(
        matched("li:first-child", "<ul>\n  text\n  <li id='a'>a</li>\n  more\n  <li id='b'>b</li>\n  tail\n</ul>"),
        (Ids{"a"}));
    EXPECT_EQ(matched("li:last-child", "<ul>\n  <li id='a'>a</li>\n  <li id='b'>b</li>\n</ul>"), (Ids{"b"}));
}

TEST_F(StructuralSelectorTest, NotMatchesTheComplementRatherThanTheSet) {
    // The regression this closes: before story 10.5.1 an unevaluable `:not()`
    // was DISCARDED, leaving the rest of the compound — so `li:not(.skip)`
    // matched every li including the skipped one, the exact inverse of the
    // author's intent on that element.
    constexpr const char* kFlagged = "<ul><li id='a'>a</li><li id='b' class='skip'>b</li><li id='c'>c</li></ul>";
    EXPECT_EQ(matched("li:not(.skip)", kFlagged), (Ids{"a", "c"}));
    EXPECT_EQ(matched("li:not(#b)", kFlagged), (Ids{"a", "c"}));
    EXPECT_EQ(matched(":not(li)", "<ul><li id='a'>a</li></ul>"), (Ids{}));
}

TEST_F(StructuralSelectorTest, NotTakesACompoundAndAList) {
    constexpr const char* kMarkup =
        "<ul>"
        "<li id='a' class='x'>a</li>"
        "<li id='b' class='x y'>b</li>"
        "<li id='c' class='y'>c</li>"
        "<li id='d'>d</li>"
        "</ul>";
    // One compound argument: only #b is both, so only #b is excluded.
    EXPECT_EQ(matched("li:not(.x.y)", kMarkup), (Ids{"a", "c", "d"}));
    // A list argument excludes anything matching ANY entry.
    EXPECT_EQ(matched("li:not(.x, .y)", kMarkup), (Ids{"d"}));
}

TEST_F(StructuralSelectorTest, StructuralPseudoClassesCombineWithEachOtherAndWithCombinators) {
    EXPECT_EQ(matched("ul > li:nth-child(2)", kList), (Ids{"b"}));
    EXPECT_EQ(matched("li:nth-child(odd):not(#a)", kList), (Ids{"c", "e"}));
    // Two positional tests on one element: satisfied only where they agree.
    EXPECT_EQ(matched("li:first-child:last-child", kList), (Ids{}));
    EXPECT_EQ(matched("li:first-child:last-child", "<ul><li id='solo'>x</li></ul>"), (Ids{"solo"}));
}

TEST_F(StructuralSelectorTest, AnUnparseableArgumentStillDropsTheRule) {
    // The 10.5.1 contract survives: understanding `:nth-child()` in general is
    // not permission to guess at one whose argument is nonsense.
    EXPECT_EQ(matched("li:nth-child(banana)", kList), (Ids{}));
    EXPECT_EQ(matched("li:nth-child()", kList), (Ids{}));
    // A complex selector inside `:not()` is Selectors 4 and not evaluated here;
    // dropping the rule is correct, matching an approximation is not.
    EXPECT_EQ(matched("li:not(ul > li)", kList), (Ids{}));
    // And an unknown pseudo-class inside `:not()` invalidates it too, rather
    // than being silently skipped to leave a narrower negation.
    EXPECT_EQ(matched("li:not(:nonsense)", kList), (Ids{}));
}

TEST(StructuralSelectorSpecificityTest, NotWeighsItsArgumentAndNotItself) {
    // Selectors 3 §9: `:not()` adds the specificity of its argument, none of
    // its own. Weighing it as a plain pseudo-class (+10) would let `li:not(p)`
    // beat `li.item`, which is backwards.
    Parser parser(
        "li:not(p) { color: red } "
        "li.item { color: blue } "
        "li:not(#gone) { color: red } "
        "li#keep { color: blue }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 4u);
    ASSERT_EQ(sheet.rules[0].selectors.size(), 1u);

    // `:not(p)` == a tag: 1 + 1 = 2, under `.item`'s 1 + 10 = 11.
    EXPECT_LT(sheet.rules[0].selectors[0].specificity(), sheet.rules[1].selectors[0].specificity());
    // `:not(#gone)` == an id: 1 + 100, level with `li#keep`.
    EXPECT_EQ(sheet.rules[2].selectors[0].specificity(), sheet.rules[3].selectors[0].specificity());
}

TEST(StructuralSelectorSpecificityTest, APositionalPseudoWeighsAsAClass) {
    Parser parser("li:nth-child(2) { color: red } li.item { color: blue } li { color: green }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 3u);
    EXPECT_EQ(sheet.rules[0].selectors[0].specificity(), sheet.rules[1].selectors[0].specificity());
    EXPECT_GT(sheet.rules[0].selectors[0].specificity(), sheet.rules[2].selectors[0].specificity());

    // The m10 demo page states that `:only-child` beats `:not(.muted)` on the
    // lone tag purely because it comes later in the sheet. That is only true if
    // the two weigh the same, which is the half worth pinning here — the
    // source-order tiebreak itself is the cascade's job and is tested with it.
    Parser demo("span:not(.muted) { color: red } span:only-child { color: blue }");
    auto demo_sheet = demo.parse();
    ASSERT_EQ(demo_sheet.rules.size(), 2u);
    EXPECT_EQ(demo_sheet.rules[0].selectors[0].specificity(), demo_sheet.rules[1].selectors[0].specificity());
}

TEST(StructuralSelectorParseTest, DeeplyNestedNegationIsCappedRatherThanRecursedInto) {
    // A stylesheet is untrusted input and `:not()` nests, so the parser has a
    // depth cap. Past it the rule is dropped, which is the same outcome as any
    // other selector it cannot evaluate — and specifically NOT a stack overflow
    // (see T-CRASH-WIKIPEDIA-STYLE-APPLY-1, the same class of bug).
    std::string selector = "div";
    for (int depth = 0; depth < 40; ++depth) {
        selector = "div:not(" + selector + ")";
    }
    Parser parser(selector + " { color: red }");
    auto sheet = parser.parse();
    EXPECT_TRUE(sheet.rules.empty());
}

TEST(StructuralSelectorParseTest, ARejectedArgumentDoesNotDesyncTheRestOfTheSheet) {
    // The parser's standing contract: a bad selector drops its own rule and
    // parsing resumes at the next one. A functional pseudo makes that harder,
    // because the whole `(...)` has to be consumed as a unit for the rule's `{`
    // to still be found — and `:not()` in particular is parsed by a recursive
    // descent that stops WHEREVER it gives up, so the cursor is rewound to the
    // '(' and the group re-consumed opaquely. This is the test that the rewind
    // lands in the right place.
    Parser parser(
        "li:nth-child(banana) { color: red } "
        "a:not(x > y) { color: green } "
        "p { color: blue }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    ASSERT_EQ(sheet.rules[0].selectors.size(), 1u);
    ASSERT_EQ(sheet.rules[0].selectors[0].parts.size(), 1u);
    EXPECT_EQ(sheet.rules[0].selectors[0].parts[0].tag, "p");
}

// --- :has(), the relational pseudo-class (T-CSS-HAS-SELECTOR-1) ---------------
//
// Driven through the same pipeline as everything above, for the same reason: the
// feature is split evenly between the parser (a relative argument with a leading
// combinator) and the matcher (four different walks), and a hand-built
// `SelectorPart` would prove neither half agrees with the other.

TEST_F(StructuralSelectorTest, HasMatchesAnElementContainingTheArgument) {
    EXPECT_EQ(matched(".card:has(.badge)",
                      "<div class='card' id='with'><p><span class='badge'>x</span></p></div>"
                      "<div class='card' id='without'><p>plain</p></div>"),
              (std::vector<std::string>{"with"}))
        << "`:has()` must match the CONTAINER, not the descendant that satisfied it";
}

TEST_F(StructuralSelectorTest, HasWithAChildCombinatorLooksOnlyOneLevelDown) {
    // The distinction the combinator exists to draw: `.direct` holds the badge
    // as a child, `.nested` only as a grandchild.
    EXPECT_EQ(matched(".card:has(> .badge)",
                      "<div class='card' id='direct'><span class='badge'>x</span></div>"
                      "<div class='card' id='nested'><p><span class='badge'>x</span></p></div>"),
              (std::vector<std::string>{"direct"}));
}

TEST_F(StructuralSelectorTest, HasWithSiblingCombinatorsLooksForward) {
    // `+` is the immediately following element; `~` is any later one. The
    // difference only shows when something sits between, which is what `#gap`
    // is for.
    EXPECT_EQ(matched(".t:has(+ .x)",
                      "<p class='t' id='next'></p><p class='x'></p>"
                      "<p class='t' id='gap'></p><p class='mid'></p><p class='x'></p>"),
              (std::vector<std::string>{"next"}));
    EXPECT_EQ(matched(".t:has(~ .x)",
                      "<p class='t' id='next'></p><p class='x'></p>"
                      "<p class='t' id='gap'></p><p class='mid'></p><p class='x'></p>"),
              (std::vector<std::string>{"next", "gap"}));
}

TEST_F(StructuralSelectorTest, HasWithASelectorListMatchesEither) {
    EXPECT_EQ(matched(".card:has(.badge, .flag)",
                      "<div class='card' id='a'><span class='badge'></span></div>"
                      "<div class='card' id='b'><span class='flag'></span></div>"
                      "<div class='card' id='c'><span class='other'></span></div>"),
              (std::vector<std::string>{"a", "b"}));
}

// `:has()` may not nest (Selectors 4 §4.5), directly or through `:not()`, and
// the whole selector is invalid when it does — the conservative-rejection
// contract, not an approximation that happens to match. The first cut let
// `parse_simple_selector` recurse into another `:has()`; review finding.
TEST_F(StructuralSelectorTest, ANestedHasIsInvalidAndDropsTheSelector) {
    const char* kNested = "<div class='a' id='a'><div class='b'><div class='c'>x</div></div></div>";
    EXPECT_TRUE(matched(".a:has(.b:has(.c))", kNested).empty()) << "`:has()` inside `:has()` is invalid";
    EXPECT_TRUE(matched(".a:has(:not(:has(.c)))", kNested).empty()) << "`:has()` under `:not()` inside `:has()` too";
    // The guard is scoped to the argument: a second `:has()` BESIDE the first
    // is ordinary, and so is one on a later selector in the same list.
    EXPECT_EQ(matched(".a:has(.b):has(.c)", kNested), (std::vector<std::string>{"a"}));
    EXPECT_EQ(matched(".a:has(.b:has(.c)), .a:has(.c)", kNested), (std::vector<std::string>{}))
        << "an invalid selector invalidates its whole list, as CSS requires";
}

TEST_F(StructuralSelectorTest, HasStopsMatchingWhenTheArgumentIsAbsent) {
    // The negative half, stated separately because "matches when present" is
    // satisfied by a selector that matches everything.
    EXPECT_TRUE(matched(".card:has(.badge)", "<div class='card' id='a'><p>no badge here</p></div>").empty());
}

// `:checked` reads the element's checkedness; with no user or script change that
// is the `checked` attribute.
TEST_F(StructuralSelectorTest, CheckedMatchesACheckedInput) {
    EXPECT_EQ(matched("input:checked", "<input id='on' type='checkbox' checked><input id='off' type='checkbox'>"),
              (std::vector<std::string>{"on"}));
}

// The difference between the two: once the user or a script has set the
// checkedness, `:checked` follows that and `[checked]` still follows the
// markup (HTML 4.10.5.4, the dirty checkedness flag).
TEST_F(StructuralSelectorTest, CheckedFollowsTheCheckednessAndNotTheAttribute) {
    const char* html = "<input id='unticked' type='checkbox' checked><input id='ticked' type='checkbox'>";
    const auto set_state = [](Node* root) {
        const std::function<void(Node*)> visit = [&](Node* node) {
            if (auto* element = dynamic_cast<Element*>(node)) {
                const auto* id = element->find_attribute("id");
                if (id && *id == "unticked") element->set_checkedness(false);
                if (id && *id == "ticked") element->set_checkedness(true);
            }
            for (const auto& child : node->get_children()) visit(child.get());
        };
        visit(root);
    };
    EXPECT_EQ(matched("input:checked", html, set_state), (std::vector<std::string>{"ticked"}));
    EXPECT_EQ(matched("input[checked]", html, set_state), (std::vector<std::string>{"unticked"}));
}

// ...but only on the elements that HAVE a checkedness: a checkbox, a radio, a
// selected option (Selectors 4 §14.3.4). The first cut matched any element
// carrying the attribute, so `<div checked>` and a text input with a stray
// `checked` lit up; review finding.
TEST_F(StructuralSelectorTest, CheckedIsOnlyAToggleInputOrASelectedOption) {
    EXPECT_EQ(matched(":checked",
                      "<div id='div' checked>x</div>"
                      "<input id='text' type='text' checked>"
                      "<input id='untyped' checked>"
                      "<input id='box' type='checkbox' checked>"
                      "<input id='radio' type='radio' checked>"
                      "<input id='off' type='checkbox'>"),
              (std::vector<std::string>{"box", "radio"}));
    EXPECT_EQ(matched("option:checked",
                      "<select><option id='plain'>a</option><option id='picked' selected>b</option></select>"),
              (std::vector<std::string>{"picked"}));
}

// The case the whole ticket was filed for: a CSS-only disclosure. seznam.cz
// builds its services panel this way — `label.atm-collapsible-trigger` inside
// `div.atm-collapsible`, with the open state carried by `:has()` rules the
// parser used to throw away — and it is why that panel could not be expanded.
//
// The two halves are useless apart, which is why they land together: `:has()`
// without `:checked` cannot see the state, and `:checked` without `:has()`
// cannot reach the ancestor that has to change.
TEST_F(StructuralSelectorTest, TheCheckboxHackDisclosureOpens) {
    const char* kClosed =
        "<div class='collapsible' id='shut'><input type='checkbox'><div class='panel'>hidden</div></div>";
    const char* kOpen =
        "<div class='collapsible' id='open'><input type='checkbox' checked><div class='panel'>shown</div></div>";

    EXPECT_TRUE(matched(".collapsible:has(> input:checked)", kClosed).empty())
        << "an unchecked disclosure must not match, or it is stuck open";
    EXPECT_EQ(matched(".collapsible:has(> input:checked)", kOpen), (std::vector<std::string>{"open"}))
        << "a checked disclosure must match, or it is stuck shut — which is the reported bug";
}

// Combinators must BACKTRACK. The matcher used to take the NEAREST ancestor (or
// earlier sibling) matching a compound and commit to it, so a selector that a
// further one would satisfy failed. The first shape is every nested navigation
// menu on the web: `.menu > li a` must style the sub-menu link too, because
// the OUTER `li` is a child of `.menu` and the link is inside it -- but the
// nearest `li` is the inner one, whose parent is a plain `ul`.
TEST_F(StructuralSelectorTest, ChildCombinatorBacktracksPastANearerAncestor) {
    EXPECT_EQ(matched(".menu > li a",
                      "<ul class='menu'><li><a id='top'>t</a>"
                      "<ul><li><a id='sub'>s</a></li></ul></li></ul>"),
              (Ids{"top", "sub"}));
    // The same failure one compound further left: the nearest `.b` is the
    // inner one, and only the outer one is a child of `.a`.
    EXPECT_EQ(matched(".a > .b .c",
                      "<div class='a'><div class='b'><div class='b'><p class='c' id='c'>c</p></div></div></div>"),
              (Ids{"c"}));
}

// The sibling form of the same defect: `~` committed to the NEAREST earlier
// `.a`, whose own predecessor is not `.x`, when the earlier `.a` is.
TEST_F(StructuralSelectorTest, SubsequentSiblingCombinatorBacktracks) {
    EXPECT_EQ(matched(".x + .a ~ .b",
                      "<div><p class='x'>x</p><p class='a'>a1</p><p class='a'>a2</p><p class='b' id='b'>b</p></div>"),
              (Ids{"b"}));
    // And the search still fails when nothing to the left can satisfy it.
    EXPECT_TRUE(matched(".missing .a ~ .b", "<div><p class='a'>a</p><p class='b' id='b'>b</p></div>").empty());
}

// Type selectors match HTML elements case-insensitively (Selectors 4 §5.1).
// The parser kept `LI` verbatim while the HTML parser lowercases every tag, so
// an uppercase type selector -- ordinary in older stylesheets -- matched nothing.
TEST_F(StructuralSelectorTest, TypeSelectorsAreCaseInsensitive) {
    EXPECT_EQ(matched("LI:first-child", kList), (Ids{"a"}));
    EXPECT_EQ(matched("Ul > li:last-child", kList), (Ids{"e"}));
    EXPECT_TRUE(matched("li:not(LI)", kList).empty());
}

/// --- Attribute selectors (T-CSS-ATTRIBUTE-SELECTORS-1) ------------------------
//
// These used to be dropped whole, and before THAT the tokenizer threw away `[`,
// `]`, `=` and quotes, so `[dir=rtl] .x` arrived as `dir rtl .x` and styled
// every `.x` on the page and `:not([hidden])` became `:not(hidden)`. Those two
// shapes are kept below as positive cases: each must now match what it says and
// nothing more.
TEST_F(StructuralSelectorTest, AnAttributeSelectorMatchesWhatItSaysAndNothingMore) {
    const char* kBody =
        "<div dir='rtl'><p class='x' id='inside'>a</p></div><p class='x' id='outside'>b</p>"
        "<p class='x' id='hidden' hidden>c</p>";
    EXPECT_EQ(matched("[dir=rtl] .x", kBody), (Ids{"inside"})) << "the tail `.x` was applied on its own";
    EXPECT_EQ(matched("[dir=\"rtl\"] .x", kBody), (Ids{"inside"}));
    EXPECT_EQ(matched("p:not([hidden])", kBody), (Ids{"inside", "outside"}))
        << "`:not([hidden])` must not degrade to `:not(hidden)`";
    EXPECT_TRUE(matched("[role=tab] > *", kBody).empty()) << "no element has role=tab";
}

TEST_F(StructuralSelectorTest, PresenceMatchesAnyValueIncludingEmpty) {
    const char* kBody =
        "<p id='bare' data-x>a</p><p id='empty' data-x=''>b</p><p id='valued' data-x='1'>c</p><p id='none'>d</p>";
    EXPECT_EQ(matched("[data-x]", kBody), (Ids{"bare", "empty", "valued"}));
    EXPECT_EQ(matched("p[data-x]", kBody), (Ids{"bare", "empty", "valued"}));
    // HTML attribute names are ASCII case-insensitive.
    EXPECT_EQ(matched("[DATA-X]", kBody), (Ids{"bare", "empty", "valued"}));
    EXPECT_EQ(matched("[ data-x ]", kBody), (Ids{"bare", "empty", "valued"})) << "whitespace inside the brackets";
}

TEST_F(StructuralSelectorTest, ExactValueMatchesUnquotedAndQuotedAlike) {
    const char* kBody =
        "<input id='box' type='checkbox'><input id='radio' type='radio'><input id='upper' type='CheckBox'>";
    EXPECT_EQ(matched("[type=checkbox]", kBody), (Ids{"box"}));
    EXPECT_EQ(matched("[type=\"checkbox\"]", kBody), (Ids{"box"}));
    EXPECT_EQ(matched("[type='checkbox']", kBody), (Ids{"box"}));
    EXPECT_EQ(matched("input[type = checkbox]", kBody), (Ids{"box"}));
    // Values compare case-sensitively unless the `i` flag says otherwise.
    EXPECT_EQ(matched("[type=checkbox i]", kBody), (Ids{"box", "upper"}));
    EXPECT_EQ(matched("[type=\"CHECKBOX\"i]", kBody), (Ids{"box", "upper"}));
    EXPECT_EQ(matched("[type=checkbox s]", kBody), (Ids{"box"}));
    EXPECT_TRUE(matched("[type=check]", kBody).empty()) << "`=` is not a prefix match";
}

// The other operators fall out of the same parser and matcher, so each has its
// own case, including the spec's empty-value rule: `^=`, `$=`, `*=` and `~=`
// with an empty value match NOTHING (otherwise `[a^=""]` would be `[a]`).
TEST_F(StructuralSelectorTest, EachValueOperatorMatchesPerSpec) {
    const char* kBody =
        "<p id='one' data-v='alpha beta'>1</p>"
        "<p id='two' data-v='alpha-beta'>2</p>"
        "<p id='three' data-v='beta'>3</p>"
        "<p id='four' data-v=''>4</p>";
    EXPECT_EQ(matched("[data-v~=beta]", kBody), (Ids{"one", "three"}));
    EXPECT_TRUE(matched("[data-v~=\"alpha beta\"]", kBody).empty()) << "a `~=` value with whitespace matches nothing";
    EXPECT_EQ(matched("[data-v|=alpha]", kBody), (Ids{"two"}));
    EXPECT_EQ(matched("[data-v|=beta]", kBody), (Ids{"three"}));
    EXPECT_EQ(matched("[data-v^=alpha]", kBody), (Ids{"one", "two"}));
    EXPECT_EQ(matched("[data-v$=beta]", kBody), (Ids{"one", "two", "three"}));
    EXPECT_EQ(matched("[data-v*=ha-b]", kBody), (Ids{"two"}));
    EXPECT_EQ(matched("[data-v^=ALPHA i]", kBody), (Ids{"one", "two"}));
    for (const char* empty : {"[data-v^=\"\"]", "[data-v$=\"\"]", "[data-v*=\"\"]", "[data-v~=\"\"]"}) {
        EXPECT_TRUE(matched(empty, kBody).empty()) << empty << " must match nothing";
    }
    EXPECT_EQ(matched("[data-v=\"\"]", kBody), (Ids{"four"})) << "but `=` with an empty value is an ordinary match";
}

TEST_F(StructuralSelectorTest, AttributeSelectorsWorkInsideHasAndNot) {
    const char* kBody =
        "<div class='c' id='open'><input type='checkbox' checked><div>x</div></div>"
        "<div class='c' id='radio'><input type='radio' checked><div>y</div></div>"
        "<div class='c' id='shut'><input type='checkbox'><div>z</div></div>";
    EXPECT_EQ(matched(".c:has(>input[type=checkbox]:checked)", kBody), (Ids{"open"}));
    EXPECT_EQ(matched(".c:has([type=radio])", kBody), (Ids{"radio"}));
    EXPECT_EQ(matched(".c:not(:has([type=radio]))", kBody), (Ids{"open", "shut"}));
    EXPECT_EQ(matched("div:not([class])", "<div id='bare'>a</div><div class='k' id='classed'>b</div>"), (Ids{"bare"}));
}

// A selector this engine cannot evaluate still drops ONLY its own rule: an
// operator it does not know, a number where a value belongs, a namespace
// prefix, an unknown flag, a missing value, an unclosed bracket.
TEST_F(StructuralSelectorTest, AnUnsupportedAttributeFormDropsOnlyItsOwnRule) {
    const char* kBody = "<p id='p' data-x='1' width='100'>a</p>";
    for (const char* bad : {"[data-x%=1]", "[width=100]", "[xlink|data-x]", "[data-x=\"1\" q]", "[data-x=]",
                            "[data-x==1]", "[data-x ^ = 1]", "[=1]"}) {
        EXPECT_TRUE(matched(bad, kBody).empty()) << bad << " must drop its rule";
    }
    Parser parser("[data-x%=1] { color: red } [data-x=1 { color: red } .b { color: blue } [data-x] { color: green }");
    auto sheet = parser.parse();
    ASSERT_FALSE(sheet.rules.empty());
    ASSERT_FALSE(sheet.rules.back().selectors.at(0).parts.at(0).attributes.empty());
    EXPECT_EQ(sheet.rules.back().selectors.at(0).parts.at(0).attributes.at(0).name, "data-x")
        << "the rules after a malformed bracket must survive";
}

// An attribute selector weighs as a class (Selectors 4 §17), inside `:not()`
// too, since `:not()` takes its argument's weight.
TEST(StructuralSelectorSpecificityTest, AnAttributeSelectorWeighsAsAClass) {
    Parser parser(
        "[type=checkbox] { color: red } .x { color: blue } p:not([hidden]) { color: red } p.x { color: blue }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 4u);
    EXPECT_EQ(sheet.rules[0].selectors[0].specificity(), sheet.rules[1].selectors[0].specificity());
    EXPECT_EQ(sheet.rules[2].selectors[0].specificity(), sheet.rules[3].selectors[0].specificity());
}

// The seznam.cz feed card, rules and markup verbatim from the page (S012 probe
// 2 row Q). Each card is closed by its base rule and opened by a `:has()` whose
// argument carries `[type=checkbox]`; with that rule dropped every card on the
// page painted as an empty frame.
TEST(AttributeSelectorPipelineTest, TheSeznamFeedCardOpens) {
    Hummingbird::Core::ArenaAllocator arena(65536);
    Hummingbird::Html::Parser html_parser(
        arena,
        "<html><body><div class=\"atm-collapsible\" style=\"display:inline-block\"><input type=\"checkbox\" "
        "hidden=\"\" checked=\"\"><div class=\"atm-collapsible-content\">FEED ARTICLE TEXT</div></div>"
        "</body></html>");
    auto parsed = html_parser.parse();
    ASSERT_NE(parsed.dom, nullptr);
    Parser css_parser(
        ".atm-collapsible .atm-collapsible-content{min-height:0;max-height:0;overflow:hidden;opacity:0}\n"
        ".atm-collapsible:has(>input[type=checkbox]:checked) .atm-collapsible-content{max-height:none;opacity:1}");
    auto sheet = css_parser.parse();
    ASSERT_EQ(sheet.rules.size(), 2u) << "the opening rule was dropped";
    StyleEngine engine;
    engine.apply(sheet, parsed.dom.get());

    const Element* content = nullptr;
    std::vector<const Node*> stack{parsed.dom.get()};
    while (!stack.empty() && !content) {
        const Node* node = stack.back();
        stack.pop_back();
        if (const auto* element = dynamic_cast<const Element*>(node)) {
            const auto* cls = element->find_attribute("class");
            if (cls && *cls == "atm-collapsible-content") content = element;
        }
        for (const auto& child : node->get_children()) stack.push_back(child.get());
    }
    ASSERT_NE(content, nullptr);
    const auto style = content->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_FLOAT_EQ(style->opacity, 1.0f) << "the card stayed transparent: its opening rule did not apply";
    EXPECT_FALSE(style->max_height.has_value()) << "the card stayed clamped to max-height:0";
}
