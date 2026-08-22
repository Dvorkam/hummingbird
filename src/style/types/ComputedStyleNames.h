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

}  // namespace Hummingbird::Css::Names
