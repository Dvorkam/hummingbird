#include "platform/decoders/SvgImageDecoder.h"

#include <lunasvg/lunasvg.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "core/utils/Log.h"
#include "platform/decoders/ImageDecodeUtils.h"

namespace Hummingbird::Platform {

namespace {
constexpr int kDefaultSvgWidth = 300;
constexpr int kDefaultSvgHeight = 150;
constexpr size_t kScanLimit = 1024;

bool starts_with_ci(std::string_view text, std::string_view prefix) {
    if (text.size() < prefix.size()) {
        return false;
    }
    for (size_t i = 0; i < prefix.size(); ++i) {
        const auto lhs = static_cast<unsigned char>(text[i]);
        const auto rhs = static_cast<unsigned char>(prefix[i]);
        if (std::tolower(lhs) != std::tolower(rhs)) {
            return false;
        }
    }
    return true;
}

void skip_whitespace(std::string_view& text) {
    while (!text.empty()) {
        unsigned char ch = static_cast<unsigned char>(text.front());
        if (!std::isspace(ch)) {
            break;
        }
        text.remove_prefix(1);
    }
}

bool looks_like_svg(std::string_view bytes) {
    if (bytes.empty()) {
        return false;
    }

    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB && static_cast<unsigned char>(bytes[2]) == 0xBF) {
        bytes.remove_prefix(3);
    }

    skip_whitespace(bytes);
    if (bytes.empty()) {
        return false;
    }

    if (bytes.front() != '<') {
        return false;
    }

    if (starts_with_ci(bytes, "<svg")) {
        return true;
    }

    // An SVG file does not have to open with its root element. Three prologues
    // are ordinary and all of them were being rejected here, which sent real
    // SVG icons on to SDL_image's much weaker parser — 830 "Couldn't parse SVG
    // image" warnings in one browsing sweep, i.e. missing icons across most of
    // the modern web.
    //
    // `<!DOCTYPE svg` is matched rather than any doctype ON PURPOSE: an HTML
    // page beginning `<!DOCTYPE html>` very often contains an inline `<svg>`
    // icon, and accepting that would make us decode a whole document as an
    // image. The doctype has to name svg itself.
    const bool xml_declaration = starts_with_ci(bytes, "<?xml");
    const bool comment = starts_with_ci(bytes, "<!--");
    bool svg_doctype = false;
    if (starts_with_ci(bytes, "<!DOCTYPE")) {
        std::string_view after = bytes.substr(std::string_view("<!DOCTYPE").size());
        skip_whitespace(after);
        svg_doctype = starts_with_ci(after, "svg");
    }
    if (!xml_declaration && !comment && !svg_doctype) {
        return false;
    }

    const size_t limit = std::min(bytes.size(), kScanLimit);
    for (size_t i = 0; i + 4 <= limit; ++i) {
        if (bytes[i] != '<') {
            continue;
        }
        if (std::tolower(static_cast<unsigned char>(bytes[i + 1])) == 's' &&
            std::tolower(static_cast<unsigned char>(bytes[i + 2])) == 'v' &&
            std::tolower(static_cast<unsigned char>(bytes[i + 3])) == 'g') {
            return true;
        }
    }

