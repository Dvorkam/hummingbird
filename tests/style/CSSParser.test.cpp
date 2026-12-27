#include "style/parser/CssParser.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "html/HtmlTagNames.h"
#include "style/parser/CssValueUtils.h"
#include "style/registry/CssPropertyRegistry.h"
#include "style/types/ComputedStyle.h"
#include "style/types/GridLimits.h"
#include "style/types/NestingLimit.h"

using namespace Hummingbird::Css;

TEST(CSSParserTest, ParsesSingleRule) {
    Parser parser("div { color: red; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& rule = sheet.rules[0];
    ASSERT_EQ(rule.selectors.size(), 1u);
    ASSERT_EQ(rule.selectors[0].parts.size(), 1u);
    const auto& part = rule.selectors[0].parts[0];
    EXPECT_EQ(part.tag, Hummingbird::Html::TagNames::Div);
    EXPECT_TRUE(part.id.empty());
    EXPECT_TRUE(part.classes.empty());
    ASSERT_EQ(rule.declarations.size(), 1u);
    EXPECT_EQ(rule.declarations[0].property, Property::Color);
    EXPECT_EQ(rule.declarations[0].value.type, Value::Type::Color);
    EXPECT_EQ(rule.declarations[0].value.color.r, 255);
    EXPECT_EQ(rule.declarations[0].value.color.g, 0);
    EXPECT_EQ(rule.declarations[0].value.color.b, 0);
}

TEST(CSSParserTest, KeepsEmAndRemAsDistinctLengthUnits) {
    Parser parser(".local { width: 2em; } .root { height: 1.5rem; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 2u);
    ASSERT_EQ(sheet.rules[0].declarations.size(), 1u);
    ASSERT_EQ(sheet.rules[1].declarations.size(), 1u);

    const auto& em = sheet.rules[0].declarations[0].value;
    ASSERT_EQ(em.type, Value::Type::Length);
    EXPECT_FLOAT_EQ(em.length.value, 2.0f);
    EXPECT_EQ(em.length.unit, Unit::Em);

    const auto& rem = sheet.rules[1].declarations[0].value;
    ASSERT_EQ(rem.type, Value::Type::Length);
    EXPECT_FLOAT_EQ(rem.length.value, 1.5f);
    EXPECT_EQ(rem.length.unit, Unit::Rem);
}

TEST(CSSParserTest, ParsesFontFaceRule) {
    Parser parser(
        "@font-face { font-family: \"My Icons\"; "
        "src: url(fonts/icons.woff2) format(\"woff2\"), url(fonts/icons.ttf) format(\"truetype\"); }");
    auto sheet = parser.parse();
    // The @font-face must not leak as a style rule.
    EXPECT_TRUE(sheet.rules.empty());
    ASSERT_EQ(sheet.font_faces.size(), 1u);
    const auto& face = sheet.font_faces[0];
    EXPECT_EQ(face.family, "my icons");
    ASSERT_EQ(face.sources.size(), 2u);
    EXPECT_EQ(face.sources[0].url, "fonts/icons.woff2");
    EXPECT_EQ(face.sources[0].format, "woff2");
    EXPECT_EQ(face.sources[1].url, "fonts/icons.ttf");
    EXPECT_EQ(face.sources[1].format, "truetype");
}

TEST(CSSParserTest, FontFaceFormatInferredFromExtension) {
    Parser parser("@font-face { font-family: myfont; src: url(a/b/thing.otf); }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.font_faces.size(), 1u);
    EXPECT_EQ(sheet.font_faces[0].family, "myfont");
    ASSERT_EQ(sheet.font_faces[0].sources.size(), 1u);
    EXPECT_EQ(sheet.font_faces[0].sources[0].format, "opentype");
}

TEST(CSSParserTest, FollowingRuleStillParsesAfterFontFace) {
    Parser parser("@font-face { font-family: f; src: url(f.ttf); } div { color: red; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.font_faces.size(), 1u);
    ASSERT_EQ(sheet.rules.size(), 1u);
    EXPECT_EQ(sheet.rules[0].declarations[0].property, Property::Color);
}

TEST(CSSParserTest, ParsesSelectorList) {
    Parser parser("h1, h2, .title { margin: 10px; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& rule = sheet.rules[0];
    ASSERT_EQ(rule.selectors.size(), 3u);
    ASSERT_EQ(rule.selectors[0].parts.size(), 1u);
    ASSERT_EQ(rule.selectors[1].parts.size(), 1u);
    ASSERT_EQ(rule.selectors[2].parts.size(), 1u);
    EXPECT_EQ(rule.selectors[0].parts[0].tag, Hummingbird::Html::TagNames::H1);
    EXPECT_TRUE(rule.selectors[0].parts[0].classes.empty());
    EXPECT_EQ(rule.selectors[1].parts[0].tag, Hummingbird::Html::TagNames::H2);
    EXPECT_TRUE(rule.selectors[1].parts[0].classes.empty());
    ASSERT_EQ(rule.selectors[2].parts[0].classes.size(), 1u);
    EXPECT_TRUE(rule.selectors[2].parts[0].tag.empty());
    EXPECT_EQ(rule.selectors[2].parts[0].classes[0], "title");
    ASSERT_EQ(rule.declarations.size(), 4u);
    EXPECT_EQ(rule.declarations[0].property, Property::MarginTop);
    EXPECT_EQ(rule.declarations[1].property, Property::MarginRight);
    EXPECT_EQ(rule.declarations[2].property, Property::MarginBottom);
    EXPECT_EQ(rule.declarations[3].property, Property::MarginLeft);
    for (const auto& decl : rule.declarations) {
        EXPECT_EQ(decl.value.type, Value::Type::Length);
        EXPECT_FLOAT_EQ(decl.value.length.value, 10.0f);
        EXPECT_EQ(decl.value.length.unit, Unit::Px);
    }
}

TEST(CSSParserTest, ParsesCompoundSelector) {
    Parser parser("div.note#main { color: red; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& rule = sheet.rules[0];
    ASSERT_EQ(rule.selectors.size(), 1u);
    ASSERT_EQ(rule.selectors[0].parts.size(), 1u);
    const auto& part = rule.selectors[0].parts[0];
    EXPECT_EQ(part.tag, Hummingbird::Html::TagNames::Div);
    EXPECT_EQ(part.id, "main");
    ASSERT_EQ(part.classes.size(), 1u);
    EXPECT_EQ(part.classes[0], "note");
}

TEST(CSSParserTest, ParsesUniversalSelector) {
    Parser parser("* { color: red; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& rule = sheet.rules[0];
    ASSERT_EQ(rule.selectors.size(), 1u);
    ASSERT_EQ(rule.selectors[0].parts.size(), 1u);
    EXPECT_EQ(rule.selectors[0].parts[0].tag, "*");
}

TEST(CSSParserTest, ParsesDescendantSelector) {
    Parser parser("div .note { color: red; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& rule = sheet.rules[0];
    ASSERT_EQ(rule.selectors.size(), 1u);
    ASSERT_EQ(rule.selectors[0].parts.size(), 2u);
    ASSERT_EQ(rule.selectors[0].combinators.size(), 1u);
    EXPECT_EQ(rule.selectors[0].combinators[0], Selector::Combinator::Descendant);
    EXPECT_EQ(rule.selectors[0].parts[0].tag, Hummingbird::Html::TagNames::Div);
    ASSERT_EQ(rule.selectors[0].parts[1].classes.size(), 1u);
    EXPECT_EQ(rule.selectors[0].parts[1].classes[0], "note");
}

TEST(CSSParserTest, ParsesChildSelector) {
    Parser parser("div > .note { color: red; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& rule = sheet.rules[0];
    ASSERT_EQ(rule.selectors.size(), 1u);
    ASSERT_EQ(rule.selectors[0].parts.size(), 2u);
    ASSERT_EQ(rule.selectors[0].combinators.size(), 1u);
    EXPECT_EQ(rule.selectors[0].combinators[0], Selector::Combinator::Child);
    EXPECT_EQ(rule.selectors[0].parts[0].tag, Hummingbird::Html::TagNames::Div);
    ASSERT_EQ(rule.selectors[0].parts[1].classes.size(), 1u);
    EXPECT_EQ(rule.selectors[0].parts[1].classes[0], "note");
}

TEST(CSSParserTest, ParsesAdjacentSiblingSelector) {
    Parser parser("div + .note { color: red; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& rule = sheet.rules[0];
    ASSERT_EQ(rule.selectors.size(), 1u);
    ASSERT_EQ(rule.selectors[0].parts.size(), 2u);
    ASSERT_EQ(rule.selectors[0].combinators.size(), 1u);
    EXPECT_EQ(rule.selectors[0].combinators[0], Selector::Combinator::NextSibling);
    EXPECT_EQ(rule.selectors[0].parts[0].tag, Hummingbird::Html::TagNames::Div);
    ASSERT_EQ(rule.selectors[0].parts[1].classes.size(), 1u);
    EXPECT_EQ(rule.selectors[0].parts[1].classes[0], "note");
}

TEST(CSSParserTest, ParsesGeneralSiblingSelectorWithoutWhitespace) {
    // DDG: .search__input:focus~.search__button { background-color: #5b9e4d }
    Parser parser(".search__input:focus~.search__button { color: red; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& rule = sheet.rules[0];
    ASSERT_EQ(rule.selectors.size(), 1u);
    ASSERT_EQ(rule.selectors[0].parts.size(), 2u);
    ASSERT_EQ(rule.selectors[0].combinators.size(), 1u);
    EXPECT_EQ(rule.selectors[0].combinators[0], Selector::Combinator::SubsequentSibling);
    ASSERT_EQ(rule.selectors[0].parts[0].classes.size(), 1u);
    EXPECT_EQ(rule.selectors[0].parts[0].classes[0], "search__input");
    ASSERT_EQ(rule.selectors[0].parts[0].pseudo_classes.size(), 1u);
    EXPECT_EQ(rule.selectors[0].parts[0].pseudo_classes[0].type, SelectorPart::PseudoClass::Focus);
    ASSERT_EQ(rule.selectors[0].parts[1].classes.size(), 1u);
    EXPECT_EQ(rule.selectors[0].parts[1].classes[0], "search__button");
}

TEST(CSSParserTest, PlusBeforeNumberStaysANumericValue) {
    Parser parser("div { margin-left: +4px; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    ASSERT_EQ(sheet.rules[0].declarations.size(), 1u);
    ASSERT_EQ(sheet.rules[0].declarations[0].value.type, Value::Type::Length);
    EXPECT_FLOAT_EQ(sheet.rules[0].declarations[0].value.length.value, 4.0f);
}

TEST(CSSParserTest, ParsesImportantFlag) {
    Parser parser("div { color: red !important; width: 10px; margin: 4px ! IMPORTANT; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    // color + width + margin expanded to 4 edges
    ASSERT_EQ(decls.size(), 6u);
    EXPECT_EQ(decls[0].property, Property::Color);
    EXPECT_TRUE(decls[0].important);
    ASSERT_EQ(decls[0].value.type, Value::Type::Color);
    EXPECT_EQ(decls[0].value.color.r, 255);
    EXPECT_FALSE(decls[1].important);
    // Shorthand expansion carries importance to every edge (whitespace after
    // the bang and uppercase keyword are both legal CSS).
    for (size_t i = 2; i < 6; ++i) {
        EXPECT_TRUE(decls[i].important) << "margin edge " << i;
        EXPECT_FLOAT_EQ(decls[i].value.length.value, 4.0f);
    }
}

TEST(CSSParserTest, ImportantOnFontFamilyDoesNotJoinTheList) {
    Parser parser("div { font-family: Arial, sans-serif !important; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    ASSERT_EQ(sheet.rules[0].declarations.size(), 1u);
    const auto& decl = sheet.rules[0].declarations[0];
    EXPECT_TRUE(decl.important);
    EXPECT_EQ(decl.value.ident, "arial,sans-serif");
}

TEST(CSSParserTest, FontFamilyPreservesWholeValueVarExpression) {
    Parser parser("div { font-family: var(--font-family-montserrat); }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    ASSERT_EQ(sheet.rules[0].declarations.size(), 1u);
    const auto& decl = sheet.rules[0].declarations[0];
    EXPECT_EQ(decl.property, Property::FontFamily);
    EXPECT_EQ(decl.value.type, Value::Type::PendingSubstitution);
    EXPECT_EQ(decl.value.substitution_source, Property::FontFamily);
    EXPECT_EQ(decl.value.ident, "var(--font-family-montserrat)");
}

TEST(CSSParserTest, FontFamilyPreservesNestedVarFallback) {
    Parser parser("div { font-family: var(--headline-font-family, var(--font-family-georgia)); }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    ASSERT_EQ(sheet.rules[0].declarations.size(), 1u);
    const auto& decl = sheet.rules[0].declarations[0];
    EXPECT_EQ(decl.property, Property::FontFamily);
    EXPECT_EQ(decl.value.type, Value::Type::PendingSubstitution);
    EXPECT_EQ(decl.value.ident, "var(--headline-font-family, var(--font-family-georgia))");
}

TEST(CSSParserTest, ImportantOnCustomPropertyIsStripped) {
    Parser parser("div { --accent: #ff0000 !important; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    ASSERT_EQ(sheet.rules[0].declarations.size(), 1u);
    const auto& decl = sheet.rules[0].declarations[0];
    EXPECT_TRUE(decl.important);
    EXPECT_EQ(decl.value.ident, "#ff0000");
}

TEST(CSSParserTest, BangWithoutImportantIsIgnored) {
    Parser parser("div { color: red !banana; width: 10px; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 2u);
    EXPECT_FALSE(decls[0].important);
    EXPECT_FALSE(decls[1].important);
}

TEST(CSSParserTest, ParsesPseudoClassSelector) {
    Parser parser("input:focus, button:hover, button:active { color: red; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& selectors = sheet.rules[0].selectors;
    ASSERT_EQ(selectors.size(), 3u);

    ASSERT_EQ(selectors[0].parts.size(), 1u);
    EXPECT_EQ(selectors[0].parts[0].tag, "input");
    ASSERT_EQ(selectors[0].parts[0].pseudo_classes.size(), 1u);
    EXPECT_EQ(selectors[0].parts[0].pseudo_classes[0].type, SelectorPart::PseudoClass::Focus);

    ASSERT_EQ(selectors[1].parts.size(), 1u);
    EXPECT_EQ(selectors[1].parts[0].tag, "button");
    ASSERT_EQ(selectors[1].parts[0].pseudo_classes.size(), 1u);
    EXPECT_EQ(selectors[1].parts[0].pseudo_classes[0].type, SelectorPart::PseudoClass::Hover);

    ASSERT_EQ(selectors[2].parts.size(), 1u);
    EXPECT_EQ(selectors[2].parts[0].tag, "button");
    ASSERT_EQ(selectors[2].parts[0].pseudo_classes.size(), 1u);
    EXPECT_EQ(selectors[2].parts[0].pseudo_classes[0].type, SelectorPart::PseudoClass::Active);
}

TEST(CSSParserTest, ParsesHexColor) {
    Parser parser("div { color: #abc; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& rule = sheet.rules[0];
    ASSERT_EQ(rule.declarations.size(), 1u);
    EXPECT_EQ(rule.declarations[0].property, Property::Color);
    ASSERT_EQ(rule.declarations[0].value.type, Value::Type::Color);
    EXPECT_EQ(rule.declarations[0].value.color.r, 170);
    EXPECT_EQ(rule.declarations[0].value.color.g, 187);
    EXPECT_EQ(rule.declarations[0].value.color.b, 204);
}

TEST(CSSParserTest, ParsesFullHexColorWithDigits) {
    Parser parser("div { color: #99cc99; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& rule = sheet.rules[0];
    ASSERT_EQ(rule.declarations.size(), 1u);
    EXPECT_EQ(rule.declarations[0].property, Property::Color);
    ASSERT_EQ(rule.declarations[0].value.type, Value::Type::Color);
    EXPECT_EQ(rule.declarations[0].value.color.r, 0x99);
    EXPECT_EQ(rule.declarations[0].value.color.g, 0xcc);
    EXPECT_EQ(rule.declarations[0].value.color.b, 0x99);
}

TEST(CSSParserTest, ParsesPercentLengths) {
    Parser parser("div { width: 70%; top: 24%; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 2u);

    EXPECT_EQ(decls[0].property, Property::Width);
    ASSERT_EQ(decls[0].value.type, Value::Type::Length);
    EXPECT_FLOAT_EQ(decls[0].value.length.value, 70.0f);
    EXPECT_EQ(decls[0].value.length.unit, Unit::Percent);

    EXPECT_EQ(decls[1].property, Property::Top);
    ASSERT_EQ(decls[1].value.type, Value::Type::Length);
    EXPECT_FLOAT_EQ(decls[1].value.length.value, 24.0f);
    EXPECT_EQ(decls[1].value.length.unit, Unit::Percent);
}

// `overflow` is a shorthand over two axes, so it expands at parse time the way
// `margin` does. It used to survive as a single `Property::Overflow` that the
// apply hook copied to both axes, which silently discarded the second value of
// `overflow: hidden auto`.
TEST(CSSParserTest, ParsesOverflowProperties) {
    Parser parser("div { overflow: hidden; overflow-y: scroll; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 3u);

    EXPECT_EQ(decls[0].property, Property::OverflowX);
    EXPECT_EQ(decls[0].value.ident, "hidden");
    EXPECT_EQ(decls[1].property, Property::OverflowY);
    EXPECT_EQ(decls[1].value.ident, "hidden");

    // The longhand that follows overrides the axis it names, and only that one.
    EXPECT_EQ(decls[2].property, Property::OverflowY);
    EXPECT_EQ(decls[2].value.ident, "scroll");
}

// The two-value form, which is the one the shorthand existed to break.
TEST(CSSParserTest, TheOverflowShorthandKeepsBothValues) {
    Parser parser("div { overflow: hidden auto; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 2u);

    EXPECT_EQ(decls[0].property, Property::OverflowX);
    EXPECT_EQ(decls[0].value.ident, "hidden");
    EXPECT_EQ(decls[1].property, Property::OverflowY);
    EXPECT_EQ(decls[1].value.ident, "auto");
}

TEST(CSSParserTest, ParsesCursorProperty) {
    Parser parser("a { cursor: pointer; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 1u);

    EXPECT_EQ(decls[0].property, Property::Cursor);
    ASSERT_EQ(decls[0].value.type, Value::Type::Identifier);
    EXPECT_EQ(decls[0].value.ident, "pointer");
}

TEST(CSSParserTest, ParsesVerticalAlignProperty) {
    Parser parser("span { vertical-align: middle; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 1u);

    EXPECT_EQ(decls[0].property, Property::VerticalAlign);
    ASSERT_EQ(decls[0].value.type, Value::Type::Identifier);
    EXPECT_EQ(decls[0].value.ident, "middle");
}

TEST(CSSParserTest, RecognizesAnimationPropertiesAsNoOps) {
    // transition/transform-origin are recognized (not warned) but inert (T-ANIM-1).
    Parser parser(
        "div { transition: opacity 0.3s ease; transition-delay: 100ms; transform-origin: center; color: red; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    // None of the animation properties are reported as unsupported.
    EXPECT_TRUE(sheet.unknown_properties.empty());
    // The real property (color) still applies alongside them.
    bool has_color = false;
    for (const auto& decl : sheet.rules[0].declarations) {
        if (decl.property == Property::Color) has_color = true;
    }
    EXPECT_TRUE(has_color);
}

TEST(CSSParserTest, ParsesCalcPercentMinusPx) {
    Parser parser("div { width: calc(100% - 14px); }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 1u);
    EXPECT_EQ(decls[0].property, Property::Width);
    ASSERT_EQ(decls[0].value.type, Value::Type::Calc);
    EXPECT_FLOAT_EQ(decls[0].value.calc.percent, 100.0f);
    EXPECT_FLOAT_EQ(decls[0].value.calc.px, -14.0f);
    EXPECT_TRUE(decls[0].value.calc.has_percent);
}

TEST(CSSParserTest, ParsesCalcPercentPlusPx) {
    Parser parser("div { max-width: calc(50% + 8px); }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& value = sheet.rules[0].declarations[0].value;
    ASSERT_EQ(value.type, Value::Type::Calc);
    EXPECT_FLOAT_EQ(value.calc.percent, 50.0f);
    EXPECT_FLOAT_EQ(value.calc.px, 8.0f);
}

TEST(CSSParserTest, DropsUnsupportedCalcMultiplication) {
    Parser parser("div { width: calc(100% - 2*6px); }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    // Multiplication is outside the supported subset, so no calc value is emitted.
    for (const auto& decl : sheet.rules[0].declarations) {
        EXPECT_NE(decl.value.type, Value::Type::Calc);
    }
}

// T-CSS-VIEWPORT-UNITS-1. A declaration the engine cannot use is INVALID and
// must be dropped at parse time, so the valid declaration written before it as
// a fallback still applies. Kept, it won the cascade and then set nothing:
// `.ribbon{width:100%;width:100vw}` left novinky.cz's fixed header with no
// width at all.
TEST(CSSParserTest, AnUnknownUnitDropsTheDeclarationAndKeepsTheFallback) {
    Parser parser(
        "div { width: 100%; width: 10qq; margin: 5px; margin: 1qq 2px; height: 10px; height: calc(2 * 6px); }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    std::vector<Property> properties;
    for (const auto& decl : decls) {
        properties.push_back(decl.property);
        EXPECT_FALSE(decl.value.type == Value::Type::Length && decl.value.length.unit == Unit::Unknown)
            << "an unknown unit reached the cascade";
        EXPECT_FALSE(decl.value.type == Value::Type::Identifier && decl.value.ident == "calc")
            << "an unsupported calc() reached the cascade";
    }
    EXPECT_EQ(std::count(properties.begin(), properties.end(), Property::Width), 1) << "only width: 100% survives";
    EXPECT_EQ(std::count(properties.begin(), properties.end(), Property::MarginLeft), 1)
        << "the whole shorthand is dropped, not just its bad part";
    EXPECT_EQ(std::count(properties.begin(), properties.end(), Property::Height), 1);
    ASSERT_FALSE(decls.empty());
    EXPECT_EQ(decls[0].property, Property::Width);
    EXPECT_EQ(decls[0].value.length.unit, Unit::Percent);
}

TEST(CSSParserTest, ParsesTheViewportUnits) {
    Parser parser("div { width: 100vw; height: 50VH; min-width: 10vmin; max-width: 20vmax; min-height: 100dvh; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 5u);
    EXPECT_EQ(decls[0].value.length.unit, Unit::Vw);
    EXPECT_EQ(decls[1].value.length.unit, Unit::Vh) << "units are case-insensitive";
    EXPECT_EQ(decls[2].value.length.unit, Unit::Vmin);
    EXPECT_EQ(decls[3].value.length.unit, Unit::Vmax);
    EXPECT_EQ(decls[4].value.length.unit, Unit::Vh) << "a desktop window's dynamic viewport is its viewport";
}

// A VALID unit that is not a length (time, angle, ...) keeps its declaration:
// it is valid CSS and must still win the cascade. Dropping these would have
// thrown away every `transition` and `rotate()` on seznam.cz (seen in the
// first live run of this change).
TEST(CSSParserTest, AValidNonLengthUnitKeepsItsDeclaration) {
    Parser parser("div { transition: opacity .4s ease; transform: rotate(180deg); width: 1ch; height: 2pt; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    std::vector<Property> properties;
    for (const auto& decl : sheet.rules[0].declarations) {
        properties.push_back(decl.property);
    }
    EXPECT_NE(std::find(properties.begin(), properties.end(), Property::Transition), properties.end());
    EXPECT_NE(std::find(properties.begin(), properties.end(), Property::Transform), properties.end());
    EXPECT_EQ(std::find(properties.begin(), properties.end(), Property::Width), properties.end())
        << "ch is a length unit this engine cannot resolve: dropped";
    EXPECT_NE(std::find(properties.begin(), properties.end(), Property::Height), properties.end())
        << "pt is a physical unit and resolves";
}

// calc() terms in em, rem and the viewport units are kept per unit for the
// cascade to resolve; seznam.cz's `calc(100vh - 3.1875rem - .75rem)`, verbatim.
TEST(CSSParserTest, CalcKeepsRelativeTermsForTheCascade) {
    Parser parser("div { height: calc(100vh - 3.1875rem - .75rem); }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& value = sheet.rules[0].declarations.at(0).value;
    ASSERT_EQ(value.type, Value::Type::Calc);
    EXPECT_FLOAT_EQ(value.calc.px, 0.0f);
    EXPECT_FLOAT_EQ(value.calc.relative[static_cast<std::size_t>(Unit::Vh)], 100.0f);
    EXPECT_FLOAT_EQ(value.calc.relative[static_cast<std::size_t>(Unit::Rem)], -3.9375f);
}

TEST(CSSParserTest, ParsesLegacyClipRect) {
    // Comma- and space-separated forms both arrive without parens/commas.
    Parser parser("span { clip: rect(1px, 2px, 3px, 4px); }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 1u);

    EXPECT_EQ(decls[0].property, Property::Clip);
    ASSERT_EQ(decls[0].value.type, Value::Type::Clip);
    const auto& clip = decls[0].value.clip;
    ASSERT_TRUE(clip.top && clip.right && clip.bottom && clip.left);
    EXPECT_FLOAT_EQ(clip.top->value, 1.0f);
    EXPECT_FLOAT_EQ(clip.right->value, 2.0f);
    EXPECT_FLOAT_EQ(clip.bottom->value, 3.0f);
    EXPECT_FLOAT_EQ(clip.left->value, 4.0f);
}

TEST(CSSParserTest, ParsesClipRectWithAutoEdges) {
    Parser parser("span { clip: rect(auto, auto, 5px, auto); }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& clip = sheet.rules[0].declarations[0].value.clip;
    EXPECT_FALSE(clip.top.has_value());
    EXPECT_FALSE(clip.right.has_value());
    ASSERT_TRUE(clip.bottom.has_value());
    EXPECT_FLOAT_EQ(clip.bottom->value, 5.0f);
    EXPECT_FALSE(clip.left.has_value());
}

TEST(CSSParserTest, ParsesBoxShadowProperty) {
    Parser parser("div { box-shadow: 2px 4px 6px #000; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 1u);

    EXPECT_EQ(decls[0].property, Property::BoxShadow);
    ASSERT_EQ(decls[0].value.type, Value::Type::Shadow);
    EXPECT_FLOAT_EQ(decls[0].value.shadow.offset_x.value, 2.0f);
    EXPECT_EQ(decls[0].value.shadow.offset_x.unit, Unit::Px);
    EXPECT_FLOAT_EQ(decls[0].value.shadow.offset_y.value, 4.0f);
    EXPECT_EQ(decls[0].value.shadow.offset_y.unit, Unit::Px);
    EXPECT_FLOAT_EQ(decls[0].value.shadow.blur.value, 6.0f);
    EXPECT_EQ(decls[0].value.shadow.blur.unit, Unit::Px);
    EXPECT_EQ(decls[0].value.shadow.color.r, 0);
    EXPECT_EQ(decls[0].value.shadow.color.g, 0);
    EXPECT_EQ(decls[0].value.shadow.color.b, 0);
}

TEST(CSSParserTest, ParsesLeadingDotAndSignedNumbers) {
    Parser parser("div { padding: .75em; margin-left: -0.35em; right: 2px; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_GE(decls.size(), 6u);

    bool saw_padding_top = false;
    for (const auto& decl : decls) {
        if (decl.property != Property::PaddingTop) {
            continue;
        }
        ASSERT_EQ(decl.value.type, Value::Type::Length);
        EXPECT_FLOAT_EQ(decl.value.length.value, 0.75f);
        EXPECT_EQ(decl.value.length.unit, Unit::Em);
        saw_padding_top = true;
        break;
    }
    EXPECT_TRUE(saw_padding_top);

    bool saw_negative_margin = false;
    bool saw_right_px = false;
    for (const auto& decl : sheet.rules[0].declarations) {
        if (decl.property == Property::MarginLeft) {
            ASSERT_EQ(decl.value.type, Value::Type::Length);
            EXPECT_FLOAT_EQ(decl.value.length.value, -0.35f);
            EXPECT_EQ(decl.value.length.unit, Unit::Em);
            saw_negative_margin = true;
        }
        if (decl.property == Property::Right) {
            ASSERT_EQ(decl.value.type, Value::Type::Length);
            EXPECT_FLOAT_EQ(decl.value.length.value, 2.0f);
            EXPECT_EQ(decl.value.length.unit, Unit::Px);
            saw_right_px = true;
        }
    }
    EXPECT_TRUE(saw_negative_margin);
    EXPECT_TRUE(saw_right_px);
}

TEST(CSSParserTest, ParsesBackgroundColorAndShortHex) {
    Parser parser("div { color: #333; background-color: white; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& rule = sheet.rules[0];
    ASSERT_EQ(rule.declarations.size(), 2u);

    EXPECT_EQ(rule.declarations[0].property, Property::Color);
    ASSERT_EQ(rule.declarations[0].value.type, Value::Type::Color);
    EXPECT_EQ(rule.declarations[0].value.color.r, 51);
    EXPECT_EQ(rule.declarations[0].value.color.g, 51);
    EXPECT_EQ(rule.declarations[0].value.color.b, 51);

    EXPECT_EQ(rule.declarations[1].property, Property::BackgroundColor);
    ASSERT_EQ(rule.declarations[1].value.type, Value::Type::Color);
    EXPECT_EQ(rule.declarations[1].value.color.r, 255);
    EXPECT_EQ(rule.declarations[1].value.color.g, 255);
    EXPECT_EQ(rule.declarations[1].value.color.b, 255);
}

TEST(CSSParserTest, ParsesBackgroundImageUrl) {
    Parser parser("div { background-image: url(/img/logo.png); }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 1u);
    EXPECT_EQ(decls[0].property, Property::BackgroundImage);
    ASSERT_EQ(decls[0].value.type, Value::Type::Url);
    EXPECT_EQ(decls[0].value.ident, "/img/logo.png");
}

TEST(CSSParserTest, ParsesBorderSideShorthandIntoSideWidthDeclaration) {
    Parser parser("div { border-top: 3px solid #123456; border-left: 2px ridge #999; border-bottom: 4px solid #111; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;

    bool saw_top_width = false;
    bool saw_left_width = false;
    bool saw_bottom_width = false;
    bool saw_style = false;
    bool saw_color = false;
    bool saw_global_border_width = false;
    for (const auto& decl : decls) {
        if (decl.property == Property::BorderTopWidth) {
            ASSERT_EQ(decl.value.type, Value::Type::Length);
            EXPECT_FLOAT_EQ(decl.value.length.value, 3.0f);
            EXPECT_EQ(decl.value.length.unit, Unit::Px);
            saw_top_width = true;
        }
        if (decl.property == Property::BorderLeftWidth) {
            ASSERT_EQ(decl.value.type, Value::Type::Length);
            EXPECT_FLOAT_EQ(decl.value.length.value, 2.0f);
            EXPECT_EQ(decl.value.length.unit, Unit::Px);
            saw_left_width = true;
        }
        if (decl.property == Property::BorderBottomWidth) {
            ASSERT_EQ(decl.value.type, Value::Type::Length);
            EXPECT_FLOAT_EQ(decl.value.length.value, 4.0f);
            EXPECT_EQ(decl.value.length.unit, Unit::Px);
            saw_bottom_width = true;
        }
        if (decl.property == Property::BorderWidth) {
            saw_global_border_width = true;
        }
        // Each side shorthand sets ITS side's style and colour, never all four
        // (T-CSS-BORDER-STYLE-PER-SIDE-1).
        if (decl.property == Property::BorderLeftStyle) {
            EXPECT_EQ(decl.value.ident, "ridge");
            saw_style = true;
        }
        if (decl.property == Property::BorderLeftColor) {
            saw_color = true;
        }
        EXPECT_NE(decl.property, Property::BorderStyle) << "a side shorthand set the style of all four sides";
        EXPECT_NE(decl.property, Property::BorderColor) << "a side shorthand set the colour of all four sides";
    }

    EXPECT_TRUE(saw_top_width);
    EXPECT_TRUE(saw_left_width);
    EXPECT_TRUE(saw_bottom_width);
    EXPECT_TRUE(saw_style);
    EXPECT_TRUE(saw_color);
    EXPECT_FALSE(saw_global_border_width);
}

TEST(CSSParserTest, ParsesBorderSideWidthsWithoutCollapsingToGlobalBorderWidth) {
    Parser parser("div { border-top: 5px solid #224488; border-right-width: 3px; border-bottom: 2px inset #224488; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;

    bool saw_top = false;
    bool saw_right = false;
    bool saw_bottom = false;
    bool saw_global = false;
    for (const auto& decl : decls) {
        if (decl.property == Property::BorderTopWidth) {
            saw_top = true;
        }
        if (decl.property == Property::BorderRightWidth) {
            saw_right = true;
        }
        if (decl.property == Property::BorderBottomWidth) {
            saw_bottom = true;
        }
        if (decl.property == Property::BorderWidth) {
            saw_global = true;
        }
    }
    EXPECT_TRUE(saw_top);
    EXPECT_TRUE(saw_right);
    EXPECT_TRUE(saw_bottom);
    EXPECT_FALSE(saw_global);
}

TEST(CSSParserTest, ParsesFontShorthandIntoComponentDeclarations) {
    Parser parser("p { font: italic 700 20px/1.5 Roboto Mono, monospace; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;

    bool saw_style = false;
    bool saw_weight = false;
    bool saw_size = false;
    bool saw_line_height = false;
    bool saw_family = false;
    for (const auto& decl : decls) {
        if (decl.property == Property::FontStyle) {
            ASSERT_EQ(decl.value.type, Value::Type::Identifier);
            EXPECT_EQ(decl.value.ident, "italic");
            saw_style = true;
        }
        if (decl.property == Property::FontWeight) {
            ASSERT_EQ(decl.value.type, Value::Type::Number);
            EXPECT_FLOAT_EQ(decl.value.number, 700.0f);
            saw_weight = true;
        }
        if (decl.property == Property::FontSize) {
            ASSERT_EQ(decl.value.type, Value::Type::Length);
            EXPECT_FLOAT_EQ(decl.value.length.value, 20.0f);
            EXPECT_EQ(decl.value.length.unit, Unit::Px);
            saw_size = true;
        }
        if (decl.property == Property::LineHeight) {
            ASSERT_EQ(decl.value.type, Value::Type::Number);
            EXPECT_FLOAT_EQ(decl.value.number, 1.5f);
            saw_line_height = true;
        }
        if (decl.property == Property::FontFamily) {
            ASSERT_EQ(decl.value.type, Value::Type::Identifier);
            EXPECT_EQ(decl.value.ident, "Roboto Mono monospace");
            saw_family = true;
        }
        EXPECT_NE(decl.property, Property::Font);
    }

    EXPECT_TRUE(saw_style);
    EXPECT_TRUE(saw_weight);
    EXPECT_TRUE(saw_size);
    EXPECT_TRUE(saw_line_height);
    EXPECT_TRUE(saw_family);
}

TEST(CSSParserTest, ExpandsBackgroundShorthandForImages) {
    Parser parser("div { background: url(/img/logo.png) no-repeat center; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    bool has_image = false;
    bool has_repeat = false;
    bool has_position = false;
    for (const auto& decl : decls) {
        if (decl.property == Property::BackgroundImage) {
            has_image = true;
        } else if (decl.property == Property::BackgroundRepeat) {
            has_repeat = true;
        } else if (decl.property == Property::BackgroundPosition) {
            has_position = true;
        }
    }
    EXPECT_TRUE(has_image);
    EXPECT_TRUE(has_repeat);
    EXPECT_TRUE(has_position);
}

TEST(CSSParserTest, DedupesUnsupportedPropertyWarnings) {
    Parser parser("div { bogus: 1; bogus: 2; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    EXPECT_EQ(sheet.unknown_properties.size(), 1u);
    EXPECT_TRUE(sheet.unknown_properties.count("bogus"));
}

TEST(CSSParserTest, SilentlyIgnoresUnknownVendorPrefixedProperties) {
    Parser parser(
        "div { -webkit-user-select: none; -moz-appearance: none; -webkit-tap-highlight-color: transparent; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    // Non-standard prefixed properties are dropped without producing warnings.
    EXPECT_TRUE(sheet.unknown_properties.empty());
    EXPECT_TRUE(sheet.rules[0].declarations.empty());
}

TEST(CSSParserTest, StandardUnknownStillWarnsAlongsidePrefixedNoise) {
    Parser parser("div { -webkit-user-select: none; gagootz: 1; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    // Only the standard unknown property is recorded; the prefixed one is silent.
    EXPECT_EQ(sheet.unknown_properties.size(), 1u);
    EXPECT_TRUE(sheet.unknown_properties.count("gagootz"));
}

TEST(CSSParserTest, AliasesPrefixedTextOverflowToStandard) {
    Parser parser("div { -o-text-overflow: ellipsis; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 1u);
    EXPECT_EQ(decls[0].property, Property::TextOverflow);
    EXPECT_TRUE(sheet.unknown_properties.empty());
}

TEST(CSSParserTest, RecoversMissingSemicolonBetweenDeclarations) {
    Parser parser("div { color: red background-color: blue; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 2u);
    EXPECT_EQ(decls[0].property, Property::Color);
    EXPECT_EQ(decls[1].property, Property::BackgroundColor);
}

TEST(CSSParserTest, SkipsMalformedDeclarations) {
    Parser parser("div { color red; font-size: ; background-color: blue; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 1u);
    EXPECT_EQ(decls[0].property, Property::BackgroundColor);
}

// A comment produces no token. Tokenized as text it APPLIED what it commented
// out: the rule in the leading comment matched `.ghost` elements, and the
// declaration in the trailing one overrode the live `color: red`.
TEST(CSSParserTest, CommentsAreIgnoredWhereverTheyAppear) {
    Parser parser(
        "/* .ghost { color: red; } */ div { color: red; /* color: blue; */ margin: 0 /* x */ 4px; }"
        "/* left open");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u) << "the commented-out rule was parsed";
    EXPECT_EQ(sheet.rules[0].selectors[0].parts[0].tag, "div");
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 5u) << "color + the four margin longhands";
    EXPECT_EQ(decls[0].property, Property::Color);
    EXPECT_EQ(decls[0].value.color.r, 255) << "the commented-out `color: blue` won";
    EXPECT_EQ(decls[0].value.color.b, 0);
    EXPECT_EQ(decls[2].property, Property::MarginRight);
    EXPECT_FLOAT_EQ(decls[2].value.length.value, 4.0f) << "the comment's text became a margin component";
}

// `<!--` / `-->` around a sheet are legacy noise (CDO/CDC). Tokenized as text,
// the `--` became the first selector of the rule after it, so that rule matched
// nothing.
TEST(CSSParserTest, HtmlCommentMarkersAroundASheetAreIgnored) {
    Parser parser("<!--\n.first { color: red; }\n.second { color: red; }\n-->");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 2u);
    ASSERT_EQ(sheet.rules[0].selectors[0].parts.size(), 1u) << "`--` was glued onto the first selector";
    EXPECT_EQ(sheet.rules[0].selectors[0].parts[0].classes.at(0), "first");
}

TEST(CSSParserTest, SkipsMalformedRuleAndContinues) {
    Parser parser("div color: red; p { color: blue; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    ASSERT_EQ(sheet.rules[0].selectors.size(), 1u);
    ASSERT_EQ(sheet.rules[0].selectors[0].parts.size(), 1u);
    EXPECT_EQ(sheet.rules[0].selectors[0].parts[0].tag, Hummingbird::Html::TagNames::P);
    ASSERT_EQ(sheet.rules[0].declarations.size(), 1u);
    EXPECT_EQ(sheet.rules[0].declarations[0].property, Property::Color);
}

// A rule whose selector the parser cannot read to its `{` is dropped WHOLE --
// prelude and block -- and the skip stops at a `}` that closes an enclosing
// block, so the rules after it keep their own @media condition (or lack of one).
TEST(CSSParserTest, AnUnreadablePreludeDropsItsWholeRule) {
    Parser parser(R"(
        a[ns|href] span { color: red; }
        @media (max-width: 100px) { .in-media { color: red; } [x] }
        .after { color: green; }
    )");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 2u) << "a fragment of the attribute selector survived as a rule";
    EXPECT_EQ(sheet.rules[0].selectors[0].parts[0].classes.at(0), "in-media");
    ASSERT_TRUE(sheet.rules[0].media.has_value());
    EXPECT_EQ(sheet.rules[1].selectors[0].parts[0].classes.at(0), "after");
    EXPECT_FALSE(sheet.rules[1].media.has_value()) << "the @media block's `}` was eaten by the skip";
}

TEST(CSSParserTest, SkipsAtRuleBlocksWithoutLeakingInnerRules) {
    Parser parser(R"(
        @charset "utf-8";
        @import url(other.css);
        @media only screen and (max-width: 425px) {
            .mobile-a { color: red; }
            .mobile-b { color: blue; }
        }
        @font-face { font-family: X; src: url(x.woff); }
        @supports (display: grid) {
            .grid-only { color: red; }
        }
        .keep { color: green; }
    )");
    auto sheet = parser.parse();
    // Evaluable @media rules survive WITH their condition; @font-face/@supports
    // blocks are skipped entirely, and nothing leaks unconditioned.
    ASSERT_EQ(sheet.rules.size(), 3u);
    ASSERT_TRUE(sheet.rules[0].media.has_value());
    EXPECT_FLOAT_EQ(*sheet.rules[0].media->max_width, 425.0f);
    ASSERT_TRUE(sheet.rules[1].media.has_value());
    EXPECT_FLOAT_EQ(*sheet.rules[1].media->max_width, 425.0f);
    EXPECT_FALSE(sheet.rules[2].media.has_value());
    EXPECT_EQ(sheet.rules[2].selectors[0].parts[0].classes.at(0), "keep");
}

TEST(CSSParserTest, NestedAtRuleBlocksKeepConditions) {
    Parser parser(R"(
        @media screen {
            @media (max-width: 100px) {
                .inner { color: red; }
            }
            .also-inner { color: red; }
        }
        .keep { color: green; }
    )");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 3u);
    // .inner carries the intersected nested condition.
    ASSERT_TRUE(sheet.rules[0].media.has_value());
    ASSERT_TRUE(sheet.rules[0].media->max_width.has_value());
    EXPECT_FLOAT_EQ(*sheet.rules[0].media->max_width, 100.0f);
    // .also-inner sits in the unconstrained "screen" block (always matches).
    ASSERT_TRUE(sheet.rules[1].media.has_value());
    EXPECT_FALSE(sheet.rules[1].media->max_width.has_value());
    EXPECT_FALSE(sheet.rules[2].media.has_value());
    EXPECT_EQ(sheet.rules[2].selectors[0].parts[0].classes.at(0), "keep");
}

TEST(CSSParserTest, ParsesWidthMediaConditionsOntoRules) {
    Parser parser(R"(
        @media only screen and (min-width: 864px) and (max-height: 361.25px) {
            .desktop { color: red; }
        }
        .always { color: green; }
    )");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 2u);
    const auto& conditioned = sheet.rules[0];
    ASSERT_TRUE(conditioned.media.has_value());
    ASSERT_TRUE(conditioned.media->min_width.has_value());
    EXPECT_FLOAT_EQ(*conditioned.media->min_width, 864.0f);
    ASSERT_TRUE(conditioned.media->max_height.has_value());
    EXPECT_FLOAT_EQ(*conditioned.media->max_height, 361.25f);
    EXPECT_FALSE(conditioned.media->max_width.has_value());
    EXPECT_FALSE(sheet.rules[1].media.has_value());
}

TEST(CSSParserTest, SkipsUnevaluableMediaBlocks) {
    Parser parser(R"(
        @media print { .print-only { color: red; } }
        @media (prefers-color-scheme: dark) { .dark-only { color: red; } }
        @media screen and (max-width: 50vw) { .vw-based { color: red; } }
        @media screen, (min-width: 100px) { .comma-list { color: red; } }
        @media (max-width: 30em), print { .em-comma-list { color: red; } }
        .keep { color: green; }
    )");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    EXPECT_EQ(sheet.rules[0].selectors[0].parts[0].classes.at(0), "keep");
}

// T-CSS-MEDIA-REM-1. In a media query `em` and `rem` are the INITIAL font size,
// 16px, whatever the page sets on `html`. They used to skip the whole block,
// and seznam.cz writes all 648 of its `@media` blocks in rem.
TEST(CSSParserTest, EmAndRemMediaLengthsAreSixteenPixels) {
    Parser parser(R"(
        html { font-size: 10px; }
        @media (min-width:48.0625rem) { .rem { color: red; } }
        @media screen and (max-width: 40em) { .em { color: red; } }
        @media (min-width: 30em) and (max-width: 1000px) { .mixed { color: red; } }
        @media (min-height: 2REM) and (max-height: 50Em) { .upper { color: red; } }
    )");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 5u);

    const auto& rem = sheet.rules[1].media;
    ASSERT_TRUE(rem.has_value());
    ASSERT_TRUE(rem->min_width.has_value());
    EXPECT_FLOAT_EQ(*rem->min_width, 769.0f) << "48.0625rem is seznam.cz's desktop breakpoint";

    const auto& em = sheet.rules[2].media;
    ASSERT_TRUE(em.has_value());
    ASSERT_TRUE(em->max_width.has_value());
    EXPECT_FLOAT_EQ(*em->max_width, 640.0f);

    const auto& mixed = sheet.rules[3].media;
    ASSERT_TRUE(mixed.has_value());
    ASSERT_TRUE(mixed->min_width.has_value());
    ASSERT_TRUE(mixed->max_width.has_value());
    EXPECT_FLOAT_EQ(*mixed->min_width, 480.0f);
    EXPECT_FLOAT_EQ(*mixed->max_width, 1000.0f);

    const auto& upper = sheet.rules[4].media;
    ASSERT_TRUE(upper.has_value()) << "units are ASCII case-insensitive";
    ASSERT_TRUE(upper->min_height.has_value());
    ASSERT_TRUE(upper->max_height.has_value());
    EXPECT_FLOAT_EQ(*upper->min_height, 32.0f);
    EXPECT_FLOAT_EQ(*upper->max_height, 800.0f);
}

TEST(CSSParserTest, NestedMediaBlocksIntersectConditions) {
    Parser parser(R"(
        @media (min-width: 600px) {
            @media (max-width: 900px) {
                .band { color: red; }
            }
        }
    )");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    ASSERT_TRUE(sheet.rules[0].media.has_value());
    ASSERT_TRUE(sheet.rules[0].media->min_width.has_value());
    EXPECT_FLOAT_EQ(*sheet.rules[0].media->min_width, 600.0f);
    ASSERT_TRUE(sheet.rules[0].media->max_width.has_value());
    EXPECT_FLOAT_EQ(*sheet.rules[0].media->max_width, 900.0f);
}

TEST(CSSParserTest, ParsesRgbAndRgbaColorFunctions) {
    Parser parser(R"(
        .a { color: rgb(10, 20, 30); }
        .b { border: 1px solid rgba(0, 0, 0, .15); }
        .c { background-color: rgba(137.5, 137.5, 137.5, .9); }
        .d { color: rgba(50%, 100%, 0%, 50%); }
    )");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 4u);

    const auto& a = sheet.rules[0].declarations;
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0].value.type, Value::Type::Color);
    EXPECT_EQ(a[0].value.color.r, 10);
    EXPECT_EQ(a[0].value.color.g, 20);
    EXPECT_EQ(a[0].value.color.b, 30);
    EXPECT_EQ(a[0].value.color.a, 255);

    // border shorthand: width + style + color; rgba alpha 0.15 -> 38.
    bool found_border_color = false;
    for (const auto& decl : sheet.rules[1].declarations) {
        if (decl.property == Property::BorderColor) {
            found_border_color = true;
            EXPECT_EQ(decl.value.color.r, 0);
            EXPECT_EQ(decl.value.color.a, 38);
        }
    }
    EXPECT_TRUE(found_border_color);

    const auto& c = sheet.rules[2].declarations;
    ASSERT_EQ(c.size(), 1u);
    EXPECT_EQ(c[0].value.type, Value::Type::Color);
    EXPECT_EQ(c[0].value.color.r, 138);  // 137.5 rounds up
    EXPECT_EQ(c[0].value.color.a, 230);  // 0.9 * 255

    const auto& d = sheet.rules[3].declarations;
    ASSERT_EQ(d.size(), 1u);
    EXPECT_EQ(d[0].value.color.r, 128);  // 50%
    EXPECT_EQ(d[0].value.color.g, 255);
    EXPECT_EQ(d[0].value.color.a, 128);  // 50% alpha
}

TEST(CSSParserTest, BorderRadiusShorthandExpandsToFourCorners) {
    // DDG search-button shape: `0 4px 4px 0` -> TL, TR, BR, BL.
    Parser parser(".a { border-radius: 0 4px 4px 0; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 4u);
    EXPECT_EQ(decls[0].property, Property::BorderTopLeftRadius);
    EXPECT_FLOAT_EQ(decls[0].value.length.value, 0.0f);
    EXPECT_EQ(decls[1].property, Property::BorderTopRightRadius);
    EXPECT_FLOAT_EQ(decls[1].value.length.value, 4.0f);
    EXPECT_EQ(decls[2].property, Property::BorderBottomRightRadius);
    EXPECT_FLOAT_EQ(decls[2].value.length.value, 4.0f);
    EXPECT_EQ(decls[3].property, Property::BorderBottomLeftRadius);
    EXPECT_FLOAT_EQ(decls[3].value.length.value, 0.0f);
}

TEST(CSSParserTest, VendorPrefixedBorderRadiusResolvesToStandard) {
    Parser parser(".a { -webkit-border-radius: 8px; -moz-border-radius-topleft: 3px; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    // -webkit-border-radius expands to four corners, -moz corner longhand to one.
    ASSERT_EQ(decls.size(), 5u);
    EXPECT_EQ(decls[0].property, Property::BorderTopLeftRadius);
    EXPECT_FLOAT_EQ(decls[0].value.length.value, 8.0f);
    EXPECT_EQ(decls[4].property, Property::BorderTopLeftRadius);
    EXPECT_FLOAT_EQ(decls[4].value.length.value, 3.0f);
}

TEST(CSSParserTest, BorderNoneRemovesBorder) {
    Parser parser(".a { border: none; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 5u);
    EXPECT_EQ(decls[0].property, Property::BorderWidth);
    EXPECT_EQ(decls[0].value.type, Value::Type::Length);
    EXPECT_FLOAT_EQ(decls[0].value.length.value, 0.0f);
    const Property sides[] = {Property::BorderTopStyle, Property::BorderRightStyle, Property::BorderBottomStyle,
                              Property::BorderLeftStyle};
    for (size_t i = 0; i < 4; ++i) {
        EXPECT_EQ(decls[i + 1].property, sides[i]);
        EXPECT_EQ(decls[i + 1].value.ident, "none");
    }
}

TEST(CSSParserTest, BackgroundNoneClearsColorAndImage) {
    Parser parser(".a { background: none; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 2u);
    EXPECT_EQ(decls[0].property, Property::BackgroundColor);
    EXPECT_EQ(decls[0].value.ident, "none");
    EXPECT_EQ(decls[1].property, Property::BackgroundImage);
    EXPECT_EQ(decls[1].value.ident, "none");
}

TEST(CSSParserTest, BackgroundShorthandSlashSizeGoesToSizeNotPosition) {
    // DDG logo: `center/100%` -> position=center, size=100%. The 100% must land
    // on background-size, not leak into background-position.
    Parser parser(".a { background: no-repeat center/100% url(logo.svg); }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;

    bool saw_position = false;
    bool saw_size = false;
    for (const auto& decl : decls) {
        if (decl.property == Property::BackgroundPosition) {
            saw_position = true;
            EXPECT_EQ(decl.value.ident, "center");  // no stray "100%"
        }
        if (decl.property == Property::BackgroundSize) {
            saw_size = true;
            EXPECT_NE(decl.value.ident.find("100"), std::string::npos);
            EXPECT_NE(decl.value.ident.find('%'), std::string::npos);
        }
    }
    EXPECT_TRUE(saw_position);
    EXPECT_TRUE(saw_size);
}

TEST(CSSParserTest, FontShorthandSlashLineHeightDoesNotLeakToFamily) {
    // `16px/1.5` -> font-size 16px, line-height 1.5; the "/" must not become a
    // font-family token.
    Parser parser(".a { font: 16px/1.5 sans-serif; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;

    for (const auto& decl : decls) {
        if (decl.property == Property::FontFamily) {
            EXPECT_EQ(decl.value.ident.find('/'), std::string::npos) << "family was: " << decl.value.ident;
        }
        if (decl.property == Property::LineHeight) {
            EXPECT_FLOAT_EQ(decl.value.number, 1.5f);
        }
    }
}

// --- T-CSS-PAREN-TOKENS-1 / story 10.5.2 ------------------------------------
// The tokenizer used to DROP '(' and ')', so functional notation had no
// boundaries. Everything below either was impossible before, or is a guard on
// something that could have broken silently when the parens became real.

TEST(CSSParserTest, MediaQueryFeaturesStillParseWithRealParenTokens) {
    // The catastrophic case. parse_media_prelude returns nullopt for any token
    // it does not expect, and nullopt SKIPS THE WHOLE BLOCK — so an unhandled
    // '(' would have silently dropped every media rule on the web. Guarded
    // explicitly because the failure is invisible: no warning, no error, just a
    // stylesheet that quietly loses its responsive half.
    Parser parser("@media (min-width: 768px) { .a { color: red; } }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u) << "the media block was skipped";
    ASSERT_TRUE(sheet.rules[0].media.has_value());
    EXPECT_FLOAT_EQ(*sheet.rules[0].media->min_width, 768.0f);
}

TEST(CSSParserTest, RepeatMayAppearBeforeOtherGridTracks) {
    // Previously impossible: repeat() greedily consumed the rest of the track
    // list, so the trailing 100px was lost and repeat() had to come last.
    Parser parser(".g { grid-template-columns: repeat(2, 1fr) 100px; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    ASSERT_FALSE(sheet.rules[0].declarations.empty());
    EXPECT_EQ(sheet.rules[0].declarations[0].value.ident, "1fr 1fr 100px");
}

TEST(CSSParserTest, MinmaxAndFitContentResolveToATrack) {
    // minmax() takes the MAX: this engine has no track-sizing algorithm that
    // can honour a range, and the max is the size the track gets whenever there
    // is room. A deliberate approximation, asserted so it stays deliberate.
    Parser parser(".g { grid-template-columns: minmax(100px, 1fr) fit-content(200px) 50px; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    ASSERT_FALSE(sheet.rules[0].declarations.empty());
    EXPECT_EQ(sheet.rules[0].declarations[0].value.ident, "1fr 200px 50px");
}

// T-CSS-GRID-REPEAT-AUTO-FILL-1. `auto-fill` read as a repeat count of zero,
// so the whole track list vanished and nothing said so. The count belongs to
// layout (it depends on the container), so the group is passed on whole.
TEST(CSSParserTest, AutoFillAndAutoFitRepeatsArePassedOnAsAGroup) {
    const auto canonical = [](const std::string& value) -> std::string {
        Parser parser(".g { grid-template-columns: " + value + "; }");
        auto sheet = parser.parse();
        if (sheet.rules.size() != 1u || sheet.rules[0].declarations.size() != 1u) return "<dropped>";
        return sheet.rules[0].declarations[0].value.ident;
    };
    // seznam.cz `.ogm-services-dashboard__content`, verbatim.
    EXPECT_EQ(canonical("repeat(auto-fill,4.375rem)"), "auto-fill( 4.375rem )");
    EXPECT_EQ(canonical("repeat(AUTO-FIT, 100px 20%)"), "auto-fit( 100px 20% )");
    // Explicit tracks on either side keep their place around the group.
    EXPECT_EQ(canonical("50px repeat(auto-fill, 100px) 2em"), "50px auto-fill( 100px ) 2em");
    // The commonest form on the web: counted with the 200px, sized as the 1fr.
    EXPECT_EQ(canonical("repeat(auto-fill, minmax(200px, 1fr))"), "auto-fill( 1fr/200px )");
    EXPECT_EQ(canonical("repeat(auto-fit, minmax(auto, 120px))"), "auto-fit( 120px )");
    // An integer repeat is expanded here, as before.
    EXPECT_EQ(canonical("repeat(2, 1fr) 100px"), "1fr 1fr 100px");
}

// What cannot be represented is dropped as a declaration, so the valid one
// written before it stands, and is named. Each of these used to produce a
// track list anyway: an empty one, or one with the wrong sizes in it.
TEST(CSSParserTest, AGridTrackListThisEngineCannotRepresentIsDroppedAndNamed) {
    testing::internal::CaptureStderr();
    Parser parser(
        // No definite size to count with (CSS Grid 1 §7.2.3.1: invalid).
        ".a { grid-template-columns: 100px 100px; grid-template-columns: repeat(auto-fill, 1fr); }"
        ".b { grid-template-columns: 100px; grid-template-columns: repeat(auto-fill, minmax(auto, 1fr)); }"
        // Two auto-repeats.
        ".c { grid-template-rows: 10px; grid-template-rows: repeat(auto-fill, 10px) repeat(auto-fit, 20px); }"
        // Not a count at all, and a count of zero.
        ".d { grid-template-columns: 1fr; grid-template-columns: repeat(fill, 100px); }"
        ".e { grid-template-columns: 1fr; grid-template-columns: repeat(0, 100px) 50px; }"
        // A unit that does not exist used to be read as px.
        ".f { grid-template-columns: 30px; grid-template-columns: 10qq 20px; gap: 4px; gap: 1qq; }");
    auto sheet = parser.parse();
    const std::string log = testing::internal::GetCapturedStderr();

    ASSERT_EQ(sheet.rules.size(), 6u);
    const char* kept[] = {"100px 100px", "100px", "10px", "1fr", "1fr", "30px"};
    for (size_t i = 0; i < 6; ++i) {
        ASSERT_FALSE(sheet.rules[i].declarations.empty()) << "rule " << i;
        EXPECT_EQ(sheet.rules[i].declarations[0].value.ident, kept[i]) << "rule " << i;
        EXPECT_EQ(sheet.rules[i].declarations.size(), i == 5 ? 2u : 1u) << "rule " << i;
    }
    EXPECT_EQ(sheet.rules[5].declarations[1].value.ident, "4px 4px") << "gap: 1qq is dropped, gap: 4px stands";
#if HB_LOG_LEVEL >= 2
    for (const char* named : {"declaration dropped: grid-template-columns: repeat(auto-fill, 1fr)",
                              "declaration dropped: grid-template-columns: repeat(auto-fill, minmax(auto, 1fr))",
                              "declaration dropped: grid-template-rows: repeat(auto-fill, 10px) repeat(auto-fit, 20px)",
                              "declaration dropped: grid-template-columns: repeat(fill, 100px)",
                              "declaration dropped: grid-template-columns: repeat(0, 100px) 50px",
                              "declaration dropped: grid-template-columns: 10qq 20px", "declaration dropped: gap: 1qq"}) {
        EXPECT_NE(log.find(named), std::string::npos) << "no warning says `" << named << "`";
    }
    EXPECT_EQ(log.find("100px 100px"), std::string::npos) << "a valid value was reported";
#else
    (void)log;
#endif
}

// A track or a gap in a unit other than px/em was read as that many PIXELS:
// `gap: 1rem` was a 1px gap. The unit is kept and resolved by the apply hook.
TEST(CSSParserTest, GridTracksAndGapsKeepTheirLengthUnit) {
    Parser parser(".g { grid-template-columns: 4.375rem 10vw 1in 2em 30px 1fr 50%; gap: 1rem .5rem; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    ASSERT_EQ(sheet.rules[0].declarations.size(), 2u);
    EXPECT_EQ(sheet.rules[0].declarations[0].value.ident, "4.375rem 10vw 1in 2em 30px 1fr 50%");
    EXPECT_EQ(sheet.rules[0].declarations[1].value.ident, "1rem .5rem");
}

TEST(CSSParserTest, CalcEndsAtItsOwnParenInsteadOfEatingTheRestOfTheValue) {
    // calc() used to run to the end of the declaration, so a following keyword
    // was swallowed. Two values must survive here.
    Parser parser(".a { margin: calc(10px + 5px) auto; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    bool saw_auto = false;
    for (const auto& decl : decls) {
        if (decl.value.type == Value::Type::Identifier && decl.value.ident == "auto") saw_auto = true;
    }
    EXPECT_TRUE(saw_auto) << "calc() swallowed the trailing `auto`";
}

TEST(CSSParserTest, ColorFunctionsStillParseWithRealParenTokens) {
    // A guard, not a new capability: rgb()/rgba() read their arguments
    // positionally and would have broken outright on an unconsumed '('.
    Parser parser(".a { color: rgb(1, 2, 3); background-color: rgba(0, 0, 0, 0.5); }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_GE(decls.size(), 2u);
    EXPECT_EQ(decls[0].value.color.r, 1);
    EXPECT_EQ(decls[0].value.color.g, 2);
    EXPECT_EQ(decls[0].value.color.b, 3);
    EXPECT_EQ(decls[1].value.color.a, 128);
}

TEST(CSSParserTest, CustomPropertyValueKeepsItsParentheses) {
    // A latent bug the tokenizer change fixes for free: the raw-text capture
    // appends token lexemes, so with parens dropped `--x: rgba(0,0,0,.5)` was
    // stored as `rgba0,0,0,.5` — unusable wherever the var was substituted.
    Parser parser(":root { --shadow: rgba(0, 0, 0, 0.5); }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    ASSERT_FALSE(sheet.rules[0].declarations.empty());
    EXPECT_EQ(sheet.rules[0].declarations[0].value.ident, "rgba(0, 0, 0, 0.5)");
}

TEST(CSSParserTest, AnUnsupportedFunctionalPseudoNoLongerInvertsTheMatch) {
    // Not this story's job — 10.5.1 owns selector validity — but worth pinning
    // as a side effect. `a:not(.hidden)` used to parse as `a.hidden`, styling
    // exactly the elements the author EXCLUDED. With real parens the rule is
    // discarded instead, which is what CSS requires of a selector we cannot
    // evaluate. Matching nothing is the correct failure; matching the inverse
    // was not.
    Parser parser("a:not(.hidden) { color: red; }");
    auto sheet = parser.parse();
    for (const auto& rule : sheet.rules) {
        for (const auto& selector : rule.selectors) {
            for (const auto& part : selector.parts) {
                EXPECT_TRUE(part.classes.empty()) << "the excluded class became a match target";
            }
        }
    }
}

// --- T-CSS-SELECTOR-UNSUPPORTED-DROP-1 / story 10.5.1 -----------------------
// A selector the engine cannot faithfully evaluate must match NOTHING, as CSS
// requires. Before this, the unknown part was silently discarded and the rest
// of the compound kept, so the rule matched MORE than the author wrote.

TEST(CSSParserTest, AnUnknownPseudoClassDropsTheWholeRule) {
    // Over-match: `div:focus-within` becomes plain `div` and styles EVERY div.
    // The example used to be `div:first-child`, which T-CSS-STRUCTURAL-PSEUDO-1
    // now implements — the contract under test is the one for pseudo-classes
    // the engine still cannot evaluate, so it moved to one of those.
    Parser parser("div:focus-within { color: red; }");
    auto sheet = parser.parse();
    EXPECT_TRUE(sheet.rules.empty()) << "the rule must be dropped, not widened to `div`";
}

TEST(CSSParserTest, AnUnsupportedPseudoElementDropsTheWholeRule) {
    // Leakage: `p::before` became `p`, so declarations meant for a generated box
    // landed on the real element. `::before`/`::after` are now parsed
    // (T-CSS-GENERATED-CONTENT-1); every other pseudo-element is still dropped.
    Parser parser("p::first-line { color: red; } p::selection { color: red; } p:first-letter { color: red; }");
    auto sheet = parser.parse();
    EXPECT_TRUE(sheet.rules.empty()) << "the rule must be dropped, not applied to every `p`";
}

TEST(CSSParserTest, AFunctionalPseudoDropsTheWholeRuleAndParsingContinues) {
    // Dropping the rule is the correct failure for a functional pseudo the
    // engine does not evaluate. The rule AFTER it must still parse — a dropped
    // rule must not desync the stylesheet, which is what makes this safe to do
    // at all.
    //
    // `:is()` stands in for the family. It used to be `:has()`, and before that
    // `:not()`: each in turn stopped being an example by being implemented,
    // which is the good kind of test churn. The bug this guards is unchanged —
    // an unevaluable part being silently dropped and the REST of the compound
    // kept, so `a:not(.hidden)` styled exactly the elements the author excluded.
    Parser parser("a:is(.hidden) { color: red; } .after { color: blue; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    ASSERT_EQ(sheet.rules[0].selectors.size(), 1u);
    ASSERT_EQ(sheet.rules[0].selectors[0].parts.size(), 1u);
    ASSERT_EQ(sheet.rules[0].selectors[0].parts[0].classes.size(), 1u);
    EXPECT_EQ(sheet.rules[0].selectors[0].parts[0].classes[0], "after");
}

// T-CSS-HAS-SELECTOR-1. The argument is a RELATIVE selector, so the combinator
// in front of it is part of the meaning, not decoration.
TEST(CSSParserTest, HasParsesItsRelativeArgumentAndCombinator) {
    Parser parser(
        ".a:has(.x) { color: red; }"
        ".b:has(> .x) { color: red; }"
        ".c:has(+ .x) { color: red; }"
        ".d:has(~ .x) { color: red; }"
        ".e:has(.x, .y) { color: red; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 5u) << "every `:has()` form must survive parsing";

    using Combinator = Hummingbird::Css::SelectorCombinator;
    const auto pseudo_of = [&](size_t rule) -> const SelectorPart::Pseudo& {
        return sheet.rules[rule].selectors[0].parts[0].pseudo_classes.at(0);
    };
    EXPECT_EQ(pseudo_of(0).argument_combinators.at(0), Combinator::Descendant);
    EXPECT_EQ(pseudo_of(1).argument_combinators.at(0), Combinator::Child);
    EXPECT_EQ(pseudo_of(2).argument_combinators.at(0), Combinator::NextSibling);
    EXPECT_EQ(pseudo_of(3).argument_combinators.at(0), Combinator::SubsequentSibling);
    EXPECT_EQ(pseudo_of(4).arguments.size(), 2u) << "a selector list inside `:has()` is an OR of both";
}

// A COMPLEX argument is more than this engine evaluates, so the rule is dropped
// rather than approximated. That is the same conservative answer the parser
// gives everywhere else, and it is strictly better than the status quo it
// replaces, where every `:has()` rule was dropped.
TEST(CSSParserTest, HasWithAComplexArgumentDropsTheRule) {
    Parser parser(".a:has(.x .y) { color: red; } .after { color: blue; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    EXPECT_EQ(sheet.rules[0].selectors[0].parts[0].classes.at(0), "after");
}

// `:has()` weighs its most specific ARGUMENT and nothing of its own, as `:not()`
// does (Selectors 4 §17). Counting it as a plain pseudo-class would let
// `li:has(p)` outrank `li#x`.
TEST(CSSParserTest, HasContributesItsArgumentsSpecificity) {
    Parser parser(".a:has(#x) { color: red; } .a:has(p) { color: red; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 2u);
    EXPECT_EQ(sheet.rules[0].selectors[0].parts[0].specificity(), 110) << "class 10 + id 100";
    EXPECT_EQ(sheet.rules[1].selectors[0].parts[0].specificity(), 11) << "class 10 + tag 1";
}

TEST(CSSParserTest, CheckedIsARecognisedPseudoClass) {
    Parser parser("input:checked { color: red; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u) << "`:checked` must not drop the rule";
}

TEST(CSSParserTest, OneInvalidSelectorInAListInvalidatesTheWholeRule) {
    // Per CSS Syntax the whole rule goes, not just the offending branch — so
    // the `a` here is not styled either.
    Parser parser("a, p::selection { color: red; }");
    auto sheet = parser.parse();
    EXPECT_TRUE(sheet.rules.empty());
}

TEST(CSSParserTest, TheFourSupportedPseudoClassesAreUnaffected) {
    Parser parser("a:hover { color: red; } a:active { color: red; } a:focus { color: red; } a:visited { color: red; }");
    auto sheet = parser.parse();
    EXPECT_EQ(sheet.rules.size(), 4u) << "supported pseudo-classes must keep working";
}

TEST(CSSParserTest, RootIsARealPseudoClassNotATagSelector) {
    // `:root` used to work by ACCIDENT: ':' could not start a selector, so the
    // recovery path ate it and `root` parsed as a TAG — which happened to be the
    // name of the HTML parser's synthetic wrapper. It is now a pseudo-class.
    Parser parser(":root { color: red; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    ASSERT_EQ(sheet.rules[0].selectors.size(), 1u);
    ASSERT_EQ(sheet.rules[0].selectors[0].parts.size(), 1u);
    const auto& part = sheet.rules[0].selectors[0].parts[0];
    EXPECT_TRUE(part.tag.empty()) << "still parsing as a tag selector named `root`";
    ASSERT_EQ(part.pseudo_classes.size(), 1u);
    EXPECT_EQ(part.pseudo_classes[0].type, SelectorPart::PseudoClass::Root);
}

// --- story 10.1.3: the `inset` shorthand -------------------------------------
//
// `inset: 0` is the modern spelling of the four-inset overlay. Until this
// existed the declaration was dropped as an unsupported property, so an
// `position: absolute; inset: 0` overlay got no offsets at all and collapsed
// into its containing block's top-left corner at intrinsic size.
TEST(CssParserTest, InsetExpandsToTheFourPhysicalLonghands) {
    Parser parser("div { inset: 0; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);

    bool top = false, right = false, bottom = false, left = false;
    for (const auto& decl : sheet.rules[0].declarations) {
        if (decl.property == Property::Top) top = true;
        if (decl.property == Property::Right) right = true;
        if (decl.property == Property::Bottom) bottom = true;
        if (decl.property == Property::Left) left = true;
    }
    EXPECT_TRUE(top && right && bottom && left) << "inset did not reach all four longhands";
}

// It takes the same 1-4 value form as `margin`, so the three-value case has to
// mirror left onto right rather than dropping it.
TEST(CssParserTest, InsetTakesTheOneToFourValueEdgeForm) {
    Parser parser("div { inset: 1px 2px 3px; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);

    float top = -1, right = -1, bottom = -1, left = -1;
    for (const auto& decl : sheet.rules[0].declarations) {
        if (decl.property == Property::Top) top = decl.value.length.value;
        if (decl.property == Property::Right) right = decl.value.length.value;
        if (decl.property == Property::Bottom) bottom = decl.value.length.value;
        if (decl.property == Property::Left) left = decl.value.length.value;
    }
    EXPECT_FLOAT_EQ(top, 1.0f);
    EXPECT_FLOAT_EQ(right, 2.0f);
    EXPECT_FLOAT_EQ(bottom, 3.0f);
    EXPECT_FLOAT_EQ(left, 2.0f) << "the three-value form must mirror left onto right";
}

// CSS nesting is not implemented, so a nested rule inside a declaration block
// must be dropped WHOLE -- its `{}` block consumed as a unit. Without that, its
// closing `}` closed the PARENT rule early: the parent's later declarations
// spilled out to top level, and inside @media the enclosing block closed too,
// so every rule after it lost its condition. A nested selector that begins
// like a declaration (`div:first-child { margin: 0 }`) was worse still -- its
// declarations were applied to the PARENT.
TEST(CSSParserTest, ANestedRuleIsDroppedWithoutLeaking) {
    Parser parser(R"(
        @media (max-width: 600px) {
            .a { color: red; .b { color: blue; } }
            .c { color: green; }
        }
        .card { color: black; div:first-child { margin: 0; } padding: 4px; }
    )");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 3u);
    EXPECT_EQ(sheet.rules[1].selectors[0].parts[0].classes.at(0), "c");
    ASSERT_TRUE(sheet.rules[1].media.has_value()) << "the nested block's `}` closed the @media block";

    const auto& card = sheet.rules[2];
    EXPECT_EQ(card.selectors[0].parts[0].classes.at(0), "card");
    bool has_margin = false;
    bool has_padding = false;
    for (const auto& decl : card.declarations) {
        has_margin = has_margin || decl.property == Property::MarginTop;
        has_padding = has_padding || decl.property == Property::PaddingTop;
    }
    EXPECT_FALSE(has_margin) << "the nested rule's declaration was applied to its parent";
    EXPECT_TRUE(has_padding) << "the parent's declaration after the nested rule was lost";
}

// --- Strings (css-syntax-3 §4.3.5) ------------------------------------------
// The tokenizer had no string token: it dropped the quotes and read a string's
// contents as CSS. Once comments and nested blocks were honoured, one `/*` or
// `{` inside a quoted string was enough to swallow every rule after it. These
// inputs are the reviewer's, verbatim.

namespace {

// The first class of each rule's first selector, in order: what survived.
std::vector<std::string> rule_classes(const Stylesheet& sheet) {
    std::vector<std::string> classes;
    for (const auto& rule : sheet.rules) {
        const auto& part = rule.selectors.at(0).parts.at(0);
        classes.push_back(part.classes.empty() ? "" : part.classes.front());
    }
    return classes;
}

const Declaration* find_declaration(const Rule& rule, Property property) {
    for (const auto& decl : rule.declarations) {
        if (decl.property == property) return &decl;
    }
    return nullptr;
}

}  // namespace

TEST(CSSParserTest, ACommentOpenerInsideAStringIsText) {
    Parser parser(".a { content: \"/*\"; color: red } .b { color: blue } .c { color: green }");
    auto sheet = parser.parse();
    EXPECT_EQ(rule_classes(sheet), (std::vector<std::string>{"a", "b", "c"}))
        << "the `/*` in the string opened a comment that ran to the end of the sheet";
    ASSERT_FALSE(sheet.rules.empty());
    const Declaration* color = find_declaration(sheet.rules[0], Property::Color);
    ASSERT_NE(color, nullptr);
    EXPECT_EQ(color->value.color.r, 255);
}

TEST(CSSParserTest, ABraceInsideAStringIsText) {
    // `{` read as a nested rule ate the parent's `}` and every rule after it.
    Parser parser(".a { content: \"{\"; color: red } .b { color: blue } .c { color: green }");
    auto sheet = parser.parse();
    EXPECT_EQ(rule_classes(sheet), (std::vector<std::string>{"a", "b", "c"}));
    ASSERT_FALSE(sheet.rules.empty());
    EXPECT_NE(find_declaration(sheet.rules[0], Property::Color), nullptr);

    // `}` closed the rule early, and `;` ended the declaration mid-string.
    Parser closing(".a { content: \"}\"; font-family: 'a;b', serif; color: red } .b { color: blue }");
    auto closing_sheet = closing.parse();
    EXPECT_EQ(rule_classes(closing_sheet), (std::vector<std::string>{"a", "b"}));
    ASSERT_FALSE(closing_sheet.rules.empty());
    const Declaration* family = find_declaration(closing_sheet.rules[0], Property::FontFamily);
    ASSERT_NE(family, nullptr) << "the `}` in the first string closed the rule";
    EXPECT_EQ(family->value.ident, "a;b,serif");
    EXPECT_NE(find_declaration(closing_sheet.rules[0], Property::Color), nullptr);
}

TEST(CSSParserTest, ABraceInsideAQuotedAttributeValueIsText) {
    // The quoted value is one String token, so its `{` neither opens the block
    // nor ends the selector: the attribute selector parses with `{` as its
    // value, and the rules after it are untouched.
    Parser parser("[title=\"{\"] { color: red } .b { color: blue } .c { color: green }");
    auto sheet = parser.parse();
    EXPECT_EQ(rule_classes(sheet), (std::vector<std::string>{"", "b", "c"}));
    ASSERT_FALSE(sheet.rules.empty());
    const auto& attributes = sheet.rules[0].selectors.at(0).parts.at(0).attributes;
    ASSERT_EQ(attributes.size(), 1u);
    EXPECT_EQ(attributes[0].name, "title");
    EXPECT_EQ(attributes[0].value, "{");

    // An attribute selector this engine does not evaluate (a namespace prefix)
    // still drops its own rule, and nothing else.
    Parser rejected("[ns|title=\"{\"] { color: red } .b { color: blue } .c { color: green }");
    EXPECT_EQ(rule_classes(rejected.parse()), (std::vector<std::string>{"b", "c"}));
}

TEST(CSSParserTest, QuotesAndEscapesInsideAStringAreText) {
    // The other kind of quote, and an escaped one of the same kind, are text.
    Parser parser(R"(.a { font-family: 'say "{" now', "it's \"/*\" ok", serif; color: red } .b { color: blue })");
    auto sheet = parser.parse();
    EXPECT_EQ(rule_classes(sheet), (std::vector<std::string>{"a", "b"}));
    ASSERT_FALSE(sheet.rules.empty());
    const Declaration* family = find_declaration(sheet.rules[0], Property::FontFamily);
    ASSERT_NE(family, nullptr);
    EXPECT_EQ(family->value.ident, R"(say "{" now,it's "/*" ok,serif)");
}

TEST(CSSParserTest, AStringLeftOpenAtANewlineCostsOnlyItsDeclaration) {
    // A newline ends an unterminated string as a BAD string: its declaration
    // is invalid, and the next line is CSS again.
    Parser parser(".a { font-family: \"Foo\n; color: red } .b { color: blue }");
    auto sheet = parser.parse();
    EXPECT_EQ(rule_classes(sheet), (std::vector<std::string>{"a", "b"}));
    ASSERT_FALSE(sheet.rules.empty());
    EXPECT_EQ(find_declaration(sheet.rules[0], Property::FontFamily), nullptr)
        << "a declaration with a bad string must be dropped";
    EXPECT_NE(find_declaration(sheet.rules[0], Property::Color), nullptr);
}

TEST(CSSParserTest, AQuotedFamilyNameIsKeptWholeAndMatchesItsFontFace) {
    // The `5` was a number token among the words and was dropped -- the same
    // way in both places, which hid it -- so the family was "font awesome free".
    Parser parser(
        "@font-face { font-family: \"Font Awesome 5 Free\"; src: url(fa.ttf) format('truetype'); }"
        ".i { font-family: \"Font Awesome 5 Free\", sans-serif; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.font_faces.size(), 1u);
    EXPECT_EQ(sheet.font_faces[0].family, "font awesome 5 free");
    ASSERT_EQ(sheet.font_faces[0].sources.size(), 1u);
    EXPECT_EQ(sheet.font_faces[0].sources[0].format, "truetype");
    ASSERT_EQ(sheet.rules.size(), 1u);
    const Declaration* family = find_declaration(sheet.rules[0], Property::FontFamily);
    ASSERT_NE(family, nullptr);
    EXPECT_EQ(family->value.ident, "font awesome 5 free,sans-serif");
}

TEST(CSSParserTest, AtRuleStringsAndQuotedUrlsAreText) {
    // @import/@charset are skipped, but must end at their own `;`.
    Parser parser("@import \"x{.css\"; @charset \"a;b\"; .b { color: blue }");
    auto sheet = parser.parse();
    EXPECT_EQ(rule_classes(sheet), (std::vector<std::string>{"b"}));

    // A quoted url is a string: an escaped quote and a `)` inside it are text.
    Parser url(R"(.u { background-image: url("a\"b).png"); color: red })");
    auto url_sheet = url.parse();
    ASSERT_EQ(url_sheet.rules.size(), 1u);
    const Declaration* image = find_declaration(url_sheet.rules[0], Property::BackgroundImage);
    ASSERT_NE(image, nullptr);
    EXPECT_EQ(image->value.type, Value::Type::Url);
    EXPECT_EQ(image->value.ident, "a\"b).png");
}

TEST(CSSParserTest, ACustomPropertyKeepsItsStringQuoted) {
    // Custom properties keep source text. The string must stay a string, or
    // its `;` would read as the end of whatever declaration it is substituted
    // into.
    Parser parser(".a { --x: \"a;b{\"; color: red }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 2u);
    EXPECT_EQ(decls[0].custom_property, "--x");
    EXPECT_EQ(decls[0].value.ident, "\"a;b{\"");
    EXPECT_EQ(decls[1].property, Property::Color);
}

// A declaration holding var() is emitted under `substitution_targets`, so that
// list has to name every property the expander could set from the same text;
// one it missed would never receive the substituted value. Run every
// registered property through values covering each expander's grammar.
TEST(CSSParserTest, EveryExpansionLandsOnASubstitutionTarget) {
    const char* samples[] = {"1px",
                             "0",
                             "auto",
                             "none",
                             "inherit",
                             "red",
                             "0 auto",
                             "1px 2px 3px 4px",
                             "2px dashed",
                             "1px solid red",
                             "thin solid",
                             "hidden auto",
                             "column wrap",
                             "1 1 0%",
                             "italic bold 12px/1.5 Georgia, serif",
                             "url(x.png) no-repeat red",
                             "#fff url(x.png) center / cover",
                             "0 1px 2px rgba(0,0,0,.5)",
                             "rect(1px, 2px, 3px, 4px)"};
    for (const auto& entry : PropertyRegistry::entries()) {
        const auto targets = substitution_targets(entry.property);
        for (const char* sample : samples) {
            Parser parser(std::string("div { ") + std::string(entry.name) + ": " + sample + "; }");
            const auto sheet = parser.parse();
            if (sheet.rules.empty()) continue;
            for (const auto& decl : sheet.rules[0].declarations) {
                EXPECT_NE(std::find(targets.begin(), targets.end(), decl.property), targets.end())
                    << entry.name << ": " << sample << " sets a property substitution_targets() does not list";
            }
        }
    }
}

// The whole value text is kept, under each longhand, for StyleEngine.
TEST(CSSParserTest, AVarAnywhereInAShorthandKeepsTheTextUnderEachLonghand) {
    Parser parser("div { border-bottom: 4px solid var(--bordeaux) !important; }");
    const auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), substitution_targets(Property::BorderBottom).size());
    for (const auto& decl : decls) {
        EXPECT_EQ(decl.value.type, Value::Type::PendingSubstitution);
        EXPECT_EQ(decl.value.substitution_source, Property::BorderBottom);
        EXPECT_EQ(decl.value.ident, "4px solid var(--bordeaux)");
        EXPECT_TRUE(decl.important);
    }
}

// --- ::before / ::after (T-CSS-GENERATED-CONTENT-1, geometry slice) --------

TEST(CSSParserTest, BeforeAndAfterParseInBothSpellingsAndWeighAsATypeSelector) {
    // seznam.cz writes the CSS 2 single-colon form.
    Parser parser(
        ".article__img-wrap:before { content: \"\"; } .a::before { content: \"\"; } "
        ".article:after { content: \" \"; } .b::AFTER { content: none; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 4u) << "a ::before/::after rule must parse, not be dropped";
    EXPECT_EQ(sheet.rules[0].selectors[0].pseudo_element, PseudoElement::Before);
    EXPECT_EQ(sheet.rules[1].selectors[0].pseudo_element, PseudoElement::Before);
    EXPECT_EQ(sheet.rules[2].selectors[0].pseudo_element, PseudoElement::After);
    EXPECT_EQ(sheet.rules[3].selectors[0].pseudo_element, PseudoElement::After);
    EXPECT_EQ(sheet.rules[0].selectors[0].specificity(), 11) << "class 10 + pseudo-element 1";
    ASSERT_EQ(sheet.rules[0].selectors[0].parts.size(), 1u);
    EXPECT_EQ(sheet.rules[0].selectors[0].parts[0].classes.size(), 1u) << "the compound itself is unchanged";
}

TEST(CSSParserTest, APseudoElementAnywhereButTheEndDropsTheRule) {
    Parser parser(
        ".a::before .b { color: red; } .a::before:hover { color: red; } .a::before.b { color: red; } "
        ".a:not(::before) { color: red; } .a:has(::after) { color: red; } .a::before::after { color: red; } "
        ".a::after(x) { color: red; } .ok::after { content: \"\"; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u) << "only the last rule is valid";
    EXPECT_EQ(sheet.rules[0].selectors[0].parts[0].classes[0], "ok");
}

TEST(CSSParserTest, ContentKeepsItsSourceTextSoAnEmptyStringIsNotAKeyword) {
    Parser parser(
        "a { content: \"\"; } b { content: ''; } i { content: none; } p { content: \"none\"; } "
        "q { content: \"\\2022\"; } s { content: attr(data-title); } u { content: \" \" !important; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 7u);
    const auto text = [&](size_t rule) {
        EXPECT_EQ(sheet.rules[rule].declarations.size(), 1u);
        return sheet.rules[rule].declarations.empty() ? std::string() : sheet.rules[rule].declarations[0].value.ident;
    };
    using C = ComputedStyle::Content;
    EXPECT_EQ(parse_content_value(text(0)).kind, C::EmptyString);
    EXPECT_EQ(parse_content_value(text(1)).kind, C::EmptyString) << "single quotes are the same string";
    EXPECT_EQ(parse_content_value(text(2)).kind, C::None);
    EXPECT_EQ(parse_content_value(text(3)).kind, C::String) << "a STRING reading none is text";
    EXPECT_EQ(parse_content_value(text(3)).text, "none");
    EXPECT_EQ(parse_content_value(text(4)).kind, C::String) << "the bullet glyph is text";
    EXPECT_EQ(parse_content_value(text(4)).text, "\xE2\x80\xA2");
    EXPECT_EQ(parse_content_value(text(5)).kind, C::Unsupported);
    EXPECT_EQ(parse_content_value(text(6)).kind, C::String) << "a space is text; the cascade decides if it shows";
    EXPECT_EQ(parse_content_value(text(6)).text, " ");
    EXPECT_TRUE(sheet.rules[6].declarations[0].important);
}

// --- T-CSS-GENERATED-CONTENT-TEXT-1: string `content` -----------------------
//
// Every value below is copied from what novinky.cz served on 2026-12-10
// (`app.7377d0eddd6447d8.css`, and the article page's inline sheet for the en
// dash), in the order: the breadcrumb separator `.f_hJ:not(:last-child):after`,
// the video and live badges `.b_f:after` / `.b_g:after`, the two middle-dot
// separators, the list punctuation, the suggest dash, and the one value on the
// sheet this engine cannot render, `.c_cx:before{content:counter(li)}`.
namespace {

// The `content` declaration of each rule of `css`, classified as the cascade
// will classify it: through the parser, then `parse_content_value`.
std::vector<ContentValue> content_values_of(const char* css) {
    Parser parser(css);
    const auto sheet = parser.parse();
    std::vector<ContentValue> out;
    for (const auto& rule : sheet.rules) {
        for (const auto& declaration : rule.declarations) {
            if (declaration.property == Property::Content) {
                out.push_back(parse_content_value(declaration.value.ident));
            }
        }
    }
    return out;
}

}  // namespace

TEST(CSSParserTest, TheNovinkyContentStringsDecodeToTheirText) {
    const auto values = content_values_of(
        ".f_hJ:not(:last-child):after{color:gray;content:\"\\00BB\";display:inline-block}"
        ".b_f:after{content:\"\\00A0\\00B7\\00A0Video\"}"
        ".b_g:after{content:\"\\00A0\\00B7\\00A0\xC5\xBDiv\xC4\x9B\"}"
        ".f_jP:after{color:var(--color-gray-neutral);content:\"\\00B7\";padding:0 4px}"
        ".n_j5:not(:first-child):before{color:var(--color-blue-dark);content:\"\\00B7\\00A0\";display:inline-block}"
        ".g_e- .g_eU:after{content:\", \"}"
        ".g_e- .g_eZ:after{content:\": \"}"
        ".g_bX:before{content:\"(\"}"
        ".szn-suggest-list__text-metadata--text.szn-suggest-list__text-metadata--trailing:before{content:\"\\2013  \"}");
    ASSERT_EQ(values.size(), 9u) << "every one of these rules must parse and keep its content";
    const char* expected[] = {
        "\xC2\xBB",                                  // »
        "\xC2\xA0\xC2\xB7\xC2\xA0Video",              // nbsp · nbsp Video
        "\xC2\xA0\xC2\xB7\xC2\xA0\xC5\xBDiv\xC4\x9B",  // nbsp · nbsp Živě
        "\xC2\xB7",                                  // ·
        "\xC2\xB7\xC2\xA0",                          // · nbsp
        ", ",
        ": ",
        "(",
        // The space that ends the escape is eaten with it; the second is text.
        "\xE2\x80\x93 ",
    };
    for (size_t i = 0; i < values.size(); ++i) {
        EXPECT_EQ(values[i].kind, ComputedStyle::Content::String) << "rule " << i;
        EXPECT_EQ(values[i].text, expected[i]) << "rule " << i;
    }
}

TEST(CSSParserTest, ContentStringsAreConcatenatedAndTheirEscapesDecoded) {
    using C = ComputedStyle::Content;
    const auto values = content_values_of(
        "a:after{content:\"a\" \"b\"}"                 // adjacent strings join, the space between is not text
        "b:after{content:'\\201C' \"x\" '\\201D'}"       // either quote, mixed
        "c:after{content:\"say \\\"hi\\\"\"}"           // an escaped quote does not end the string
        "d:after{content:'it\\'s'}"
        "e:after{content:\"a\\\\b\"}"                   // an escaped backslash
        "f:after{content:\"\\A\"}"                      // a newline, for layout's white-space to judge
        "g:after{content:\"\\BB x\"}"                   // a short escape ends at the space
        "h:after{content:\"\" \"\"}"                    // two empty strings are still empty
        "i:after{content:\"\\2022\" / \"bullet\"}"     // alternative text is for speech
        "j:after{content:\"/* not a comment */\"}"
        "k:after{content:\"x\" !important}");
    ASSERT_EQ(values.size(), 11u);
    EXPECT_EQ(values[0].text, "ab");
    EXPECT_EQ(values[1].text, "\xE2\x80\x9Cx\xE2\x80\x9D");
    EXPECT_EQ(values[2].text, "say \"hi\"");
    EXPECT_EQ(values[3].text, "it's");
    EXPECT_EQ(values[4].text, "a\\b");
    EXPECT_EQ(values[5].text, "\n");
    EXPECT_EQ(values[6].text, "\xC2\xBBx");
    EXPECT_EQ(values[7].kind, C::EmptyString);
    EXPECT_TRUE(values[7].text.empty());
    EXPECT_EQ(values[8].text, "\xE2\x80\xA2");
    EXPECT_EQ(values[9].text, "/* not a comment */");
    EXPECT_EQ(values[10].text, "x");
    for (size_t i : {0u, 1u, 2u, 3u, 4u, 5u, 6u, 8u, 9u, 10u}) {
        EXPECT_EQ(values[i].kind, C::String) << "rule " << i;
    }
}

TEST(CSSParserTest, ContentKeywordsAreNotStrings) {
    using C = ComputedStyle::Content;
    const auto values = content_values_of(
        "a:after{content:none} b:after{content:normal} c:after{content:NONE} d:after{content:\"normal\"}"
        "e:after{content:inherit}");
    ASSERT_EQ(values.size(), 5u);
    EXPECT_EQ(values[0].kind, C::None);
    EXPECT_EQ(values[1].kind, C::Normal);
    EXPECT_EQ(values[2].kind, C::None);
    EXPECT_EQ(values[3].kind, C::String);
    EXPECT_EQ(values[3].text, "normal");
    EXPECT_EQ(values[4].kind, C::Normal);
}

// An unsupported VALUE is more dangerous than an unsupported property: each of
// these would otherwise leave a pseudo-element that silently shows nothing, or
// worse, half of what was asked. Each must be `Unsupported` whole and must be
// named in a warning.
TEST(CSSParserTest, ContentThatIsNotAPlainStringIsUnsupportedAndWarnsNamingTheValue) {
    testing::internal::CaptureStderr();
    const auto values = content_values_of(
        // novinky.cz, verbatim: the numbered-list badge.
        ".g_d1 .c_cw .c_cx:before{align-items:center;background-color:#e0ecf9;border-radius:50%;color:#80c0ff;"
        "content:counter(li);display:flex;flex-shrink:0;height:24px;justify-content:center;margin-bottom:8px;"
        "margin-right:8px;width:24px;z-index:1}"
        "a:after{content:attr(data-zz-title)}"
        "b:after{content:url(zz-icon.png)}"
        "c:after{content:open-quote}"
        "d:after{content:\"(\" attr(href) \")\"}"
        "e:after{content:counters(zz-item, \".\") \" \"}"
        "f:after{content:zz-bogus}"
        "g:after{content:/ \"zz-alt-only\"}"
        "ok:after{content:\"zz-fine\"} ok2:after{content:none} ok3:after{content:\"\"}");
    const std::string log = testing::internal::GetCapturedStderr();
    ASSERT_EQ(values.size(), 11u);
    for (size_t i = 0; i < 8; ++i) {
        EXPECT_EQ(values[i].kind, ComputedStyle::Content::Unsupported) << "rule " << i;
        EXPECT_TRUE(values[i].text.empty()) << "rule " << i << ": no half-rendered text";
    }
    // The warning lines exist only in a build that logs at WARN or above; CI
    // builds at ERROR, where the classification above is all there is to check.
#if HB_LOG_LEVEL >= 2
    for (const char* named : {"content: counter(li)", "content: attr(data-zz-title)", "zz-icon.png",
                              "content: open-quote", "attr(href)", "counters(zz-item", "content: zz-bogus",
                              "zz-alt-only"}) {
        EXPECT_NE(log.find(named), std::string::npos) << "no warning names `" << named << "`";
    }
    EXPECT_EQ(log.find("zz-fine"), std::string::npos) << "a string is supported and must not warn";
#else
    (void)log;
#endif
}

// T-CSS-RECURSION-DEPTH-1. Every parser function that calls itself did so as
// deep as the stylesheet nested, and 4000 levels of `minmax(` or of
// `@media screen{` ended Hummingbird.exe with STACK_OVERFLOW. All of them now
// share one limit (`kMaxNestingDepth`).
//
// The depths here are a few times the limit, not thousands: far over it, and
// harmless to the rest of the suite on a small stack if the limit is ever lost.
namespace {
std::string repeated(std::string_view piece, int count) {
    std::string out;
    for (int i = 0; i < count; ++i) out += piece;
    return out;
}
}  // namespace

TEST(CSSParserTest, AGridTrackNestedPastTheNestingLimitDropsItsDeclarationAndIsNamed) {
    const auto canonical = [](int depth) -> std::string {
        Parser parser(".g { grid-template-columns: 50px; grid-template-columns: " + repeated("minmax(", depth) +
                      "120px" + repeated(")", depth) + "; }");
        auto sheet = parser.parse();
        if (sheet.rules.size() != 1u || sheet.rules[0].declarations.empty()) return "<no rule>";
        return sheet.rules[0].declarations.back().value.ident;
    };
    EXPECT_EQ(canonical(kMaxNestingDepth), "120px") << "nesting at the limit is still read";
    testing::internal::CaptureStderr();
    EXPECT_EQ(canonical(kMaxNestingDepth + 1), "50px") << "the earlier declaration stands";
    EXPECT_EQ(canonical(kMaxNestingDepth * 4), "50px");
    const std::string log = testing::internal::GetCapturedStderr();
#if HB_LOG_LEVEL >= 2
    EXPECT_NE(log.find("declaration dropped: grid-template-columns: minmax(minmax("), std::string::npos) << log;
    EXPECT_LT(log.size(), 2000u) << "the value is quoted up to a length, not whole";
#else
    (void)log;
#endif
}

TEST(CSSParserTest, AtRulesNestedPastTheNestingLimitAreSkippedWithoutLosingWhatFollows) {
    const auto rules = [](int depth) {
        Parser parser(repeated("@media screen{", depth) + ".in{color:red}" + repeated("}", depth) +
                      ".after{color:blue}");
        return parser.parse().rules.size();
    };
    EXPECT_EQ(rules(kMaxNestingDepth), 2u) << "nesting at the limit is still read";
    EXPECT_EQ(rules(kMaxNestingDepth + 1), 1u) << "only the rule after the nest is left";
    EXPECT_EQ(rules(kMaxNestingDepth * 4), 1u);
}

TEST(CSSParserTest, ASelectorNestedPastTheNestingLimitDropsItsRule) {
    const auto rules = [](int depth) {
        Parser parser("p" + repeated(":not(", depth) + ".a" + repeated(")", depth) + "{color:red} .after{color:blue}");
        return parser.parse().rules.size();
    };
    EXPECT_EQ(rules(kMaxNestingDepth), 2u) << "nesting at the limit is still read";
    EXPECT_EQ(rules(kMaxNestingDepth + 1), 1u);
    EXPECT_EQ(rules(kMaxNestingDepth * 4), 1u);
}

// The matcher follows a selector with one call per compound, and across `+`
// and `~` neither that depth nor the time is bounded by the DOM depth limit:
// `p+p+...+p`, 8000 long over 8000 paragraphs, took over a minute to style.
TEST(CSSParserTest, ASelectorOfTooManyCompoundsDropsItsRule) {
    const auto rules = [](int compounds) {
        Parser parser("p" + repeated("+p", compounds - 1) + "{color:red} .after{color:blue}");
        return parser.parse().rules.size();
    };
    EXPECT_EQ(rules(kMaxSelectorCompounds), 2u);
    EXPECT_EQ(rules(kMaxSelectorCompounds + 1), 1u);
    EXPECT_EQ(rules(8000), 1u) << "the reported length";
}

// T-LAYOUT-GRID-AUTO-FIT-FREEZE-1, parser half. The limit was on the NUMBER in
// `repeat()`, so a long group repeated a thousand times was a million tracks.
// It is on the tracks a value expands to, or hands to layout to repeat.
TEST(CSSParserTest, AGridTrackListIsLimitedInTracksNotInRepetitions) {
    const auto tracks = [](const std::string& value) -> int {
        Parser parser(".g { grid-template-columns: " + value + "; }");
        auto sheet = parser.parse();
        if (sheet.rules.size() != 1u || sheet.rules[0].declarations.size() != 1u) return -1;
        const std::string& text = sheet.rules[0].declarations[0].value.ident;
        return static_cast<int>(std::count(text.begin(), text.end(), ' ')) + 1;
    };
    const std::string limit = std::to_string(kMaxGridTracks);
    EXPECT_EQ(tracks("repeat(" + limit + ", 1px)"), kMaxGridTracks);
    EXPECT_EQ(tracks("repeat(" + limit + ", 1px 2px)"), -1) << "twice the limit from one repeat()";
    EXPECT_EQ(tracks("repeat(" + limit + ", 1px) 1px"), -1) << "one track past the limit";
    EXPECT_EQ(tracks(repeated("repeat(10, 1px) ", kMaxGridTracks / 10)), kMaxGridTracks);
    EXPECT_EQ(tracks(repeated("repeat(10, 1px) ", kMaxGridTracks / 10 + 1)), -1) << "many small repeats add up";
    EXPECT_EQ(tracks(repeated("1px ", kMaxGridTracks + 1)), -1) << "written out in full";
    // The reviewer's rule, verbatim: a group of 1000 tracks to auto-fit. It is
    // at the limit, so it is passed on (two brackets beside the tracks), and
    // layout repeats it once; one track more and it is dropped.
    EXPECT_EQ(tracks("repeat(auto-fit, " + repeated("0.001px ", kMaxGridTracks) + ")"), kMaxGridTracks + 2);
    EXPECT_EQ(tracks("repeat(auto-fit, " + repeated("0.001px ", kMaxGridTracks + 1) + ")"), -1);
    EXPECT_EQ(tracks("repeat(auto-fill, " + repeated("1px ", kMaxGridTracks + 1) + ")"), -1);
}

// A line or span too large for an int had no defined conversion, and two large
// lines overflowed their difference. They are held to a range the grid limit is
// far inside of, so layout's own clamp sees an honest "very large".
TEST(CSSParserTest, HugeGridLinesAndSpansAreHeldToARange) {
    const auto canonical = [](const std::string& value) -> std::string {
        Parser parser(".i { grid-row: " + value + "; }");
        auto sheet = parser.parse();
        if (sheet.rules.size() != 1u || sheet.rules[0].declarations.size() != 1u) return "<dropped>";
        return sheet.rules[0].declarations[0].value.ident;
    };
    EXPECT_EQ(canonical("3 / span 2"), "3/2") << "an ordinary placement is untouched";
    EXPECT_EQ(canonical("99999999999"), "1000000/1");
    EXPECT_EQ(canonical("span 99999999999"), "0/1000000");
    EXPECT_EQ(canonical("-2000000000 / 2000000000"), "0/2000000") << "a negative start line is auto, as before";
}
