#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "style/compute/Stylesheet.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Css {

std::string value_to_text(const Value& value);
std::string join_value_list(const std::vector<Value>& list);

// A `content` value, classified, with the text it generates.
//
// `text` is the value as `Parser::consume_content_declaration` keeps it:
// source text with every string re-quoted (`"\00BB"` arrives as `"»"`).
// `inherit`, `initial` and `unset` read as `normal`: the initial value, and
// what an element's own `content` nearly always is, since `content` on an
// element does nothing here.
//
// A value made of strings only is `String` with the strings concatenated, or
// `EmptyString` when together they hold nothing. An alternative text after a
// slash (`"\2022" / "bullet"`, css-content-3 §1.2) is for speech and is
// dropped. Anything else that would show something (`attr()`, `counter()`,
// `url()`, `open-quote`, or strings mixed with those) is `Unsupported` WHOLE:
// painting only the string half of `"(" attr(href) ")"` would look handled.
struct ContentValue {
    ComputedStyle::Content kind = ComputedStyle::Content::Normal;
    std::string text;  // non-empty exactly when `kind == String`
};
ContentValue parse_content_value(std::string_view text);

}  // namespace Hummingbird::Css