    return false;
}

int resolve_dimension(float primary, float fallback, int default_value) {
    float value = primary;
    if (!(value > 0.0f) || !std::isfinite(value)) {
        value = fallback;
    }
    if (!(value > 0.0f) || !std::isfinite(value)) {
        value = static_cast<float>(default_value);
    }
    int result = static_cast<int>(std::ceil(value));
    if (result <= 0) {
        result = default_value;
    }
    return result;
}

// --- External reference guard (T-SVG-IMAGE-LOCAL-FILE-1) -------------------
//
// lunasvg 3.5 maps exactly two attribute names to its Href property, `href`
// and `xlink:href`, and `<image>` resolves that value itself: `data:` is
// decoded, anything else goes to fopen (svgelement.cpp loadImageResource).
// `<use>`, gradients and `<pattern>` only follow `#id`. CSS cannot set href
// (it is not in lunasvg's CSS property table), so attributes are the only way
// in. Read from the vcpkg source; recheck on every lunasvg upgrade.

constexpr std::string_view kHrefName = "href";
// What a blocked `href` is renamed to: still a valid XML name, so the document
// parses exactly as before, but not one lunasvg knows, so it is ignored. Free
// of "href" so a second pass over scrubbed markup finds nothing to rename.
constexpr std::string_view kBlockedHrefName = "hb-blocked";
constexpr std::string_view kDataScheme = "data:";
constexpr char kFragmentMarker = '#';
constexpr size_t kLoggedValueLimit = 120;

// lunasvg's markup whitespace is space, tab, LF and CR. Form feed and vertical
// tab are added so this set is a SUPERSET: whatever lunasvg reads as
// `href = "..."`, this scan reads the same way.
bool is_markup_space(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f' || ch == '\v';
}

void skip_markup_space(std::string_view markup, size_t& pos) {
    while (pos < markup.size() && is_markup_space(markup[pos])) {
        ++pos;
    }
}

// Case-insensitive although lunasvg's lookup is case-sensitive: blocking an
// `HREF` that lunasvg would have ignored costs nothing, and the guard must not
// depend on a parser detail that an upgrade could change.
bool is_href_at(std::string_view markup, size_t pos) {
    return starts_with_ci(markup.substr(pos), kHrefName);
}

// The value lunasvg would read for an attribute name ending at `name_end`:
// spaces, `=`, spaces, a quote, then everything up to the next SAME quote
// (lunasvg does a plain find; there is no escaping). nullopt when no `=`
// follows: then this `href` is not an attribute lunasvg can read (it is part of
// a longer name such as `hrefx`, or text). An unterminated value runs to the
// end; lunasvg rejects that document anyway, and the allow-list decides.
std::optional<std::string_view> attribute_value_after(std::string_view markup, size_t name_end) {
    size_t pos = name_end;
    skip_markup_space(markup, pos);
    if (pos >= markup.size() || markup[pos] != '=') {
        return std::nullopt;
    }
    ++pos;
    skip_markup_space(markup, pos);
    if (pos >= markup.size() || (markup[pos] != '"' && markup[pos] != '\'')) {
        return std::nullopt;
    }
    const char quote = markup[pos++];
    const size_t end = markup.find(quote, pos);
    return markup.substr(pos, end == std::string_view::npos ? std::string_view::npos : end - pos);
}

// A same-document reference that cannot name a file anywhere but lunasvg's
// working directory: no separator (no traversal, no UNC), no colon (no drive,
// no scheme, no alternate data stream), no entity (which lunasvg would decode
// into any of those), no control byte. `<image href="#x">` still reaches fopen
// as the relative name "#x"; that is the residual this rule accepts.
bool is_plain_fragment(std::string_view value) {
    if (value.empty() || value.front() != kFragmentMarker) {
        return false;
    }
    return std::none_of(value.begin(), value.end(), [](char ch) {
        return ch == '/' || ch == '\\' || ch == ':' || ch == '&' || static_cast<unsigned char>(ch) < 0x20;
    });
}

// The allow-list, applied to the RAW attribute bytes. lunasvg decodes
// entities before it opens a path (`&#67;:/x` is `C:/x`), so deciding on
// decoded text would need a decoder identical to lunasvg's. Deciding on raw
// bytes needs none: a literal `data:` prefix decodes to itself, and a fragment
// is accepted only when it contains no `&` at all.
bool is_allowed_href_value(std::string_view raw_value) {
    return raw_value.substr(0, kDataScheme.size()) == kDataScheme || is_plain_fragment(raw_value);
}

void report_blocked_references(const SvgReferenceScrub& scrub) {
    if (scrub.blocked == 0) {
        return;
    }
    const std::string_view first = std::string_view(scrub.first_blocked).substr(0, kLoggedValueLimit);
    // Once per process at WARN (a page full of icons would otherwise repeat it
    // on every relayout), then DEBUG. Atomic because decoders are not tied to
    // one thread.
    static std::atomic<bool> warned{false};
    if (!warned.exchange(true)) {
        HB_LOG_WARN("[image] svg: blocked " << scrub.blocked << " href(s) that are neither data: nor #fragment, first '"
                                            << first
                                            << "'. lunasvg would open them as local files; fetching them through the "
                                               "resource loader is T-SVG-IMAGE-HREF-1");
        return;
    }
    HB_LOG_DEBUG("[image] svg: blocked " << scrub.blocked << " href(s), first '" << first << "'");
}
}  // namespace

