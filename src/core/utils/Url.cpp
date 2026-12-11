#include "core/utils/Url.h"

#include <stddef.h>

#include <algorithm>
#include <initializer_list>
#include <string>
#include <string_view>

#include "core/utils/ParseUtils.h"
#include "core/utils/StringUtils.h"

namespace Hummingbird::Core {

namespace {

bool is_ascii_alpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

// Where the "://" after a valid scheme starts, or npos. RFC 3986 §3.1: a scheme
// is ALPHA *( ALPHA / DIGIT / "+" / "-" / "." ). Finding "://" ANYWHERE was the
// old test, which made a relative reference carrying an absolute URL in its
// query — Google's `/url?q=https://example.com/` — look absolute, so it was
// never resolved against the base.
size_t scheme_separator(std::string_view url) {
    const size_t pos = url.find("://");
    if (pos == std::string_view::npos || pos == 0 || !is_ascii_alpha(url[0])) return std::string_view::npos;
    for (size_t i = 1; i < pos; ++i) {
        const char c = url[i];
        if (!is_ascii_alpha(c) && !(c >= '0' && c <= '9') && c != '+' && c != '-' && c != '.') {
            return std::string_view::npos;
        }
    }
    return pos;
}

bool has_scheme(std::string_view url) {
    return scheme_separator(url) != std::string_view::npos;
}

// Case-insensitive check that |url| begins with |prefix| (an ASCII scheme like
// "javascript:").
bool starts_with_ci(std::string_view url, std::string_view lower_prefix) {
    if (url.size() < lower_prefix.size()) return false;
    for (size_t i = 0; i < lower_prefix.size(); ++i) {
        char c = url[i];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (c != lower_prefix[i]) return false;
    }
    return true;
}

// Pseudo-schemes that must never be resolved as a relative path: they are opaque
// (no authority/path to join against a base). Curated rather than "any scheme"
// so an ambiguous bare `host:port` href is left to the existing logic.
bool is_opaque_scheme_url(std::string_view url) {
    for (std::string_view scheme : {"javascript:", "mailto:", "tel:", "data:", "about:", "blob:"}) {
        if (starts_with_ci(url, scheme)) return true;
    }
    return false;
}

std::string normalize_path(std::string_view path) {
    std::string out;
    out.reserve(path.size());

    bool absolute = !path.empty() && path.front() == '/';
    const bool preserve_trailing_slash = path.size() > 1 && path.back() == '/';
    size_t i = 0;
    while (i < path.size()) {
        while (i < path.size() && path[i] == '/') ++i;
        size_t start = i;
        while (i < path.size() && path[i] != '/') ++i;
        std::string_view segment = path.substr(start, i - start);
        if (segment.empty() || segment == ".") {
            continue;
        }
        if (segment == "..") {
            if (!out.empty()) {
                size_t slash = out.find_last_of('/');
                if (slash == std::string::npos) {
                    out.clear();
                } else {
                    out.erase(slash);
                }
            }
            continue;
        }
        out.push_back('/');
        out.append(segment);
    }

    if (out.empty()) {
        return absolute ? "/" : std::string{};
    }
    if (preserve_trailing_slash && out.back() != '/') {
        out.push_back('/');
    }
    return out;
}

// normalize_path for a reference that may carry a query or fragment: only the
// path is dot-segment-normalized (RFC 3986 §5.2.4). Normalizing the whole
// reference collapsed the "//" inside `?q=https://x/` and resolved `..` in a
// query string.
std::string normalize_reference(std::string_view reference) {
    const size_t tail = reference.find_first_of("?#");
    if (tail == std::string_view::npos) return normalize_path(reference);
    std::string out = normalize_path(reference.substr(0, tail));
    if (out.empty()) out = "/";
    out.append(reference.substr(tail));
    return out;
}

std::string base_dir(std::string_view path) {
    if (path.empty()) return "/";
    size_t slash = path.find_last_of('/');
    if (slash == std::string_view::npos) return "/";
    if (slash == 0) return "/";
    return std::string(path.substr(0, slash + 1));
}

// Where |url|'s authority lies, for a `scheme://authority...` URL. RFC 3986
// §3.2: the authority ends at the first '/', '?' or '#'. Ending it only at '/'
// made `https://evil.example?.bank.example` parse with host
// `evil.example?.bank.example` — which domain-matches `bank.example`, so the
// jar sent bank's cookies to a request the transport delivered to
// evil.example, and accepted `Domain=bank.example` cookies back from it.
struct AuthoritySpan {
    size_t begin = 0;
    size_t end = 0;
};

std::optional<AuthoritySpan> authority_span(std::string_view url) {
    const size_t scheme_pos = scheme_separator(url);
    if (scheme_pos == std::string_view::npos) return std::nullopt;
    const size_t begin = scheme_pos + 3;
    const size_t end = url.find_first_of("/?#", begin);
    return AuthoritySpan{begin, end == std::string_view::npos ? url.size() : end};
}

// Where the userinfo of |url| ends, i.e. one past its last '@' (WHATWG: an '@'
// inside the userinfo is data, so the host follows the LAST one), or nullopt
// when the authority carries none.
std::optional<size_t> userinfo_end(std::string_view url, const AuthoritySpan& span) {
    const size_t at = url.substr(0, span.end).rfind('@');
    if (at == std::string_view::npos || at < span.begin) return std::nullopt;
    return at + 1;
}

// --- URL Standard percent-encoding (T-URL-PERCENT-ENCODE-1) -----------------
//
// The URL parser percent-encodes each component with its own set (URL
// Standard 1.3): a space, a non-ASCII byte (the UTF-8 of a code point above
// U+007E), a C0 control and the few ASCII characters a component cannot hold
// raw. '%' is in no set, so an existing `%XX` stays as written and so does an
// invalid one (`%zz`, a lone `%`): the parser never decodes, and never repairs
// what it cannot read. Encoding is therefore idempotent, which is what lets an
// already-serialised URL (a base, a redirect target) pass through again.
enum class PercentEncodeSet { Query, SpecialQuery, Path, Userinfo };

bool in_c0_control_percent_encode_set(unsigned char c) {
    return c < 0x20 || c > 0x7E;
}

bool in_query_percent_encode_set(unsigned char c) {
    return in_c0_control_percent_encode_set(c) || c == ' ' || c == '"' || c == '#' || c == '<' || c == '>';
}

bool in_path_percent_encode_set(unsigned char c) {
    return in_query_percent_encode_set(c) || c == '?' || c == '^' || c == '`' || c == '{' || c == '}';
}

bool in_percent_encode_set(unsigned char c, PercentEncodeSet set) {
    switch (set) {
        case PercentEncodeSet::Query:
            return in_query_percent_encode_set(c);
        case PercentEncodeSet::SpecialQuery:
            return in_query_percent_encode_set(c) || c == '\'';
        case PercentEncodeSet::Path:
            return in_path_percent_encode_set(c);
        case PercentEncodeSet::Userinfo:
            return in_path_percent_encode_set(c) || c == '/' || c == ':' || c == ';' || c == '=' || c == '@' ||
                   (c >= '[' && c <= '^') || c == '|';
    }
    return false;
}

void append_percent_encoded(std::string& out, std::string_view text, PercentEncodeSet set) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    for (const char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        if (!in_percent_encode_set(c, set)) {
            out.push_back(ch);
            continue;
        }
        out.push_back('%');
        out.push_back(kHex[c >> 4]);
        out.push_back(kHex[c & 0x0F]);
    }
}

// The schemes the URL Standard calls special. Their query adds the apostrophe
// to its percent-encode set.
bool is_special_scheme(std::string_view scheme) {
    for (std::string_view special : {"http", "https", "ws", "wss", "ftp", "file"}) {
        if (Utils::equals_ignore_case(scheme, special)) return true;
    }
    return false;
}

// URL Standard, basic URL parser, first steps: leading and trailing C0
// controls and spaces are dropped, and every ASCII tab or newline anywhere in
// the input is removed (an href wrapped across lines in the markup is one URL).
std::string without_tab_or_newline(std::string_view input) {
    while (!input.empty() && static_cast<unsigned char>(input.front()) <= 0x20) input.remove_prefix(1);
    while (!input.empty() && static_cast<unsigned char>(input.back()) <= 0x20) input.remove_suffix(1);
    std::string out;
    out.reserve(input.size());
    for (const char c : input) {
        if (c != '\t' && c != '\n' && c != '\r') out.push_back(c);
    }
    return out;
}

// |url| (an absolute `scheme://` URL) with each component percent-encoded by
// its own set: userinfo, path, query. Scheme, host and port are kept as
// written. A URL without `://` (javascript:, mailto:, data:, a reference that
// could not be resolved) is returned unchanged: none of those reaches the
// transport.
//
// The FRAGMENT is left as written for now (T-URL-FRAGMENT-ENCODE-1): applying
// the fragment set needs the element-id lookup behind `#anchor` scrolling to
// percent-decode first, or `href="#sekce-ž"` would stop finding `id="sekce-ž"`.
// It never reaches the network either way: the transport drops it
// (`CurlNetwork::transport_url`), as HTTP never sends a fragment.
std::string serialize_url(std::string_view url) {
    const auto span = authority_span(url);
    if (!span) return std::string(url);

    std::string out;
    out.reserve(url.size() + url.size() / 4);
    out.append(url.substr(0, span->begin));
    const bool special = is_special_scheme(url.substr(0, span->begin - 3));

    size_t host_begin = span->begin;
    if (const auto end = userinfo_end(url, *span)) {
        // Username and password split at the FIRST ':'; a later ':' and every
        // '@' but the last are data, and encoded.
        const std::string_view userinfo = url.substr(span->begin, *end - 1 - span->begin);
        const size_t colon = userinfo.find(':');
        append_percent_encoded(out, userinfo.substr(0, colon), PercentEncodeSet::Userinfo);
        if (colon != std::string_view::npos) {
            out.push_back(':');
            append_percent_encoded(out, userinfo.substr(colon + 1), PercentEncodeSet::Userinfo);
        }
        out.push_back('@');
        host_begin = *end;
    }
    out.append(url.substr(host_begin, span->end - host_begin));

    const std::string_view rest = url.substr(span->end);
    const size_t hash = rest.find('#');
    const std::string_view before_fragment = rest.substr(0, hash);
    const size_t question = before_fragment.find('?');
    append_percent_encoded(out, before_fragment.substr(0, question), PercentEncodeSet::Path);
    if (question != std::string_view::npos) {
        out.push_back('?');
        append_percent_encoded(out, before_fragment.substr(question + 1),
                               special ? PercentEncodeSet::SpecialQuery : PercentEncodeSet::Query);
    }
    if (hash != std::string_view::npos) {
        out.append(rest.substr(hash));
    }
    return out;
}

}  // namespace

