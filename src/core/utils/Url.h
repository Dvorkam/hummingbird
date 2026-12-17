#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace Hummingbird::Core {

struct UrlParts {
    std::string scheme;
    std::string host;
    std::optional<uint16_t> port;
    std::string path;
};

// Credentials in the authority (`https://user:pass@host/`) are skipped: the host
// is what follows the last '@', and `UrlParts` does not carry them.
std::optional<UrlParts> parse_absolute_url(std::string_view url);

// |url| with any userinfo (`user:pass@`) removed from its authority, otherwise
// unchanged. Hummingbird ignores credentials embedded in URLs: a page at such a
// URL loads, and the credentials are never sent (libcurl would turn them into
// Basic auth) nor shown.
std::string strip_url_credentials(std::string_view url);

// True when |url|'s authority carries userinfo.
bool url_has_credentials(std::string_view url);

// Address-bar input to a navigable URL. Credentials are dropped, as browsers
// display a URL without them. Serialised like resolve_url's result.
std::string normalize_input_url(std::string_view input);

// Resolve |href| relative to |base_url| (an absolute |href| keeps its own
// scheme and host) and serialise the result as the URL Standard's parser
// does: tabs and newlines removed, and the userinfo, path and query
// percent-encoded with their own sets, so a space is `%20` and a non-ASCII
// letter its UTF-8 bytes (`ž` is `%C5%BE`); an existing `%XX` is kept, and an
// invalid one is left as written. The fragment is left as written
// (T-URL-FRAGMENT-ENCODE-1). This is THE parse every page URL takes on its
// way to the transport: href, src, form action, Location, fetch(), XHR,
// location. A URL it returns is one libcurl accepts, once the transport has
// dropped the fragment. Opaque URLs (javascript:, mailto:, data:) come back
// unencoded.
std::string resolve_url(std::string_view base_url, std::string_view href);

// The fragment of |url| including the leading '#' (matching JS `location.hash`),
// or "" when there is none.
std::string_view url_fragment(std::string_view url);

// |url| with any '#fragment' removed (the "document" part, for same-document
// comparison during fragment navigation).
std::string_view url_without_fragment(std::string_view url);

// True when |url| is a `javascript:` URL (case-insensitive). Clicking one must
// not navigate — a real browser evaluates the script (and `javascript:void(0)`
// yields no navigation); we treat it as a no-op link.
bool is_javascript_url(std::string_view url);

// True when |host| is an IP literal rather than a domain name: IPv6 arrives
// bracketed or colon-bearing, IPv4 is digits and dots only. Such a host has no
// public suffix, and a cookie for it matches only itself.
bool is_ip_literal_host(std::string_view host);

// True when |url| uses a scheme the engine is willing to fetch from the network:
// http or https only.
//
// Everything else — file:, ftp:, gopher:, smb:, ... — is refused. libcurl serves
// several of those by default, so a page that linked to (or redirected to)
// `file://localhost/C:/…` could otherwise make the engine read a local file and
// render it as a document. Real browsers refuse to navigate web content to
// file: for exactly this reason.
bool is_fetchable_web_url(std::string_view url);

// --- Hummingbird's own origin and files (T-SEC-LOCAL-ASSET-PROBE-1) --------

// True when |url| is a document of the built-in demo site, i.e. exactly the
// URLs the loader routes to the stub network rather than to the internet:
// `http(s)://example.dev` followed by the end, `/` or `?`. Deliberately the
// routing test and not a parsed-host comparison, so "internal" can never
// disagree with "served by the stub": `https://EXAMPLE.dev/` and
// `https://example.dev:8443/` go to the real network, so they are not
// internal either. The demo's third-party tracker origin (`ads.example.net`)
// is routed to the stub too but is NOT a demo-site document.
bool is_builtin_demo_site_url(std::string_view url);

// True when |reference| names a file in a PUBLIC bundled-asset subtree:
// `assets/{icons,logos,fonts,stub}/...` or `assets/stub.css`. Strict grammar,
// checked on the raw text before anything decodes it: only `[A-Za-z0-9._-]`
// segments separated by single `/`, no segment starting with `.` (so no `.` /
// `..` traversal), and therefore no drive letters, `:` schemes or NTFS
// streams, backslashes, `%` escapes, queries or fragments. `assets/config/`
// (cookie jar, storage, identity) is never public.
//
// The ONE list of what Hummingbird lets web content read from its install:
// the loader applies it to a demo page's relative references, and the stub
// network to every `https://example.dev/assets/...` path it serves
// (T-SEC-STUB-SERVES-CONFIG-1). Do not add a second list.
bool is_public_asset_reference(std::string_view reference);

}  // namespace Hummingbird::Core