bool SvgImageDecoder::sniff(std::string_view bytes) {
    return looks_like_svg(bytes);
}

// Deliberately context-free: every `href` followed by an assignment is judged,
// wherever it sits, rather than only those a tokenizer places inside a tag. A
// scanner that mirrors lunasvg's tokenizer can disagree with it (comments,
// CDATA, quotes inside values), and every disagreement is a bypass. This one
// only has to agree on what an href assignment looks like, so every href
// lunasvg could read is examined; renaming look-alike text inside a comment or
// another attribute's value is harmless. Each candidate is judged on the
// ORIGINAL bytes and only the four name bytes are replaced, so one false match
// cannot shift or hide a real one.
SvgReferenceScrub SvgImageDecoder::scrub_external_references(std::string_view markup) {
    SvgReferenceScrub scrub;
    scrub.markup.reserve(markup.size());
    size_t copied = 0;
    for (size_t pos = 0; pos + kHrefName.size() <= markup.size(); ++pos) {
        if (!is_href_at(markup, pos)) {
            continue;
        }
        const auto value = attribute_value_after(markup, pos + kHrefName.size());
        if (!value || is_allowed_href_value(*value)) {
            continue;
        }
        scrub.markup.append(markup.substr(copied, pos - copied));
        scrub.markup.append(kBlockedHrefName);
        copied = pos + kHrefName.size();
        if (scrub.blocked++ == 0) {
            scrub.first_blocked.assign(*value);
        }
    }
    scrub.markup.append(markup.substr(copied));
    return scrub;
}

std::optional<ImageBitmap> SvgImageDecoder::decode(std::string_view bytes) {
    if (!looks_like_svg(bytes)) {
        return std::nullopt;
    }

    // The sniffer looks PAST a UTF-8 BOM, so the bytes handed to lunasvg have
    // to skip it too — otherwise we recognise a file as SVG and then give the
    // renderer something it cannot parse. This was masked until the raster
    // fallback was removed: SDL_image tolerates the BOM, so a BOM-prefixed SVG
    // used to be rendered by the wrong decoder and looked like it worked.
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB && static_cast<unsigned char>(bytes[2]) == 0xBF) {
        bytes.remove_prefix(3);
    }

    // The only call into lunasvg's parser in the engine, and it parses the
    // scrubbed markup, never the input: lunasvg opens files DURING parsing, so
    // no later check on its document could undo the read.
    const SvgReferenceScrub scrub = scrub_external_references(bytes);
    report_blocked_references(scrub);
    auto document = lunasvg::Document::loadFromData(scrub.markup.data(), scrub.markup.size());
    if (!document) {
        // Say which stage gave up. Previously all three failure paths here
        // returned nullopt silently and the only visible message came from
        // SDL_image afterwards, which named the wrong component — a sweep could
        // not tell "not SVG" from "SVG this renderer cannot handle".
        HB_LOG_DEBUG("[image] lunasvg could not load svg (" << bytes.size() << " bytes): " << bytes.substr(0, 120));
        return std::nullopt;
    }

    const auto box = document->boundingBox();
    const int width = resolve_dimension(document->width(), box.w, kDefaultSvgWidth);
    const int height = resolve_dimension(document->height(), box.h, kDefaultSvgHeight);

    auto bitmap = document->renderToBitmap(width, height, 0x00000000);
    if (bitmap.isNull()) {
        return std::nullopt;
    }

    bitmap.convertToRGBA();

    auto stride = checked_stride(width, 4);
    if (!stride) {
        return std::nullopt;
    }
    auto out = allocate_bitmap(width, height, *stride, PixelFormat::BGRA32);
    if (!out) {
        return std::nullopt;
    }

    const uint8_t* src = bitmap.data();
    const int src_stride = bitmap.stride();
    for (int y = 0; y < height; ++y) {
        const uint8_t* src_row = src + y * src_stride;
        uint8_t* dst_row = out->pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(out->stride);
        for (int x = 0; x < width; ++x) {
            const size_t idx = static_cast<size_t>(x) * 4;
            dst_row[idx + 0] = src_row[idx + 2];
            dst_row[idx + 1] = src_row[idx + 1];
            dst_row[idx + 2] = src_row[idx + 0];
            dst_row[idx + 3] = src_row[idx + 3];
        }
    }

    return out;
}

}  // namespace Hummingbird::Platform