std::optional<UrlParts> parse_absolute_url(std::string_view url) {
    url = Utils::trim_ascii_whitespace(url);
    const auto span = authority_span(url);
    if (!span) return std::nullopt;

    UrlParts out;
    out.scheme = Utils::to_lower(url.substr(0, span->begin - 3));
    if (span->begin >= url.size()) return std::nullopt;

    std::string_view rest = url.substr(span->end);
    if (rest.empty()) {
        out.path = "/";
    } else if (rest.front() == '/') {
        out.path = std::string(rest);
    } else {
        out.path = "/" + std::string(rest);  // `host?q` is `host/?q`
    }

    // Credentials (`user:pass@host`) are skipped, not carried: Hummingbird
    // ignores them (README, "Behaviour notes"). The host is what the transport
    // contacts once ResourceLoader has stripped them (strip_url_credentials), so
    // cookies and origins key on that host. Before 1186b0d, `user@host` parsed
    // with the '@' inside the host.
    const size_t host_begin = userinfo_end(url, *span).value_or(span->begin);
    std::string_view authority = url.substr(host_begin, span->end - host_begin);

    size_t port_pos = authority.find(':');
    if (port_pos == std::string_view::npos) {
        out.host = Utils::to_lower(authority);
    } else {
        out.host = Utils::to_lower(authority.substr(0, port_pos));
        std::string_view port_str = authority.substr(port_pos + 1);
        if (!port_str.empty()) {
            auto parsed_port = Utils::parse_long(port_str, Utils::NumberParseMode::Strict);
            if (!parsed_port.has_value()) {
                return std::nullopt;
            }
            if (*parsed_port > 0 && *parsed_port <= 65535) {
                out.port = static_cast<uint16_t>(*parsed_port);
            }
        }
    }

    if (out.host.empty()) return std::nullopt;
    return out;
}

