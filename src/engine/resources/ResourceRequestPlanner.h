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
//   1. the DOCUMENT is one Hummingbird itself serves (may_read_local_assets);
//   2. the REFERENCE names a public bundled asset (Core::is_public_asset_reference).
//
// Either alone would still be a hole: (1) alone lets one injected tag on a
// demo page read the cookie jar; (2) alone lets any website test whether
// Hummingbird is installed and read its bundled files. Both predicates it
// builds on live in core/utils/Url.h, because the stub network (an adapter,
// which cannot see Engine) must apply the SAME public-subtree rule to the
// absolute https://example.dev/assets/... URLs it serves.

// True when the document at |document_url| may have subresources answered from
// the bundled assets. Only the demo site's own pages
// (Core::is_builtin_demo_site_url) may; `about:bookmarks`,
// the only other built-in page, references no subresources and does not get
// the privilege. Note this takes the DOCUMENT's url: if `<base href>` is ever
// honoured, the base must not be what is passed here.
bool may_read_local_assets(std::string_view document_url);

}  // namespace Hummingbird::Engine::ResourceRequestPlanning
