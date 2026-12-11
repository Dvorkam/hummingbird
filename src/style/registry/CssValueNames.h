#pragma once

#include <string_view>

namespace Hummingbird::Css::ValueNames {

static constexpr std::string_view None = "none";
static constexpr std::string_view Inline = "inline";
static constexpr std::string_view InlineBlock = "inline-block";
static constexpr std::string_view ListItem = "list-item";
static constexpr std::string_view Block = "block";
static constexpr std::string_view Solid = "solid";
static constexpr std::string_view Outset = "outset";
static constexpr std::string_view Inset = "inset";
static constexpr std::string_view Ridge = "ridge";
static constexpr std::string_view Groove = "groove";
// The four border-style keywords the shorthand used to drop on the floor.
// `hidden` is already defined above for overflow/visibility and is reused
// here. It is NOT a synonym for `none`: both paint nothing and both compute
// border-width to zero, but in a table `hidden` has the HIGHEST conflict
// priority and suppresses every other border at that edge, where `none` is
// simply the weakest (CSS 2.1 17.6.2.1).
static constexpr std::string_view Dashed = "dashed";
static constexpr std::string_view Dotted = "dotted";
static constexpr std::string_view Double = "double";
// The three border-width keywords. CSS 2.1 leaves the exact lengths to the UA;
// these are the values every major browser uses.
static constexpr std::string_view Thin = "thin";
static constexpr std::string_view Medium = "medium";
static constexpr std::string_view Thick = "thick";
static constexpr std::string_view Auto = "auto";
static constexpr std::string_view Left = "left";
static constexpr std::string_view Center = "center";
static constexpr std::string_view Right = "right";
static constexpr std::string_view Top = "top";
static constexpr std::string_view Bottom = "bottom";
static constexpr std::string_view Both = "both";
static constexpr std::string_view Middle = "middle";
static constexpr std::string_view Baseline = "baseline";
static constexpr std::string_view Normal = "normal";
static constexpr std::string_view Bold = "bold";
static constexpr std::string_view Italic = "italic";
static constexpr std::string_view Default = "default";
static constexpr std::string_view Pointer = "pointer";
static constexpr std::string_view Text = "text";
static constexpr std::string_view NoWrap = "nowrap";
static constexpr std::string_view Pre = "pre";
static constexpr std::string_view Uppercase = "uppercase";
static constexpr std::string_view Lowercase = "lowercase";
static constexpr std::string_view Capitalize = "capitalize";
static constexpr std::string_view Ellipsis = "ellipsis";
static constexpr std::string_view Clip = "clip";
static constexpr std::string_view BreakWord = "break-word";
static constexpr std::string_view Anywhere = "anywhere";
static constexpr std::string_view Underline = "underline";
static constexpr std::string_view Disc = "disc";
static constexpr std::string_view Decimal = "decimal";
static constexpr std::string_view Inside = "inside";
static constexpr std::string_view Outside = "outside";
static constexpr std::string_view Static = "static";
static constexpr std::string_view Relative = "relative";
static constexpr std::string_view Absolute = "absolute";
static constexpr std::string_view Fixed = "fixed";
static constexpr std::string_view Sticky = "sticky";
static constexpr std::string_view Visible = "visible";
static constexpr std::string_view Hidden = "hidden";
static constexpr std::string_view Collapse = "collapse";
static constexpr std::string_view Scroll = "scroll";
static constexpr std::string_view Repeat = "repeat";
static constexpr std::string_view NoRepeat = "no-repeat";
static constexpr std::string_view RepeatX = "repeat-x";
static constexpr std::string_view RepeatY = "repeat-y";
static constexpr std::string_view Cover = "cover";
static constexpr std::string_view Contain = "contain";
static constexpr std::string_view ContentBox = "content-box";
static constexpr std::string_view BorderBox = "border-box";
static constexpr std::string_view Flex = "flex";
static constexpr std::string_view InlineFlex = "inline-flex";
// The display keywords of the Compatibility Standard (§3.4.5).
static constexpr std::string_view WebkitFlex = "-webkit-flex";
static constexpr std::string_view WebkitInlineFlex = "-webkit-inline-flex";
static constexpr std::string_view WebkitBox = "-webkit-box";
static constexpr std::string_view WebkitInlineBox = "-webkit-inline-box";
static constexpr std::string_view Grid = "grid";
static constexpr std::string_view Table = "table";
static constexpr std::string_view InlineTable = "inline-table";
static constexpr std::string_view TableRowGroup = "table-row-group";
static constexpr std::string_view TableHeaderGroup = "table-header-group";
static constexpr std::string_view TableFooterGroup = "table-footer-group";
static constexpr std::string_view TableRow = "table-row";
static constexpr std::string_view TableCell = "table-cell";
static constexpr std::string_view TableColumnGroup = "table-column-group";
static constexpr std::string_view TableColumn = "table-column";
static constexpr std::string_view TableCaption = "table-caption";
static constexpr std::string_view Span = "span";
static constexpr std::string_view Row = "row";
static constexpr std::string_view RowReverse = "row-reverse";
static constexpr std::string_view Column = "column";
static constexpr std::string_view ColumnReverse = "column-reverse";
static constexpr std::string_view Wrap = "wrap";
static constexpr std::string_view WrapReverse = "wrap-reverse";
static constexpr std::string_view FlexStart = "flex-start";
static constexpr std::string_view FlexEnd = "flex-end";
static constexpr std::string_view Start = "start";
static constexpr std::string_view End = "end";
static constexpr std::string_view SpaceBetween = "space-between";
static constexpr std::string_view SpaceAround = "space-around";
static constexpr std::string_view SpaceEvenly = "space-evenly";
static constexpr std::string_view Stretch = "stretch";

// Colour NAMES do not live here. They lived here, and having the spelling in one
// place did nothing to stop three separate tables mapping those spellings to
// three different sets of colours — one of which did not include `green` and
// none of which included `transparent` (T-CSS-TRANSPARENT-KEYWORD-1). The name
// was never the part worth sharing; the mapping was. It is
// `Core::Utils::parse_named_color`.

static constexpr std::string_view Fill = "fill";
static constexpr std::string_view ScaleDown = "scale-down";

static constexpr std::string_view Px = "px";
static constexpr std::string_view Em = "em";
static constexpr std::string_view Rem = "rem";
static constexpr std::string_view Vw = "vw";
static constexpr std::string_view Vh = "vh";
static constexpr std::string_view Vmin = "vmin";
static constexpr std::string_view Vmax = "vmax";

}  // namespace Hummingbird::Css::ValueNames