std::string strip_url_credentials(std::string_view url) {
    const auto span = authority_span(url);
    if (!span) return std::string(url);
    const auto end = userinfo_end(url, *span);
    if (!end) return std::string(url);
    std::string out(url.substr(0, span->begin));
    out.append(url.substr(*end));
    return out;
}

bool url_has_credentials(std::string_view url) {
    const auto span = authority_span(url);
    return span && userinfo_end(url, *span).has_value();
}

std::string normalize_input_url(std::string_view raw_input) {
    const std::string cleaned = without_tab_or_newline(raw_input);
    const std::string_view input = cleaned;
    if (input.empty()) return {};

    // Opaque pseudo-schemes (about:bookmarks, mailto:, ...) are kept verbatim
    // rather than treated as a bare host to prefix with https://.
    if (is_opaque_scheme_url(input)) {
        return std::string(input);
    }

    // Credentials are dropped here, so the address bar, history and the
    // document's own URL never hold them (browsers display a URL without them).
    // Then the URL is serialised exactly as a page's link would be.
    std::string normalized;
    if (input.rfind("//", 0) == 0) {
        normalized = "https:";
    } else if (!has_scheme(input)) {
        // A bare host/path defaults to https.
        normalized = "https://";
    }
    normalized.append(input);
    return serialize_url(strip_url_credentials(normalized));
}

