#include "style/registry/CssPropertyRegistry.h"

#include <gtest/gtest.h>

#include <array>

#include "core/ArenaAllocator.h"
#include "core/dom/DomFactory.h"
#include "core/dom/Element.h"
#include "core/dom/Node.h"
#include "html/HtmlTagNames.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"

using namespace Hummingbird::Css;
using namespace Hummingbird::DOM;

namespace {

template <typename Enum>
constexpr size_t enum_index(Enum value) {
    return static_cast<size_t>(value);
}

}  // namespace

TEST(CssPropertyRegistryTest, MapsCanonicalAndAliasNames) {
    EXPECT_EQ(PropertyRegistry::parse_property_name("margin"), Property::Margin);
    EXPECT_EQ(PropertyRegistry::parse_property_name("-webkit-box-sizing"), Property::BoxSizing);
    EXPECT_EQ(PropertyRegistry::canonical_property_name(Property::BoxSizing), "box-sizing");
    EXPECT_TRUE(PropertyRegistry::canonical_property_name(Property::Unknown).empty());
}

TEST(CssPropertyRegistryTest, IdentifiesVendorPrefixedNames) {
    EXPECT_TRUE(PropertyRegistry::is_vendor_prefixed_name("-webkit-user-select"));
    EXPECT_TRUE(PropertyRegistry::is_vendor_prefixed_name("-moz-appearance"));
    EXPECT_TRUE(PropertyRegistry::is_vendor_prefixed_name("-ms-overflow-style"));
    EXPECT_TRUE(PropertyRegistry::is_vendor_prefixed_name("-o-transition"));
    EXPECT_TRUE(PropertyRegistry::is_vendor_prefixed_name("-khtml-user-select"));
    EXPECT_FALSE(PropertyRegistry::is_vendor_prefixed_name("margin"));
    EXPECT_FALSE(PropertyRegistry::is_vendor_prefixed_name("--custom-prop"));
    EXPECT_FALSE(PropertyRegistry::is_vendor_prefixed_name("bogus"));
}

TEST(CssPropertyRegistryTest, AliasesPrefixedTextOverflow) {
    EXPECT_EQ(PropertyRegistry::parse_property_name("-o-text-overflow"), Property::TextOverflow);
    EXPECT_EQ(PropertyRegistry::parse_property_name("-ms-text-overflow"), Property::TextOverflow);
}

TEST(CssPropertyRegistryTest, EntriesRoundTripAndHooksExist) {
    for (const auto& entry : PropertyRegistry::entries()) {
        EXPECT_EQ(PropertyRegistry::parse_property_name(entry.name), entry.property);
        EXPECT_FALSE(PropertyRegistry::canonical_property_name(entry.property).empty());
        EXPECT_NE(PropertyRegistry::parser_hook(entry.property), PropertyRegistry::ParserHook::Unknown);
        EXPECT_NE(PropertyRegistry::applier_hook(entry.property), PropertyRegistry::ApplyHook::Unknown);
    }
}

TEST(CssPropertyRegistryTest, PropertyListMetadataMatchesRegistryAccessors) {
    for (const auto& entry : PropertyRegistry::property_list()) {
        EXPECT_EQ(PropertyRegistry::parse_property_name(entry.name), entry.property);
        EXPECT_EQ(PropertyRegistry::parse_property_name(entry.canonical_name), entry.property);
        EXPECT_EQ(PropertyRegistry::canonical_property_name(entry.property), entry.canonical_name);
        EXPECT_EQ(PropertyRegistry::parser_hook(entry.property), entry.parser_hook);
        EXPECT_EQ(PropertyRegistry::applier_hook(entry.property), entry.applier_hook);
    }
}

TEST(CssPropertyRegistryTest, EveryTypedHookIsUsedByAtLeastOneProperty) {
    // Size to the Count sentinel so the arrays span the whole enum; otherwise
    // hooks enumerated after the chosen bound would write out of bounds.
    std::array<bool, enum_index(PropertyRegistry::ParserHook::Count)> parser_seen{};
    std::array<bool, enum_index(PropertyRegistry::ApplyHook::Count)> applier_seen{};

    for (const auto& entry : PropertyRegistry::property_list()) {
        parser_seen[enum_index(entry.parser_hook)] = true;
        applier_seen[enum_index(entry.applier_hook)] = true;
    }

    for (size_t i = enum_index(PropertyRegistry::ParserHook::parse_identifier); i < parser_seen.size(); ++i) {
        EXPECT_TRUE(parser_seen[i]) << "Missing parser hook coverage for id " << i;
    }
    for (size_t i = enum_index(PropertyRegistry::ApplyHook::apply_display); i < applier_seen.size(); ++i) {
        EXPECT_TRUE(applier_seen[i]) << "Missing applier hook coverage for id " << i;
    }
}

