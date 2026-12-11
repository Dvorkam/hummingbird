#include "style/registry/CssPropertyRegistry.h"

#include "style/registry/CssPropertyList.h"
#include "style/registry/CssPropertyNames.h"
#include "style/registry/CssValueNames.h"

namespace Hummingbird::Css::PropertyRegistry {

static constexpr PropertyEntry kEntries[] = {
#define HB_CSS_PROPERTY(property_id, name_id, css_name, canonical_name, parser_hook, applier_hook, flags) \
    {css_name, Property::property_id},
#define HB_CSS_PROPERTY_ALIAS(property_id, name_id, css_name, canonical_name, parser_hook, applier_hook, flags) \
    {css_name, Property::property_id},
#include "style/registry/CssPropertyList.inl"
#undef HB_CSS_PROPERTY_ALIAS
#undef HB_CSS_PROPERTY
};

Property parse_property_name(std::string_view name) {
    for (const auto& entry : kEntries) {
        if (name == entry.name) {
            return entry.property;
        }
    }
    return Property::Unknown;
}

bool is_supported_property(std::string_view name) {
    return parse_property_name(name) != Property::Unknown;
}

bool is_vendor_prefixed_name(std::string_view name) {
    return name.starts_with("-webkit-") || name.starts_with("-moz-") || name.starts_with("-ms-") ||
           name.starts_with("-o-") || name.starts_with("-khtml-");
}

namespace {

struct LegacyKeyword {
    std::string_view property_name;
    std::string_view legacy;
    std::string_view standard;
};

// The 2009 box model's keywords (the `-webkit-box-*` properties as WebKit
// shipped them) beside the flex keyword each one means.
constexpr LegacyKeyword kLegacyKeywords[] = {
    {PropertyNames::WebkitBoxOrient, "horizontal", ValueNames::Row},
    {PropertyNames::WebkitBoxOrient, "inline-axis", ValueNames::Row},
    {PropertyNames::WebkitBoxOrient, "vertical", ValueNames::Column},
    {PropertyNames::WebkitBoxOrient, "block-axis", ValueNames::Column},
    {PropertyNames::WebkitBoxPack, "start", ValueNames::FlexStart},
    {PropertyNames::WebkitBoxPack, "end", ValueNames::FlexEnd},
    {PropertyNames::WebkitBoxPack, "center", ValueNames::Center},
    {PropertyNames::WebkitBoxPack, "justify", ValueNames::SpaceBetween},
    {PropertyNames::WebkitBoxAlign, "start", ValueNames::FlexStart},
    {PropertyNames::WebkitBoxAlign, "end", ValueNames::FlexEnd},
    {PropertyNames::WebkitBoxAlign, "center", ValueNames::Center},
    {PropertyNames::WebkitBoxAlign, "baseline", ValueNames::Baseline},
    {PropertyNames::WebkitBoxAlign, "stretch", ValueNames::Stretch},
};

}  // namespace

bool has_legacy_keywords(std::string_view property_name) {
    for (const auto& entry : kLegacyKeywords) {
        if (entry.property_name == property_name) {
            return true;
        }
    }
    return false;
}

std::optional<std::string_view> legacy_keyword(std::string_view property_name, std::string_view keyword) {
    for (const auto& entry : kLegacyKeywords) {
        if (entry.property_name == property_name && entry.legacy == keyword) {
            return entry.standard;
        }
    }
    return std::nullopt;
}

std::span<const PropertyEntry> entries() {
    return kEntries;
}

std::string_view canonical_property_name(Property property) {
    for (const auto& entry : property_list()) {
        if (entry.property == property) {
            return entry.canonical_name;
        }
    }
    return {};
}

ParserHook parser_hook(Property property) {
    for (const auto& entry : property_list()) {
        if (entry.property == property) {
            return entry.parser_hook;
        }
    }
    return ParserHook::Unknown;
}

ApplyHook applier_hook(Property property) {
    for (const auto& entry : property_list()) {
        if (entry.property == property) {
            return entry.applier_hook;
        }
    }
    return ApplyHook::Unknown;
}

}  // namespace Hummingbird::Css::PropertyRegistry
