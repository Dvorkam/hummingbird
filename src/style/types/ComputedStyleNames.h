#pragma once

#include "style/types/ComputedStyle.h"

// Human-readable names for the computed-style enums, for logs and the inspector.
//
// One place on purpose. `overflow_name` was written twice within an hour on
// 2026-08-07 — once for the scroll-routing log, once for the inspector — because
// each was needed by a different file and neither author (both me) looked. A
// formatter is exactly the kind of helper that gets re-typed rather than found,
// so it lives somewhere both can see.
namespace Hummingbird::Css::Names {

inline const char* overflow(ComputedStyle::Overflow value) {
    switch (value) {
        case ComputedStyle::Overflow::Visible:
            return "visible";
        case ComputedStyle::Overflow::Hidden:
            return "hidden";
        case ComputedStyle::Overflow::Scroll:
            return "scroll";
        case ComputedStyle::Overflow::Auto:
            return "auto";
    }
    return "?";
}

inline const char* display(ComputedStyle::Display value) {
    switch (value) {
        case ComputedStyle::Display::Block:
            return "block";
        case ComputedStyle::Display::Inline:
            return "inline";
        case ComputedStyle::Display::InlineBlock:
            return "inline-block";
        case ComputedStyle::Display::ListItem:
            return "list-item";
        case ComputedStyle::Display::Flex:
            return "flex";
        case ComputedStyle::Display::InlineFlex:
            return "inline-flex";
        case ComputedStyle::Display::Grid:
            return "grid";
        case ComputedStyle::Display::Table:
            return "table";
        case ComputedStyle::Display::InlineTable:
            return "inline-table";
        case ComputedStyle::Display::TableRowGroup:
            return "table-row-group";
        case ComputedStyle::Display::TableHeaderGroup:
            return "table-header-group";
        case ComputedStyle::Display::TableFooterGroup:
            return "table-footer-group";
        case ComputedStyle::Display::TableRow:
            return "table-row";
        case ComputedStyle::Display::TableCell:
            return "table-cell";
        case ComputedStyle::Display::TableColumnGroup:
            return "table-column-group";
        case ComputedStyle::Display::TableColumn:
            return "table-column";
        case ComputedStyle::Display::TableCaption:
            return "table-caption";
        case ComputedStyle::Display::None:
            return "none";
    }
    return "?";
}

inline const char* position(ComputedStyle::Position value) {
    switch (value) {
        case ComputedStyle::Position::Static:
            return "static";
        case ComputedStyle::Position::Relative:
            return "relative";
        case ComputedStyle::Position::Absolute:
            return "absolute";
        case ComputedStyle::Position::Fixed:
            return "fixed";
        case ComputedStyle::Position::Sticky:
            return "sticky";
    }
    return "?";
}

// The flex properties a DIAGNOSTIC needs, which are the ones that decide where
// a box ends up rather than the ones that decide what it looks like.
//
// `display: flex` on its own does not say whether children sit side by side or
// stacked, and that is the whole of "this should be a box on the right and it is
// a row" — the question a seznam.cz services panel raised and neither the
// inspector line nor the layout capture could answer, because both printed
// `display` and stopped (T-DIAG-FLEX-PROPERTIES-1).
inline const char* flex_direction(ComputedStyle::FlexDirection value) {
    switch (value) {
        case ComputedStyle::FlexDirection::Row:
            return "row";
        case ComputedStyle::FlexDirection::RowReverse:
            return "row-reverse";
        case ComputedStyle::FlexDirection::Column:
            return "column";
        case ComputedStyle::FlexDirection::ColumnReverse:
            return "column-reverse";
    }
    return "?";
}

inline const char* flex_wrap(ComputedStyle::FlexWrap value) {
    switch (value) {
        case ComputedStyle::FlexWrap::NoWrap:
            return "nowrap";
        case ComputedStyle::FlexWrap::Wrap:
            return "wrap";
        case ComputedStyle::FlexWrap::WrapReverse:
            return "wrap-reverse";
    }
    return "?";
}

inline const char* justify_content(ComputedStyle::JustifyContent value) {
    switch (value) {
        case ComputedStyle::JustifyContent::FlexStart:
            return "flex-start";
        case ComputedStyle::JustifyContent::FlexEnd:
            return "flex-end";
        case ComputedStyle::JustifyContent::Center:
            return "center";
        case ComputedStyle::JustifyContent::SpaceBetween:
            return "space-between";
        case ComputedStyle::JustifyContent::SpaceAround:
            return "space-around";
        case ComputedStyle::JustifyContent::SpaceEvenly:
            return "space-evenly";
    }
    return "?";
}

inline const char* align_items(ComputedStyle::AlignItems value) {
    switch (value) {
        case ComputedStyle::AlignItems::Stretch:
            return "stretch";
        case ComputedStyle::AlignItems::FlexStart:
            return "flex-start";
        case ComputedStyle::AlignItems::FlexEnd:
            return "flex-end";
        case ComputedStyle::AlignItems::Center:
            return "center";
        case ComputedStyle::AlignItems::Baseline:
            return "baseline";
    }
    return "?";
}

}  // namespace Hummingbird::Css::Names