TEST(CssPropertyRegistryTest, ParserDispatchesMarginThroughHook) {
    ASSERT_EQ(PropertyRegistry::parser_hook(Property::Margin), PropertyRegistry::ParserHook::parse_margin_shorthand);

    Parser parser("div { margin: 1px 2px; }");
    auto sheet = parser.parse();
    ASSERT_EQ(sheet.rules.size(), 1u);
    const auto& decls = sheet.rules[0].declarations;
    ASSERT_EQ(decls.size(), 4u);
    EXPECT_EQ(decls[0].property, Property::MarginTop);
    EXPECT_EQ(decls[1].property, Property::MarginRight);
    EXPECT_EQ(decls[2].property, Property::MarginBottom);
    EXPECT_EQ(decls[3].property, Property::MarginLeft);
}

TEST(CssPropertyRegistryTest, ApplierDispatchesAliasThroughHook) {
    ASSERT_EQ(PropertyRegistry::parse_property_name("-webkit-box-sizing"), Property::BoxSizing);
    ASSERT_EQ(PropertyRegistry::applier_hook(Property::BoxSizing), PropertyRegistry::ApplyHook::apply_box_sizing);

    Hummingbird::Core::ArenaAllocator arena(1024);
    auto root = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);

    Parser parser("div { -webkit-box-sizing: border-box; }");
    auto sheet = parser.parse();

    StyleEngine engine;
    engine.apply(sheet, root.get());

    auto style = root->get_computed_style();
    ASSERT_TRUE(style);
    EXPECT_EQ(style->box_sizing, ComputedStyle::BoxSizing::BorderBox);
}

TEST(CssPropertyRegistryTest, BackgroundRepeatUsesDedicatedParserHook) {
    EXPECT_EQ(PropertyRegistry::parse_property_name("background-repeat"), Property::BackgroundRepeat);
    EXPECT_EQ(PropertyRegistry::parser_hook(Property::BackgroundRepeat),
              PropertyRegistry::ParserHook::parse_background_repeat);
}

TEST(CssPropertyRegistryTest, OpacityUsesDedicatedHooks) {
    EXPECT_EQ(PropertyRegistry::parse_property_name("opacity"), Property::Opacity);
    EXPECT_EQ(PropertyRegistry::parser_hook(Property::Opacity), PropertyRegistry::ParserHook::parse_opacity);
    EXPECT_EQ(PropertyRegistry::applier_hook(Property::Opacity), PropertyRegistry::ApplyHook::apply_opacity);
}

// CSS Compatibility Standard §3.4.1 (legacy name aliases) and §3.4.4 (property
// mappings), the flexbox rows whose target property exists here.
TEST(CssPropertyRegistryTest, AliasesLegacyPrefixedFlexbox) {
    struct Row {
        std::string_view legacy;
        Property property;
    };
    const Row rows[] = {
        {"-webkit-flex", Property::Flex},
        {"-webkit-flex-basis", Property::FlexBasis},
        {"-webkit-flex-direction", Property::FlexDirection},
        {"-webkit-flex-flow", Property::FlexFlow},
        {"-webkit-flex-grow", Property::FlexGrow},
        {"-webkit-flex-shrink", Property::FlexShrink},
        {"-webkit-flex-wrap", Property::FlexWrap},
        {"-webkit-justify-content", Property::JustifyContent},
        {"-webkit-align-items", Property::AlignItems},
        {"-webkit-order", Property::Order},
        {"-webkit-box-orient", Property::FlexDirection},
        {"-webkit-box-pack", Property::JustifyContent},
        {"-webkit-box-align", Property::AlignItems},
        {"-webkit-box-flex", Property::FlexGrow},
        {"-webkit-box-ordinal-group", Property::Order},
    };
    for (const auto& row : rows) {
        EXPECT_EQ(PropertyRegistry::parse_property_name(row.legacy), row.property) << row.legacy;
    }
    // Not in the standard's table, so not an alias of anything.
    EXPECT_EQ(PropertyRegistry::parse_property_name("-webkit-box-direction"), Property::Unknown);

    EXPECT_TRUE(PropertyRegistry::has_legacy_keywords("-webkit-box-orient"));
    EXPECT_FALSE(PropertyRegistry::has_legacy_keywords("-webkit-flex-direction"));
    EXPECT_FALSE(PropertyRegistry::has_legacy_keywords("flex-direction"));
    EXPECT_EQ(PropertyRegistry::legacy_keyword("-webkit-box-orient", "vertical"), std::string_view("column"));
    EXPECT_EQ(PropertyRegistry::legacy_keyword("-webkit-box-pack", "justify"), std::string_view("space-between"));
    EXPECT_FALSE(PropertyRegistry::legacy_keyword("-webkit-box-orient", "column").has_value());
    EXPECT_FALSE(PropertyRegistry::legacy_keyword("flex-direction", "vertical").has_value());
}
