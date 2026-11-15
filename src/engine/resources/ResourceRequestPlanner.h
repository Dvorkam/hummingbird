#pragma once

#include <string>
#include <string_view>

#include "engine/resources/ResourceStore.h"

namespace Hummingbird::Engine::ResourceRequestPlanning {

// How the update processor turns fetched bytes into a ready resource.
enum class ResourceDecode : uint8_t {
    None,   // store the body as-is (text or opaque binary)
    Image,  // run the image decoder (bitmap or animation) before marking ready
};

struct ResourceRequestOptions {
    ResourceType type = ResourceType::Document;
    std::string_view type_label;
    std::string_view attr_label;
    bool allow_fallback_network = false;
    bool log_duplicates = false;
    bool log_asset_load = false;
    bool mark_ready_on_asset = false;
    bool use_binary = false;
    ResourceDecode decode = ResourceDecode::None;
};

// One descriptor per ResourceType; the loader's request path and the update
// processor's ready path both dispatch off this table, so adding a resource
// type is one enum value plus one table entry (T-RESOURCE-TYPE-TABLE-1) —
// not a hand-mirrored edit across every layer.
const ResourceRequestOptions& request_options_for(ResourceType type);

struct ResolvedRequestUrl {
    std::string key;
    std::string resolved;
};

ResolvedRequestUrl resolve_request_url(std::string_view base_url, std::string_view raw_url);

// --- Who may read Hummingbird's own files (T-SEC-LOCAL-ASSET-PROBE-1) -------
//
// A subresource can be answered from the bundled `assets/` tree instead of the
// network. That is a privilege, and it used to be granted to EVERY page: a
// remote page's `<img src="assets/config/cookies.tsv">` or `<img
// src="C:/Users/me/Pictures/x.png">` was looked up on the local disk first,
// and onload/onerror told the page whether the file existed. Two independent
// guards now stand in front of the lookup, and BOTH must pass:
//
//   1. the DOCUMENT is one Hummingbird itself serves (is_builtin_demo_site_url);
//   2. the REFERENCE names a public bundled asset (is_public_asset_reference).
//
// Either alone would still be a hole: (1) alone lets one injected tag on a
// demo page read the cookie jar; (2) alone lets any website test whether
// Hummingbird is installed and read its bundled files.

// True when |url| is a document of the built-in demo site, i.e. exactly the
// URLs the loader routes to the stub network rather than to the internet:
// `http(s)://example.dev` followed by the end, `/` or `?`. Deliberately the
// routing test and not a parsed-host comparison, so "internal" can never
// disagree with "served by the stub": `https://EXAMPLE.dev/` and
// `https://example.dev:8443/` go to the real network, so they are not
// internal either. The demo's third-party tracker origin (`ads.example.net`)
// is routed to the stub too but is NOT a demo-site document.
bool is_builtin_demo_site_url(std::string_view url);

// True when the document at |document_url| may have subresources answered from
// the bundled assets. Only the demo site's own pages may; `about:bookmarks`,
// the only other built-in page, references no subresources and does not get
// the privilege. Note this takes the DOCUMENT's url: if `<base href>` is ever
// honoured, the base must not be what is passed here.
bool may_read_local_assets(std::string_view document_url);

// True when |reference| (the raw attribute/url() text) names a file in a
// public bundled-asset subtree: `assets/{icons,logos,fonts,stub}/...` or
// `assets/stub.css`. Strict grammar, checked on the raw text before anything
// decodes it: only `[A-Za-z0-9._-]` segments separated by single `/`, no
// segment starting with `.` (so no `.` / `..` traversal), and therefore no
// drive letters, `:` schemes, backslashes, `%` escapes, queries or fragments.
// `assets/config/` (cookie jar, storage, identity) is never public.
bool is_public_asset_reference(std::string_view reference);

}  // namespace Hummingbird::Engine::ResourceRequestPlanning
