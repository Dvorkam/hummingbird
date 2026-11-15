#include "style/compute/apply/ApplyLayout.h"

#include <algorithm>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/dom/Element.h"
#include "core/utils/ColorUtils.h"
#include "core/utils/Log.h"
#include "core/utils/ParseUtils.h"
#include "core/utils/StringUtils.h"
#include "core/utils/WarnOnce.h"
#include "html/HtmlAttributeNames.h"
#include "style/compute/StyleValueUtils.h"
#include "style/registry/CssValueNames.h"

namespace Hummingbird::Css::Apply {

namespace {
std::optional<std::pair<float, float>> parse_transform_translate(
    std::string_view text, const StyleValueUtils::LengthResolutionContext& length_context) {
    auto trimmed = Core::Utils::trim_ascii_whitespace(text);
    if (trimmed.empty() || trimmed == ValueNames::None) {
        return std::nullopt;
    }

    auto parse_length_from_tokens = [&](const std::vector<std::string_view>& tokens,
                                        size_t& index) -> std::optional<float> {
        if (index >= tokens.size()) {
            return std::nullopt;
        }
        auto value = StyleValueUtils::parse_length_token(tokens[index], length_context);
        if (value) {
            ++index;
            return *value;
        }
        auto number = Core::Utils::parse_float(tokens[index]);
        if (!number) {
            return std::nullopt;
        }
        float out = *number;
        ++index;
        if (index < tokens.size()) {
            if (tokens[index] == ValueNames::Px) {
                ++index;
            } else if (tokens[index] == ValueNames::Em) {
                out *= length_context.font_size;
                ++index;
            } else if (tokens[index] == ValueNames::Rem) {
                out *= length_context.root_font_size;
                ++index;
            }
        }
        return out;
    };

    auto parse_args = [&](std::string_view args) -> std::optional<std::pair<float, float>> {
        args = Core::Utils::trim_ascii_whitespace(args);
        if (args.empty()) {
            return std::nullopt;
        }
        size_t comma = args.find(',');
        std::string_view first = args;
        std::string_view second;
        if (comma != std::string_view::npos) {
            first = args.substr(0, comma);
            second = args.substr(comma + 1);
        }
        auto x = StyleValueUtils::parse_length_or_number(first, length_context);
        if (!x) {
            return std::nullopt;
        }
        float y_value = 0.0f;
        if (!second.empty()) {
            auto y = StyleValueUtils::parse_length_or_number(second, length_context);
            if (!y) {
                return std::nullopt;
            }
            y_value = *y;
        }
        return std::make_pair(*x, y_value);
    };

    if (trimmed.starts_with("translate(") && trimmed.ends_with(")")) {
        auto args = trimmed.substr(10, trimmed.size() - 11);
        return parse_args(args);
    }
    if (trimmed.starts_with("translateX(") && trimmed.ends_with(")")) {
        auto args = trimmed.substr(11, trimmed.size() - 12);
        auto value = StyleValueUtils::parse_length_or_number(args, length_context);
        if (!value) {
            return std::nullopt;
        }
        return std::make_pair(*value, 0.0f);
    }
    if (trimmed.starts_with("translateY(") && trimmed.ends_with(")")) {
        auto args = trimmed.substr(11, trimmed.size() - 12);
        auto value = StyleValueUtils::parse_length_or_number(args, length_context);
        if (!value) {
            return std::nullopt;
        }
        return std::make_pair(0.0f, *value);
    }

    auto tokens = StyleValueUtils::split_tokens(trimmed);
    if (tokens.empty()) {
        return std::nullopt;
    }
    if (tokens[0] == "translate") {
        size_t index = 1;
        auto x = parse_length_from_tokens(tokens, index);
        if (!x) {
            return std::nullopt;
        }
        float y_value = 0.0f;
        if (index < tokens.size()) {
            if (auto y = parse_length_from_tokens(tokens, index)) {
                y_value = *y;
            }
        }
        return std::make_pair(*x, y_value);
    }
    if (tokens[0] == "translateX") {
        size_t index = 1;
        auto x = parse_length_from_tokens(tokens, index);
        if (!x) {
            return std::nullopt;
        }
        return std::make_pair(*x, 0.0f);
    }
    if (tokens[0] == "translateY") {
        size_t index = 1;
        auto y = parse_length_from_tokens(tokens, index);
        if (!y) {
            return std::nullopt;
        }
        return std::make_pair(0.0f, *y);
    }
    return std::nullopt;
}

void apply_edge(EdgeSizes& edges, float value) {
    edges.top = edges.right = edges.bottom = edges.left = value;
}

// One padding side. A percentage cannot be resolved here -- it needs the
// containing block's width, which style computation does not have -- so it is
// carried through to layout and the px part is cleared, and vice versa.
//
// Both halves are written on every declaration, so a value fully REPLACES what
// was there rather than adding to it. The user-agent sheet is what makes that
// bite: it writes px straight onto the style before any author rule, so
// `padding-left: 10%` on a `<ul>` would otherwise come to the UA's 20px indent
// plus the percentage. Only that direction is observable today -- the cascade
// resolves to one winning declaration per property, and no UA default is a
// percentage -- but the halves are written together on purpose, because a
// struct updated down one path and not the other is a bug waiting for the first
// caller that sets both.
void apply_padding_side(float& px, float& percent, bool& any_percent, const Value& value,
                        const StyleValueUtils::LengthResolutionContext& length_context) {
    if (value.type == Value::Type::Length && value.length.unit == Unit::Percent) {
        px = 0.0f;
        percent = value.length.value;
        any_percent = true;
        return;
    }
    if (value.type == Value::Type::Calc) {
        px = value.calc.px;
        percent = value.calc.percent;
        any_percent = any_percent || percent != 0.0f;
        return;
    }
    px = StyleValueUtils::value_to_length(value, px, length_context);
    percent = 0.0f;
}

// A single corner radius value. Percentages are kept unresolved (they need the
// box dimensions, which only exist at paint time); absolute/font-relative
// lengths resolve to px here.
CornerRadius value_to_corner_radius(const Value& value,
                                    const StyleValueUtils::LengthResolutionContext& length_context) {
    CornerRadius corner;
    if (value.type == Value::Type::Number) {
        corner.value = std::max(0.0f, value.number);
        return corner;
    }
    if (value.type == Value::Type::Length && value.length.unit == Unit::Percent) {
        corner.value = std::max(0.0f, value.length.value);
        corner.percent = true;
        return corner;
    }
    corner.value = std::max(0.0f, StyleValueUtils::value_to_length(value, 0.0f, length_context));
    return corner;
}

// One parsed shadow with its lengths resolved to px. `box-shadow` and
// `text-shadow` each carried a verbatim copy of this.
ComputedStyle::BoxShadow resolve_shadow(const Value::Shadow& shadow,
                                        const StyleValueUtils::LengthResolutionContext& length_context) {
    auto to_px = [&](const Length& length) {
        if (length.unit == Unit::Px) return length.value;
        if (length.unit == Unit::Em) return length.value * length_context.font_size;
        if (length.unit == Unit::Rem) return length.value * length_context.root_font_size;
        return 0.0f;
    };
    ComputedStyle::BoxShadow resolved;
    resolved.offset_x = to_px(shadow.offset_x);
    resolved.offset_y = to_px(shadow.offset_y);
    resolved.blur = std::max(0.0f, to_px(shadow.blur));
    resolved.color = shadow.color;
    return resolved;
}

void apply_optional_length(std::optional<ComputedStyle::LengthValue>& target, const Value& value,
                           const StyleValueUtils::LengthResolutionContext& length_context) {
    // `auto` unsets the length. This matters when it overrides an earlier value
    // such as a UA default (e.g. an <input> submit button whose author CSS says
    // `height:auto` must drop our default 24px height so it can size/stretch).
    if (value.type == Value::Type::Identifier && value.ident == ValueNames::Auto) {
        target.reset();
        return;
    }
    if (value.type == Value::Type::Length) {
        if (value.length.unit == Unit::Px) {
            target = ComputedStyle::LengthValue::from_px(value.length.value);
        } else if (value.length.unit == Unit::Em) {
            target = ComputedStyle::LengthValue::from_px(value.length.value * length_context.font_size);
        } else if (value.length.unit == Unit::Rem) {
            target = ComputedStyle::LengthValue::from_px(value.length.value * length_context.root_font_size);
        } else if (value.length.unit == Unit::Percent) {
            target = ComputedStyle::LengthValue::from_percent(value.length.value);
        }
    } else if (value.type == Value::Type::Number) {
        target = ComputedStyle::LengthValue::from_px(value.number);
    } else if (value.type == Value::Type::Calc) {
        ComputedStyle::LengthValue length;
        length.px = value.calc.px;
        length.percent = value.calc.percent;
        length.has_percent = value.calc.has_percent;
        target = length;
    }
}

void apply_length(float& target, const Value& value, const StyleValueUtils::LengthResolutionContext& length_context) {
    target = StyleValueUtils::value_to_length(value, target, length_context);
}

void apply_margin_value(float& target, float& percent, bool& any_percent, bool& auto_flag, const Value& value,
                        const StyleValueUtils::LengthResolutionContext& length_context) {
    if (value.type == Value::Type::Identifier && value.ident == ValueNames::Auto) {
        auto_flag = true;
        target = 0.0f;
        percent = 0.0f;
        return;
    }
    auto_flag = false;
    if (value.type == Value::Type::Length && value.length.unit == Unit::Percent) {
        target = 0.0f;
        percent = value.length.value;
        any_percent = true;
        return;
    }
    if (value.type == Value::Type::Calc) {
        target = value.calc.px;
        percent = value.calc.percent;
        any_percent = any_percent || percent != 0.0f;
        return;
    }
    percent = 0.0f;
    target = StyleValueUtils::value_to_length(value, target, length_context);
}

// The single source of truth for "is this identifier a border-style keyword".
// It has to be, because the value is recognised in TWO places — here, and in
// the `border` shorthand expander — and the two lists disagreeing is exactly
// how `dashed` came to be dropped: the shorthand did not know it, so
// `border: 2px dashed red` left border-style at its initial `none` and painted
// nothing at all while still reserving 2px (T-CSS-BORDER-STYLE-VALUES-1).
std::optional<ComputedStyle::BorderStyle> border_style_from_ident(std::string_view ident) {
#define HB_CSS_BORDER_STYLE_CASE(enum_name, value_name) \
    if (ident == (value_name)) return ComputedStyle::BorderStyle::enum_name;
    HB_CSS_BORDER_STYLES(HB_CSS_BORDER_STYLE_CASE)
#undef HB_CSS_BORDER_STYLE_CASE
    return std::nullopt;
}

void apply_border_style(ComputedStyle::BorderStyle& side, const Value& value) {
    if (value.type != Value::Type::Identifier) return;
    if (auto parsed = border_style_from_ident(value.ident)) {
        side = *parsed;
    }
}

std::optional<Color> parse_outline_color_token(std::string_view token) {
    token = Core::Utils::trim_ascii_whitespace(token);
    if (token.empty()) {
        return std::nullopt;
    }
    if (token.starts_with("#")) {
        return Core::Utils::parse_hex_color(token.substr(1));
    }
    // The shared table. This was the THIRD private copy of the same four names
    // (T-CSS-TRANSPARENT-KEYWORD-1) — `outline: 1px solid transparent` painted
    // an opaque black outline for the same reason the border did.
    //
    // Deliberately not `parse_html_color`: the token comes from splitting an
    // identifier value, so accepting bare hex would read `outline: 1px solid
    // beaded` as a colour.
    return Core::Utils::parse_named_color(token);
}

void apply_outline_shorthand(ComputedStyle& style, const Value& value,
                             const StyleValueUtils::LengthResolutionContext& length_context) {
    if (value.type != Value::Type::Identifier) {
        return;
    }
    for (auto token : StyleValueUtils::split_tokens(value.ident)) {
        if (auto length = StyleValueUtils::parse_length_token(token, length_context)) {
            style.outline_width = std::max(0.0f, *length);
            continue;
        }
        if (auto color = parse_outline_color_token(token)) {
            style.outline_color = *color;
        }
    }
}

void apply_position_value(ComputedStyle& style, const Value& value) {
    if (value.type != Value::Type::Identifier) {
        return;
    }
    const auto& ident = value.ident;
    if (ident == ValueNames::Relative) {
        style.position = ComputedStyle::Position::Relative;
    } else if (ident == ValueNames::Absolute) {
        style.position = ComputedStyle::Position::Absolute;
    } else if (ident == ValueNames::Fixed) {
        style.position = ComputedStyle::Position::Fixed;
    } else if (ident == ValueNames::Sticky) {
        style.position = ComputedStyle::Position::Sticky;
    } else if (ident == ValueNames::Static) {
        style.position = ComputedStyle::Position::Static;
    }
}

std::optional<ComputedStyle::Overflow> parse_overflow_value(const Value& value) {
    if (value.type != Value::Type::Identifier) {
        return std::nullopt;
    }
    if (value.ident == ValueNames::Visible) {
        return ComputedStyle::Overflow::Visible;
    }
    if (value.ident == ValueNames::Hidden) {
        return ComputedStyle::Overflow::Hidden;
    }
    // `clip` maps to Hidden: the two differ only in scroll affordances
    // (programmatic scrolling, overflow-clip-margin), none of which exist yet —
    // both mean "clip paint at the padding box" (8.5.3). Revisit with M10's
    // scroll containers.
    if (value.ident == ValueNames::Clip) {
        return ComputedStyle::Overflow::Hidden;
    }
    if (value.ident == ValueNames::Scroll) {
        return ComputedStyle::Overflow::Scroll;
    }
    if (value.ident == ValueNames::Auto) {
        return ComputedStyle::Overflow::Auto;
    }
    return std::nullopt;
}

std::optional<ComputedStyle::ObjectFit> parse_object_fit_value(const Value& value) {
    if (value.type != Value::Type::Identifier) {
        return std::nullopt;
    }
    if (value.ident == ValueNames::Fill) {
        return ComputedStyle::ObjectFit::Fill;
    }
    if (value.ident == ValueNames::Contain) {
        return ComputedStyle::ObjectFit::Contain;
    }
    if (value.ident == ValueNames::Cover) {
        return ComputedStyle::ObjectFit::Cover;
    }
    if (value.ident == ValueNames::None) {
        return ComputedStyle::ObjectFit::None;
    }
    if (value.ident == ValueNames::ScaleDown) {
        return ComputedStyle::ObjectFit::ScaleDown;
    }
    return std::nullopt;
}

void apply_z_index_value(ComputedStyle& style, const Value& value) {
    if (value.type == Value::Type::Number) {
        style.z_index = static_cast<int>(value.number);
    } else if (value.type == Value::Type::Identifier && value.ident == ValueNames::Auto) {
        style.z_index.reset();
    }
}

void apply_opacity_value(ComputedStyle& style, const Value& value) {
    float opacity = style.opacity;
    if (value.type == Value::Type::Number) {
        opacity = value.number;
    } else if (value.type == Value::Type::Length && value.length.unit == Unit::Percent) {
        opacity = value.length.value / 100.0f;
    } else {
        return;
    }
    style.opacity = std::clamp(opacity, 0.0f, 1.0f);
}

// Every `display` keyword this engine parses, in one table. The table family
// is here in full (CSS 2.1 §17.2), each as a value of its own: whether a box
// can honour `table-cell` is layout's question, and it can only ask it if the
// cascade did not answer "block" first (T-CSS-DISPLAY-TABLE-VALUE-1).
std::optional<ComputedStyle::Display> display_keyword(std::string_view ident) {
    struct Keyword {
        std::string_view name;
        ComputedStyle::Display display;
    };
    static constexpr Keyword kKeywords[] = {
        {ValueNames::None, ComputedStyle::Display::None},
        {ValueNames::Inline, ComputedStyle::Display::Inline},
        {ValueNames::InlineBlock, ComputedStyle::Display::InlineBlock},
        {ValueNames::ListItem, ComputedStyle::Display::ListItem},
        {ValueNames::Block, ComputedStyle::Display::Block},
        {ValueNames::Flex, ComputedStyle::Display::Flex},
        {ValueNames::InlineFlex, ComputedStyle::Display::InlineFlex},
        {ValueNames::Grid, ComputedStyle::Display::Grid},
        {ValueNames::Table, ComputedStyle::Display::Table},
        {ValueNames::InlineTable, ComputedStyle::Display::InlineTable},
        {ValueNames::TableRowGroup, ComputedStyle::Display::TableRowGroup},
        {ValueNames::TableHeaderGroup, ComputedStyle::Display::TableHeaderGroup},
        {ValueNames::TableFooterGroup, ComputedStyle::Display::TableFooterGroup},
        {ValueNames::TableRow, ComputedStyle::Display::TableRow},
        {ValueNames::TableCell, ComputedStyle::Display::TableCell},
        {ValueNames::TableColumnGroup, ComputedStyle::Display::TableColumnGroup},
        {ValueNames::TableColumn, ComputedStyle::Display::TableColumn},
        {ValueNames::TableCaption, ComputedStyle::Display::TableCaption},
    };
    const auto* match = std::find_if(std::begin(kKeywords), std::end(kKeywords),
                                     [&](const Keyword& keyword) { return keyword.name == ident; });
    if (match == std::end(kKeywords)) {
        return std::nullopt;
    }
    return match->display;
}

// An unrecognised `display` used to be dropped in SILENCE, leaving the element
// at whatever its tag defaults to — and a `<div>` defaults to `block`, which is
// the single most consequential wrong answer this engine can give. `display:
// contents` means the box does not exist at all and its children participate
// in the parent's formatting context; treating it as `block` is the opposite.
// `inline-flex`, `table` and `flow-root` were the same shape of mistake (the
// first two are values now; `flow-root` is still one).
//
// Unsupported PROPERTIES have warned since T-CSS-COMPAT-ALIAS-1; an
// unsupported VALUE of a supported property was invisible, which is worse,
// because the property looks handled. Chasing an 18px gap on seznam.cz cost
// several rounds partly because nothing anywhere said "there is a display here
// I do not understand". Keyed on value AND element, because "which box has it"
// is the half of the question a deduplicated value alone cannot answer.
void warn_unsupported_display(std::string_view ident, const DOM::Element* element) {
    static Core::Utils::WarnOnce unknown_display;
    std::string subject(ident);
    if (element) {
        subject += " on <" + std::string(element->get_tag_name()) + ">";
        if (const auto* classes = element->find_attribute(Hummingbird::Html::AttributeNames::Class);
            classes && !classes->empty()) {
            subject += " class='" + std::string(*classes) + "'";
        }
    }
    if (unknown_display.should_log(subject)) {
        HB_LOG_WARN("[style] Unsupported CSS display value, element keeps its default: " << subject);
    }
}

bool apply_display_value(ComputedStyle& style, const Value& value, const DOM::Element* element) {
    if (value.type != Value::Type::Identifier) {
        return false;
    }
    const auto display = display_keyword(value.ident);
    if (!display) {
        warn_unsupported_display(value.ident, element);
        return false;
    }
    style.display = *display;
    return true;
}

void apply_flex_direction_value(ComputedStyle& style, const Value& value) {
    if (value.type != Value::Type::Identifier) {
        return;
    }
    if (value.ident == ValueNames::Row) {
        style.flex_direction = ComputedStyle::FlexDirection::Row;
    } else if (value.ident == ValueNames::RowReverse) {
        style.flex_direction = ComputedStyle::FlexDirection::RowReverse;
    } else if (value.ident == ValueNames::Column) {
        style.flex_direction = ComputedStyle::FlexDirection::Column;
    } else if (value.ident == ValueNames::ColumnReverse) {
        style.flex_direction = ComputedStyle::FlexDirection::ColumnReverse;
    }
}

void apply_flex_wrap_value(ComputedStyle& style, const Value& value) {
    if (value.type != Value::Type::Identifier) {
        return;
    }
    if (value.ident == ValueNames::NoWrap) {
        style.flex_wrap = ComputedStyle::FlexWrap::NoWrap;
    } else if (value.ident == ValueNames::Wrap) {
        style.flex_wrap = ComputedStyle::FlexWrap::Wrap;
    } else if (value.ident == ValueNames::WrapReverse) {
        style.flex_wrap = ComputedStyle::FlexWrap::WrapReverse;
    }
}

void apply_justify_content_value(ComputedStyle& style, const Value& value) {
    if (value.type != Value::Type::Identifier) {
        return;
    }
    const auto& ident = value.ident;
    if (ident == ValueNames::FlexStart || ident == ValueNames::Start || ident == ValueNames::Left) {
        style.justify_content = ComputedStyle::JustifyContent::FlexStart;
    } else if (ident == ValueNames::FlexEnd || ident == ValueNames::End || ident == ValueNames::Right) {
        style.justify_content = ComputedStyle::JustifyContent::FlexEnd;
    } else if (ident == ValueNames::Center) {
        style.justify_content = ComputedStyle::JustifyContent::Center;
    } else if (ident == ValueNames::SpaceBetween) {
        style.justify_content = ComputedStyle::JustifyContent::SpaceBetween;
    } else if (ident == ValueNames::SpaceAround) {
        style.justify_content = ComputedStyle::JustifyContent::SpaceAround;
    } else if (ident == ValueNames::SpaceEvenly) {
        style.justify_content = ComputedStyle::JustifyContent::SpaceEvenly;
    }
}

void apply_align_items_value(ComputedStyle& style, const Value& value) {
    if (value.type != Value::Type::Identifier) {
        return;
    }
    const auto& ident = value.ident;
    if (ident == ValueNames::Stretch || ident == ValueNames::Normal) {
        style.align_items = ComputedStyle::AlignItems::Stretch;
    } else if (ident == ValueNames::FlexStart || ident == ValueNames::Start) {
        style.align_items = ComputedStyle::AlignItems::FlexStart;
    } else if (ident == ValueNames::FlexEnd || ident == ValueNames::End) {
        style.align_items = ComputedStyle::AlignItems::FlexEnd;
    } else if (ident == ValueNames::Center) {
        style.align_items = ComputedStyle::AlignItems::Center;
    } else if (ident == ValueNames::Baseline) {
        style.align_items = ComputedStyle::AlignItems::Baseline;
    }
}

void apply_flex_factor_value(float& target, const Value& value, float fallback) {
    if (value.type == Value::Type::Number) {
        target = std::max(0.0f, value.number);
    } else if (value.type == Value::Type::Length && value.length.unit == Unit::Unknown) {
        target = std::max(0.0f, value.length.value);
    } else {
        target = fallback;
    }
}

void apply_order_value(ComputedStyle& style, const Value& value) {
    if (value.type == Value::Type::Number) {
        style.order = static_cast<int>(value.number);
    }
}

// Decodes one canonical grid track token ("Npx"/"Nem"/"Nrem"/"N%"/"Nfr"/"auto") that
// the parser produced (see Parser::read_one_grid_track).
ComputedStyle::GridTrack parse_grid_track_token(std::string_view text,
                                                const StyleValueUtils::LengthResolutionContext& length_context) {
    using GridTrack = ComputedStyle::GridTrack;
    if (text.empty() || text == ValueNames::Auto) {
        return GridTrack::automatic();
    }
    auto ends_with = [&](std::string_view suffix) {
        return text.size() > suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
    };
    if (ends_with("fr")) {
        return GridTrack::fr(Core::Utils::parse_float(text.substr(0, text.size() - 2)).value_or(0.0f));
    }
    if (ends_with("px")) {
        return GridTrack::fixed(Core::Utils::parse_float(text.substr(0, text.size() - 2)).value_or(0.0f));
    }
    if (ends_with("rem")) {
        return GridTrack::fixed(Core::Utils::parse_float(text.substr(0, text.size() - 3)).value_or(0.0f) *
                                length_context.root_font_size);
    }
    if (ends_with("em")) {
        return GridTrack::fixed(Core::Utils::parse_float(text.substr(0, text.size() - 2)).value_or(0.0f) *
                                length_context.font_size);
    }
    if (text.back() == '%') {
        return GridTrack::percent(Core::Utils::parse_float(text.substr(0, text.size() - 1)).value_or(0.0f));
    }
    return GridTrack::automatic();
}

std::vector<ComputedStyle::GridTrack> parse_grid_track_list(
    std::string_view text, const StyleValueUtils::LengthResolutionContext& length_context) {
    std::vector<ComputedStyle::GridTrack> tracks;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t space = text.find(' ', pos);
        std::string_view token = space == std::string_view::npos ? text.substr(pos) : text.substr(pos, space - pos);
        if (!token.empty()) {
            tracks.push_back(parse_grid_track_token(token, length_context));
        }
        if (space == std::string_view::npos) break;
        pos = space + 1;
    }
    return tracks;
}

void apply_grid_property(Property property, ComputedStyle& style, const Value& value,
                         const StyleValueUtils::LengthResolutionContext& length_context) {
    if (value.type != Value::Type::Identifier) {
        return;
    }
    const std::string& text = value.ident;
    switch (property) {
        case Property::GridTemplateColumns:
            style.grid_template_columns = parse_grid_track_list(text, length_context);
            return;
        case Property::GridTemplateRows:
            style.grid_template_rows = parse_grid_track_list(text, length_context);
            return;
        case Property::GridAutoRows: {
            auto tracks = parse_grid_track_list(text, length_context);
            if (!tracks.empty()) style.grid_auto_rows = tracks.front();
            return;
        }
        case Property::GridColumn:
        case Property::GridRow: {
            ComputedStyle::GridPlacement placement;
            size_t slash = text.find('/');
            if (slash != std::string::npos) {
                placement.line = static_cast<int>(Core::Utils::parse_float(text.substr(0, slash)).value_or(0.0f));
                placement.span =
                    std::max(1, static_cast<int>(Core::Utils::parse_float(text.substr(slash + 1)).value_or(1.0f)));
            }
            if (property == Property::GridColumn) {
                style.grid_column = placement;
            } else {
                style.grid_row = placement;
            }
            return;
        }
        case Property::Gap: {
            // Canonical "<row> <col>" (px/em tracks; non-length -> 0).
            auto tracks = parse_grid_track_list(text, length_context);
            auto to_px = [](const ComputedStyle::GridTrack& t) {
                return t.kind == ComputedStyle::GridTrack::Kind::Fixed ? std::max(0.0f, t.value) : 0.0f;
            };
            if (!tracks.empty()) {
                style.row_gap = to_px(tracks[0]);
                style.column_gap = to_px(tracks.size() > 1 ? tracks[1] : tracks[0]);
            }
            return;
        }
        default:
            return;
    }
}

}  // namespace