// The border-style keywords, in ONE place. Two sites need this list — the
// `border` shorthand expander, which must recognise a keyword in order to
// consume it, and the applier, which must map it to the enum. When the two
// disagreed, `border: 2px dashed red` reserved 2px of layout and painted
// nothing: the shorthand did not recognise `dashed`, so it dropped the word and
// `border-style` kept its initial `none`, which is what painting is gated on
// (T-CSS-BORDER-STYLE-VALUES-1).
//
// X(EnumName, ValueNamesConstant). Add a keyword here and both sites get it.
#define HB_CSS_BORDER_STYLES(X)                     \
    X(None, Hummingbird::Css::ValueNames::None)     \
    X(Hidden, Hummingbird::Css::ValueNames::Hidden) \
    X(Solid, Hummingbird::Css::ValueNames::Solid)   \
    X(Dashed, Hummingbird::Css::ValueNames::Dashed) \
    X(Dotted, Hummingbird::Css::ValueNames::Dotted) \
    X(Double, Hummingbird::Css::ValueNames::Double) \
    X(Outset, Hummingbird::Css::ValueNames::Outset) \
    X(Inset, Hummingbird::Css::ValueNames::Inset)   \
    X(Ridge, Hummingbird::Css::ValueNames::Ridge)   \
    X(Groove, Hummingbird::Css::ValueNames::Groove)

namespace Hummingbird::Css::ValueNames {
inline bool is_border_style(std::string_view ident) {
#define HB_CSS_BORDER_STYLE_MATCH(enum_name, value_name) \
    if (ident == (value_name)) return true;
    HB_CSS_BORDER_STYLES(HB_CSS_BORDER_STYLE_MATCH)
#undef HB_CSS_BORDER_STYLE_MATCH
    return false;
}
}  // namespace Hummingbird::Css::ValueNames
