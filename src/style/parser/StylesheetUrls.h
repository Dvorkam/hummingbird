#pragma once

#include <string>
#include <string_view>

namespace Hummingbird::Css {

// The stylesheet with every relative `url()` made absolute. A URL in a stylesheet
// is relative to the stylesheet and not to the page (CSS Values 4, "relative URLs"),
// but the sheets of a page are parsed as one text, which no longer knows where each
// part came from. `sheet_url` is where it was fetched in the end, after redirects.
//
// `url(#name)` stays: it means the page the sheet is used in. A sheet that would
// grow by megabytes is returned as it was, with a warning.
std::string with_absolute_urls(std::string css, std::string_view sheet_url);

}  // namespace Hummingbird::Css
