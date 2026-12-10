#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "style/compute/Stylesheet.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Css {

std::string value_to_text(const Value& value);
std::string join_value_list(const std::vector<Value>& list);

// Page text as a diagnostic quotes it: at most `max_bytes` of it, cut between
// characters, with `...` when something was left out. A value dropped for
// being too deep or too long is exactly the one that is 100 KB of source.
std::string excerpt_for_log(std::string_view text, std::size_t max_bytes = 200);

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
