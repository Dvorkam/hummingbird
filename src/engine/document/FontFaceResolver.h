#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "style/compute/FontFaceRegistry.h"
#include "style/compute/Stylesheet.h"

namespace Hummingbird::Engine {

// Turns parsed @font-face rules into a registry of *loadable* font families and
// reports font urls that still need fetching. Every src is a subresource of the
// document at |document_url|: it resolves against it, is fetched through the
// loader, and is registered once its bytes are in the resource store and
// written to the on-disk font cache. Only a demo-site document may name a
// public bundled font (`assets/fonts/...`), which resolves immediately
// (T-SEC-FONT-FACE-LOCAL-FILE-1). A face
// whose only sources are undecodable (WOFF/WOFF2 until T-FONT-WOFF2-1) is left
// unregistered, so text falls back to the built-in family mapping.
class IFontFaceResolver {
public:
    virtual ~IFontFaceResolver() = default;

    virtual Css::FontFaceRegistry resolve_font_faces(std::string_view document_url,
                                                     const std::vector<Css::FontFaceRule>& faces,
                                                     std::vector<std::string>& out_pending_remote) const = 0;
};

}  // namespace Hummingbird::Engine
