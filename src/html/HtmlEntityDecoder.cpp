#include "html/HtmlEntityDecoder.h"

#include <algorithm>
#include <cctype>
#include <cstdint>

#include "core/utils/Utf8Utils.h"
#include "html/HtmlEntityData.h"

namespace Hummingbird::Html::Utils {

using Core::Utils::append_utf8;

namespace {

// A numeric reference in 0x80-0x9F names a C1 control nobody means. Pages that
// write `&#146;` mean Windows-1252's right single quote, and the spec's numeric
// character reference end state says so with this table; the five holes
// (0x81, 0x8D, 0x8F, 0x90, 0x9D) stay as they are. Without it every apostrophe
// and dash in old CMS content rendered as an invisible control character.
uint32_t remap_c1_codepoint(uint32_t codepoint) {
    static constexpr uint32_t kWindows1252[32] = {0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
                                                  0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
                                                  0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
                                                  0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178};
    if (codepoint >= 0x80 && codepoint <= 0x9F) {
        return kWindows1252[codepoint - 0x80];
    }
    return codepoint;
}

// Decodes `#123` / `#x1F3` numeric entity bodies; returns false if malformed.
//
// A trailing semicolon is required here, unlike the named path below. HTML
// tolerates its absence, but a semicolon-less numeric reference is vanishingly
// rare in real markup while `&#` appears in URLs, so the strict reading is the
// safer default and matches what this decoder has always done.
bool decode_numeric_entity(std::string_view body, std::string& out) {
    if (body.size() < 2 || body[0] != '#') {
        return false;
    }
    size_t i = 1;
    const bool hex = body[1] == 'x' || body[1] == 'X';
    if (hex) {
        i = 2;
    }
    if (i >= body.size()) {
        return false;
    }
    uint32_t codepoint = 0;
    for (; i < body.size(); ++i) {
        const char c = body[i];
        uint32_t digit = 0;
        if (c >= '0' && c <= '9') {
            digit = static_cast<uint32_t>(c - '0');
        } else if (hex && c >= 'a' && c <= 'f') {
            digit = 10u + static_cast<uint32_t>(c - 'a');
        } else if (hex && c >= 'A' && c <= 'F') {
            digit = 10u + static_cast<uint32_t>(c - 'A');
        } else {
            return false;
        }
        codepoint = codepoint * (hex ? 16u : 10u) + digit;
        if (codepoint > 0x10FFFF) {
            codepoint = 0x110000;  // overflow clamp; emits U+FFFD below
        }
    }
    append_utf8(out, remap_c1_codepoint(codepoint));
    return true;
}

// The table is sorted in byte order, and entity names are case-SENSITIVE, so a
// plain binary search is both correct and the whole lookup.
const EntityData::NamedEntity* find_entity(std::string_view name) {
    const auto* begin = EntityData::kNamedEntities;
    const auto* end = begin + EntityData::kNamedEntityCount;
    const auto* found = std::lower_bound(
        begin, end, name,
        [](const EntityData::NamedEntity& entry, std::string_view target) { return entry.name < target; });
    if (found != end && found->name == name) {
        return found;
    }
    return nullptr;
}

bool is_ascii_alphanumeric(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) != 0;
}

// Finds the longest table entry that is a prefix of `text`, which is what the
// named character reference state requires: `&notin;` is U+2209, NOT `¬` followed
// by `in;`, even though `&not` is a name in its own right. Reading up to the
// next semicolon cannot express that, and cannot see `&amp` at all.
//
// The candidate window is bounded first by the run of characters that could
// legally be in a name — every name is `[A-Za-z][A-Za-z0-9]*` plus an optional
// `;` — so the common case of a bare `&` in a URL costs one character test
// rather than 32 binary searches.
const EntityData::NamedEntity* longest_match(std::string_view text) {
    size_t run = 0;
    while (run < text.size() && run < EntityData::kMaxEntityNameLength && is_ascii_alphanumeric(text[run])) {
        ++run;
    }
    if (run == 0) {
        return nullptr;
    }
    size_t longest = run;
    if (run < EntityData::kMaxEntityNameLength && run < text.size() && text[run] == ';') {
        longest = run + 1;
    }
    for (size_t length = longest; length >= 1; --length) {
        if (const auto* entry = find_entity(text.substr(0, length))) {
            return entry;
        }
    }
    return nullptr;
}

}  // namespace

std::string decode_named_entities(std::string_view text, EntityContext context) {
    if (text.find('&') == std::string_view::npos) {
        return std::string(text);
    }
    std::string decoded;
    decoded.reserve(text.size());
    size_t i = 0;
    while (i < text.size()) {
        if (text[i] != '&') {
            decoded.push_back(text[i]);
            ++i;
            continue;
        }

        // Numeric references still read to a semicolon; only the named table
        // needs longest-match, and `&#` cannot begin a name.
        if (i + 1 < text.size() && text[i + 1] == '#') {
            const size_t semi = text.find(';', i + 1);
            if (semi != std::string_view::npos && semi - i - 1 <= EntityData::kMaxEntityNameLength &&
                decode_numeric_entity(text.substr(i + 1, semi - i - 1), decoded)) {
                i = semi + 1;
                continue;
            }
            decoded.push_back(text[i]);
            ++i;
            continue;
        }

        const auto* entry = longest_match(text.substr(i + 1));
        if (entry == nullptr) {
            // Not a reference. Emit the '&' and carry on from the next
            // character rather than skipping to a semicolon — an unmatched
            // `&foo;` must survive verbatim, and there may be a real reference
            // later in the same run.
            decoded.push_back(text[i]);
            ++i;
            continue;
        }

        const size_t consumed = entry->name.size();
        if (entry->name.back() != ';' && context == EntityContext::AttributeValue) {
            // The ambiguous ampersand rule. In an attribute, a semicolon-less
            // match followed by `=` or an alphanumeric is NOT a reference —
            // this is what keeps `?page=1&copy=2` a query parameter instead of
            // silently rewriting the link to `?page=1©=2`.
            const size_t next = i + 1 + consumed;
            if (next < text.size() && (text[next] == '=' || is_ascii_alphanumeric(text[next]))) {
                decoded.push_back(text[i]);
                ++i;
                continue;
            }
        }
        decoded.append(entry->utf8);
        i += 1 + consumed;
    }
    return decoded;
}

}  // namespace Hummingbird::Html::Utils
