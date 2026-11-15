#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "core/platform_api/IImageDecoder.h"

namespace Hummingbird::Platform {

// The markup lunasvg is allowed to see, and what was taken out of it.
struct SvgReferenceScrub {
    std::string markup;
    size_t blocked = 0;         // href attributes renamed out of lunasvg's reach
    std::string first_blocked;  // the first blocked value, for the log line
};

class SvgImageDecoder final : public IImageDecoder {
public:
    std::optional<ImageBitmap> decode(std::string_view bytes) override;

    // Whether these bytes are SVG at all, independent of whether we can render
    // them. The composite decoder needs the two questions kept apart: bytes
    // that ARE svg and failed to render must not then be handed to the raster
    // decoder, which cannot possibly help and whose failure message ("Couldn't
    // parse SVG image") is actively misleading about which component gave up.
    static bool sniff(std::string_view bytes);

    // THE guard between page content and the local file system
    // (T-SVG-IMAGE-LOCAL-FILE-1). lunasvg resolves `<image href>` itself: a
    // `data:` href is decoded, and ANY other href is passed to fopen as a local
    // path, so an SVG on a web page (inline or through `<img>`) could paint
    // `C:/...`, `../...` or `\\host\share\...`. This renames every `href` /
    // `xlink:href` attribute whose value is not on the allow-list, so lunasvg
    // never sees it. Allowed: a value starting with `data:`, and a same-document
    // `#fragment` (what `<use>`, gradients and patterns reference) containing no
    // path separator, colon or entity. Everything else, whatever the element,
    // is blocked; see the definition for why the scan is deliberately
    // context-free. decode() runs every byte through this before lunasvg; it is
    // public only so the tests can pin the rule itself.
    static SvgReferenceScrub scrub_external_references(std::string_view markup);
};

}  // namespace Hummingbird::Platform
