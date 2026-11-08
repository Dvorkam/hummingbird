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
// display a URL without them.
std::string normalize_input_url(std::string_view input);

// Resolve |href| relative to |base_url|. If |href| is absolute, returns it unchanged.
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

}  // namespace Hummingbird::Core