namespace {

// resolve_url before serialisation: |href| is already free of tabs, newlines
// and surrounding whitespace.
std::string resolve_reference(std::string_view base_url, std::string_view href) {
    if (href.empty()) return {};

    // Opaque pseudo-schemes (javascript:, mailto:, ...) are not resolved against
    // the base — they carry no path to join. Returned verbatim so callers can
    // recognize them (e.g. skip navigating a javascript: link).
    if (is_opaque_scheme_url(href)) {
        return std::string(href);
    }

    if (has_scheme(href)) {
        return std::string(href);
    }

    auto base = parse_absolute_url(base_url);
    if (!base) {
        return std::string(href);
    }

    if (href.rfind("//", 0) == 0) {
        return base->scheme + ":" + std::string(href);
    }

    // parse_absolute_url keeps the base's query and fragment inside `path`, but a
    // relative reference must not inherit them wholesale (RFC 3986 §5.3): a #frag
    // reference replaces the fragment (keeping the query); a ?query or path
    // reference drops both. Split them out so each branch appends cleanly.
    std::string_view base_path = base->path;
    std::string_view path_no_fragment = base_path.substr(0, base_path.find('#'));
    std::string_view path_only = base_path.substr(0, base_path.find_first_of("?#"));

    if (href.front() == '/') {
        std::string path = normalize_reference(href);
        std::string resolved = base->scheme + "://" + base->host;
        if (base->port) {
            resolved += ":" + std::to_string(*base->port);
        }
        resolved += path;
        return resolved;
    }

    if (href.front() == '#' || href.front() == '?') {
        std::string resolved = base->scheme + "://" + base->host;
        if (base->port) {
            resolved += ":" + std::to_string(*base->port);
        }
        // #frag keeps the base query and swaps the fragment; ?query drops both.
        resolved += href.front() == '#' ? std::string(path_no_fragment) : std::string(path_only);
        resolved += std::string(href);
        return resolved;
    }

    std::string dir = base_dir(path_only);
    std::string combined = dir + std::string(href);
    std::string path = normalize_reference(combined);

    std::string resolved = base->scheme + "://" + base->host;
    if (base->port) {
        resolved += ":" + std::to_string(*base->port);
    }
    resolved += path.empty() ? "/" : path;
    return resolved;
}

}  // namespace

std::string resolve_url(std::string_view base_url, std::string_view href) {
    return serialize_url(resolve_reference(base_url, without_tab_or_newline(href)));
}

std::string_view url_fragment(std::string_view url) {
    const auto pos = url.find('#');
    return pos == std::string_view::npos ? std::string_view{} : url.substr(pos);
}

std::string_view url_without_fragment(std::string_view url) {
    const auto pos = url.find('#');
    return pos == std::string_view::npos ? url : url.substr(0, pos);
}

bool is_ip_literal_host(std::string_view host) {
    const auto is_digit = [](char c) { return c >= '0' && c <= '9'; };
    if (host.find(':') != std::string_view::npos) return true;
    return !host.empty() && std::all_of(host.begin(), host.end(), [&](char c) { return is_digit(c) || c == '.'; }) &&
           std::any_of(host.begin(), host.end(), is_digit);
}

bool is_fetchable_web_url(std::string_view url) {
    auto parts = parse_absolute_url(url);
    if (!parts) return false;
    return parts->scheme == "http" || parts->scheme == "https";
}

bool is_javascript_url(std::string_view url) {
    return starts_with_ci(Utils::trim_ascii_whitespace(url), "javascript:");
}

bool is_builtin_demo_site_url(std::string_view url) {
    for (std::string_view prefix : {"http://example.dev", "https://example.dev"}) {
        if (url.rfind(prefix, 0) != 0) continue;
        if (url.size() == prefix.size()) return true;
        const char next = url[prefix.size()];
        if (next == '/' || next == '?') return true;
    }
    return false;
}

bool is_public_asset_reference(std::string_view reference) {
    if (reference == "assets/stub.css") return true;

    std::string_view rest;
    for (std::string_view subtree : {"assets/icons/", "assets/logos/", "assets/fonts/", "assets/stub/"}) {
        if (reference.rfind(subtree, 0) == 0) {
            rest = reference.substr(subtree.size());
            break;
        }
    }
    if (rest.empty()) return false;

    // Walk the remaining segments. Every one must be non-empty, must not start
    // with '.', and may only use the portable filename characters.
    size_t segment_start = 0;
    for (size_t i = 0; i <= rest.size(); ++i) {
        if (i == rest.size() || rest[i] == '/') {
            if (i == segment_start || rest[segment_start] == '.') return false;
            segment_start = i + 1;
            continue;
        }
        const char c = rest[i];
        const bool portable = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                              c == '_' || c == '-';
        if (!portable) return false;
    }
    return true;
}

}  // namespace Hummingbird::Core
