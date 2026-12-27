#pragma once

#include <string_view>

// Values from DuckDuckGo's bot-check page as our browser received it on
// 2026-12-11 (tests/fixtures/ddg/ddg_challenge.html, written by
// HB_DEBUG_DUMP_DOCUMENTS; session values replaced by placeholders of the
// same length and alphabet, see DocumentFormDataSet.test.cpp). One copy for
// every test that drives that capture (T-DDG-CHALLENGE-PAGE-1).
namespace Hummingbird::Test::DdgChallenge {

// Where the challenge is served: the answer to the search form's POST.
inline constexpr std::string_view kPageUrl = "https://html.duckduckgo.com/html/";

// The search that produced the capture, as a person types it. DuckDuckGo
// embeds it raw in the challenge form's action (`q=kachna zluta a+b&amp;c`,
// with z-caron U+017E and a-acute U+00E1). UTF-8, spelled with escapes so the
// source stays ASCII.
inline constexpr std::string_view kQuery = "kachna \xC5\xBElut\xC3\xA1 a+b&c";

// Three of the nine tiles: the checkbox ids, which are also their names.
inline constexpr std::string_view kTile0 = "image-check_80dbb8e3c60214dd0db866219aa08550";
inline constexpr std::string_view kTile4 = "image-check_ff52c2d2cf8c0e166879e2805506e2c9";
inline constexpr std::string_view kTile8 = "image-check_26d6dc152174a62dd26ffb51ca66a3dc";

// The submit button's value (`challenge-submit`), the `gk` of the action.
inline constexpr std::string_view kChallengeId = "0123456789abcdef0123456789abcdef";

// `#challenge-form`'s action exactly as a request must carry it: the
// scheme-relative action resolved against kPageUrl, `&amp;` decoded by the
// parser, and the query percent-encoded with the URL Standard's special-query
// set: the spaces and the two non-ASCII letters of the embedded search become
// %20 and UTF-8 escapes, while `+`, `&` and the `%2F`/`%0A` escapes the page
// already wrote stay as they are.
inline constexpr std::string_view kSubmitUrl =
    "https://duckduckgo.com/anomaly.js?sv=html&cc=sre&st=1796991071&gk=0123456789abcdef0123456789abcdef"
    "&p=80dbb8e3c60214dd0db866219aa08550-b264fb3be3d9c41eb2f49e653a8b27e7-cd8ac6dd01bdd22b87d4e618760ca9a4"
    "-2c621ac4c59ac39d8f377f65cbafd221-ff52c2d2cf8c0e166879e2805506e2c9-e976163e46bde46a152eafea79e7fb2d"
    "-c50431538d8e386decb93c02558b3a15-c94c5a99095c2864785429ecefd23668-26d6dc152174a62dd26ffb51ca66a3dc"
    "&q=kachna%20%C5%BElut%C3%A1%20a+b&c"
    "&o=AAAAAAAAAAAAAAAA%2FAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA%2BAA%0AAAAAAAAAAA%3D%3D%0A"
    "&r=euw";

}  // namespace Hummingbird::Test::DdgChallenge