bool apply_layout_property(Property property, const Value& value, ComputedStyle& style,
                           StyleDefaults::StyleOverrides& overrides, Context& context) {
    const StyleValueUtils::LengthResolutionContext length_context{style.font_size, context.root_font_size};
    switch (property) {
        case Property::Display:
            if (apply_display_value(style, value, context.element) && context.display_set) {
                *context.display_set = true;
            }
            return true;
        case Property::Position:
            apply_position_value(style, value);
            return true;
        case Property::Overflow:
            if (auto overflow = parse_overflow_value(value)) {
                style.overflow_x = *overflow;
                style.overflow_y = *overflow;
            }
            return true;
        case Property::OverflowY:
            if (auto overflow = parse_overflow_value(value)) {
                style.overflow_y = *overflow;
            }
            return true;
        case Property::OverflowX:
            if (auto overflow = parse_overflow_value(value)) {
                style.overflow_x = *overflow;
            }
            return true;
        case Property::ObjectFit:
            if (auto fit = parse_object_fit_value(value)) {
                style.object_fit = *fit;
            }
            return true;
        case Property::Margin:
            // Through the same helper as the longhands, so a percentage reaches
            // every side. `auto` rides along with it, which the old
            // `value_to_length` path silently dropped.
            apply_margin_value(style.margin.top, style.margin_percent.top, style.has_percent_margin,
                               style.margin_top_auto, value, length_context);
            style.margin.right = style.margin.bottom = style.margin.left = style.margin.top;
            style.margin_percent.right = style.margin_percent.bottom = style.margin_percent.left =
                style.margin_percent.top;
            style.margin_right_auto = style.margin_bottom_auto = style.margin_left_auto = style.margin_top_auto;
            return true;
        case Property::MarginTop:
            apply_margin_value(style.margin.top, style.margin_percent.top, style.has_percent_margin,
                               style.margin_top_auto, value, length_context);
            return true;
        case Property::MarginRight:
            apply_margin_value(style.margin.right, style.margin_percent.right, style.has_percent_margin,
                               style.margin_right_auto, value, length_context);
            return true;
        case Property::MarginBottom:
            apply_margin_value(style.margin.bottom, style.margin_percent.bottom, style.has_percent_margin,
                               style.margin_bottom_auto, value, length_context);
            return true;
        case Property::MarginLeft:
            apply_margin_value(style.margin.left, style.margin_percent.left, style.has_percent_margin,
                               style.margin_left_auto, value, length_context);
            return true;
        case Property::Padding:
            apply_padding_side(style.padding.top, style.padding_percent.top, style.has_percent_padding, value,
                               length_context);
            style.padding.right = style.padding.bottom = style.padding.left = style.padding.top;
            style.padding_percent.right = style.padding_percent.bottom = style.padding_percent.left =
                style.padding_percent.top;
            return true;
        case Property::PaddingTop:
            apply_padding_side(style.padding.top, style.padding_percent.top, style.has_percent_padding, value,
                               length_context);
            return true;
        case Property::PaddingRight:
            apply_padding_side(style.padding.right, style.padding_percent.right, style.has_percent_padding, value,
                               length_context);
            return true;
        case Property::PaddingBottom:
            apply_padding_side(style.padding.bottom, style.padding_percent.bottom, style.has_percent_padding, value,
                               length_context);
            return true;
        case Property::PaddingLeft:
            apply_padding_side(style.padding.left, style.padding_percent.left, style.has_percent_padding, value,
                               length_context);
            return true;
        case Property::BoxSizing:
            if (value.type == Value::Type::Identifier) {
                if (value.ident == ValueNames::BorderBox) {
                    style.box_sizing = ComputedStyle::BoxSizing::BorderBox;
                } else if (value.ident == ValueNames::ContentBox) {
                    style.box_sizing = ComputedStyle::BoxSizing::ContentBox;
                }
            }
            return true;
        case Property::Transform:
            if (value.type == Value::Type::Identifier) {
                auto translate = parse_transform_translate(value.ident, length_context);
                if (translate) {
                    style.transform_has_translate = true;
                    style.transform_translate_x = translate->first;
                    style.transform_translate_y = translate->second;
                } else {
                    style.transform_has_translate = false;
                    style.transform_translate_x = 0.0f;
                    style.transform_translate_y = 0.0f;
                }
            }
            return true;
        case Property::BorderWidth:
            apply_edge(style.border_width, StyleValueUtils::value_to_length(value, 0.0f, length_context));
            return true;
        case Property::BorderTopWidth:
            style.border_width.top = StyleValueUtils::value_to_length(value, style.border_width.top, length_context);
            return true;
        case Property::BorderRightWidth:
            style.border_width.right =
                StyleValueUtils::value_to_length(value, style.border_width.right, length_context);
            return true;
        case Property::BorderBottomWidth:
            style.border_width.bottom =
                StyleValueUtils::value_to_length(value, style.border_width.bottom, length_context);
            return true;
        case Property::BorderLeftWidth:
            style.border_width.left = StyleValueUtils::value_to_length(value, style.border_width.left, length_context);
            return true;
        case Property::BorderRadius:
            // Shorthand normally expands to the four corner longhands in the
            // parser; handle a direct value defensively as all-corners.
            style.border_radius.set_all(value_to_corner_radius(value, length_context));
            return true;
        case Property::BorderTopLeftRadius:
            style.border_radius.top_left = value_to_corner_radius(value, length_context);
            return true;
        case Property::BorderTopRightRadius:
            style.border_radius.top_right = value_to_corner_radius(value, length_context);
            return true;
        case Property::BorderBottomRightRadius:
            style.border_radius.bottom_right = value_to_corner_radius(value, length_context);
            return true;
        case Property::BorderBottomLeftRadius:
            style.border_radius.bottom_left = value_to_corner_radius(value, length_context);
            return true;
        case Property::BorderColor:
            if (value.type == Value::Type::Color) {
                style.border_color = value.color;
                style.border_edge_color = {value.color, value.color, value.color, value.color};
            }
            return true;
        case Property::BorderTopColor:
            if (value.type == Value::Type::Color) {
                style.border_edge_color.top = value.color;
            }
            return true;
        case Property::BorderRightColor:
            if (value.type == Value::Type::Color) {
                style.border_edge_color.right = value.color;
            }
            return true;
        case Property::BorderBottomColor:
            if (value.type == Value::Type::Color) {
                style.border_edge_color.bottom = value.color;
            }
            return true;
        case Property::BorderLeftColor:
            if (value.type == Value::Type::Color) {
                style.border_edge_color.left = value.color;
            }
            return true;
        case Property::Outline:
            apply_outline_shorthand(style, value, length_context);
            return true;
        case Property::OutlineWidth:
            style.outline_width =
                std::max(0.0f, StyleValueUtils::value_to_length(value, style.outline_width, length_context));
            return true;
        case Property::OutlineColor:
            if (value.type == Value::Type::Color) {
                style.outline_color = value.color;
            }
            return true;
        case Property::OutlineOffset:
            style.outline_offset = StyleValueUtils::value_to_length(value, style.outline_offset, length_context);
            return true;
        case Property::BorderStyle:
            // Shorthand normally expands to the four side longhands in the
            // parser; handle a direct value defensively as all sides.
            if (value.type == Value::Type::Identifier) {
                if (auto parsed = border_style_from_ident(value.ident)) style.border_style.set_all(*parsed);
            }
            return true;
        case Property::BorderTopStyle:
            apply_border_style(style.border_style.top, value);
            return true;
        case Property::BorderRightStyle:
            apply_border_style(style.border_style.right, value);
            return true;
        case Property::BorderBottomStyle:
            apply_border_style(style.border_style.bottom, value);
            return true;
        case Property::BorderLeftStyle:
            apply_border_style(style.border_style.left, value);
            return true;
        case Property::Width:
            apply_optional_length(style.width, value, length_context);
            return true;
        case Property::Height:
            apply_optional_length(style.height, value, length_context);
            return true;
        case Property::MinWidth:
            apply_optional_length(style.min_width, value, length_context);
            return true;
        case Property::MinHeight:
            apply_optional_length(style.min_height, value, length_context);
            return true;
        case Property::MaxWidth:
            apply_optional_length(style.max_width, value, length_context);
            return true;
        case Property::MaxHeight:
            apply_optional_length(style.max_height, value, length_context);
            return true;
        case Property::Top:
            apply_optional_length(style.top, value, length_context);
            return true;
        case Property::Right:
            apply_optional_length(style.right, value, length_context);
            return true;
        case Property::Bottom:
            apply_optional_length(style.bottom, value, length_context);
            return true;
        case Property::Left:
            apply_optional_length(style.left, value, length_context);
            return true;
        case Property::ZIndex:
            apply_z_index_value(style, value);
            return true;
        case Property::Opacity:
            apply_opacity_value(style, value);
            return true;
        case Property::FlexDirection:
            apply_flex_direction_value(style, value);
            return true;
        case Property::FlexWrap:
            apply_flex_wrap_value(style, value);
            return true;
        case Property::JustifyContent:
            apply_justify_content_value(style, value);
            return true;
        case Property::AlignItems:
            apply_align_items_value(style, value);
            return true;
        case Property::FlexGrow:
            apply_flex_factor_value(style.flex_grow, value, 0.0f);
            return true;
        case Property::FlexShrink:
            apply_flex_factor_value(style.flex_shrink, value, 1.0f);
            return true;
        case Property::FlexBasis:
            if (value.type == Value::Type::Identifier && value.ident == ValueNames::Auto) {
                style.flex_basis.reset();
                return true;
            }
            apply_optional_length(style.flex_basis, value, length_context);
            return true;
        case Property::Order:
            apply_order_value(style, value);
            return true;
        case Property::Flex:
            // Shorthand is expanded at parse time; nothing to apply directly.
            return true;
        case Property::GridTemplateColumns:
        case Property::GridTemplateRows:
        case Property::GridAutoRows:
        case Property::GridColumn:
        case Property::GridRow:
        case Property::Gap:
            apply_grid_property(property, style, value, length_context);
            return true;
        case Property::RowGap:
            style.row_gap = std::max(0.0f, StyleValueUtils::value_to_length(value, style.row_gap, length_context));
            return true;
        case Property::ColumnGap:
            style.column_gap =
                std::max(0.0f, StyleValueUtils::value_to_length(value, style.column_gap, length_context));
            return true;
        case Property::Border:
            return true;
        case Property::BoxShadow:
            if (value.type == Value::Type::Identifier && value.ident == ValueNames::None) {
                style.box_shadow.reset();
                return true;
            }
            if (value.type == Value::Type::Shadow) {
                style.box_shadow = resolve_shadow(value.shadow, length_context);
            }
            return true;
        case Property::TextShadow:
            // text-shadow is inherited, so mark the override either way (including
            // `none`) to stop a hidden parent shadow from leaking back in.
            overrides.text_shadow = true;
            if (value.type == Value::Type::Identifier && value.ident == ValueNames::None) {
                style.text_shadow.reset();
                return true;
            }
            if (value.type == Value::Type::Shadow) {
                style.text_shadow = resolve_shadow(value.shadow, length_context);
            }
            return true;
        case Property::Clip: {
            // `clip: auto` (or any identifier) clears the clip.
            if (value.type != Value::Type::Clip) {
                style.clip.reset();
                return true;
            }
            auto to_px = [&](const std::optional<Length>& edge) -> std::optional<float> {
                if (!edge) return std::nullopt;
                if (edge->unit == Unit::Em) return edge->value * style.font_size;
                if (edge->unit == Unit::Rem) return edge->value * context.root_font_size;
                return edge->value;  // px (and unitless treated as px at parse)
            };
            ComputedStyle::ClipRect rect;
            rect.top = to_px(value.clip.top);
            rect.right = to_px(value.clip.right);
            rect.bottom = to_px(value.clip.bottom);
            rect.left = to_px(value.clip.left);
            style.clip = rect;
            return true;
        }
        default:
            return false;
    }
}

}  // namespace Hummingbird::Css::Apply
