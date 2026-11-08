#include "core/net/Cookie.h"

#include <algorithm>
#include <cctype>

#include "core/net/PublicSuffix.h"
#include "core/utils/ParseUtils.h"
#include "core/utils/StringUtils.h"
#include "core/utils/Url.h"

namespace Hummingbird::Core {

namespace {

bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

// RFC 6265 §5.1.1 delimiter set: everything that is not a date character.
bool is_date_delimiter(char c) {
    if (c == 0x09) return true;
    const auto u = static_cast<unsigned char>(c);
    return (u >= 0x20 && u <= 0x2F) || (u >= 0x3B && u <= 0x40) || (u >= 0x5B && u <= 0x60) || (u >= 0x7B && u <= 0x7E);
}

// A host that is an IP literal can only ever match itself, so the subdomain
// suffix rule must not apply to it. IPv6 arrives bracketed or colon-bearing;
// IPv4 is digits and dots only.
bool is_ip_literal(std::string_view host) {
    if (host.find(':') != std::string_view::npos) return true;
    return !host.empty() && std::all_of(host.begin(), host.end(), [](char c) { return is_digit(c) || c == '.'; }) &&
           std::any_of(host.begin(), host.end(), is_digit);
}

// RFC 2616 token: US-ASCII minus CTLs and separators. RFC 6265 §4.1.1 requires
// a cookie-name to be one. A name outside this set is what would let a stored
// cookie forge a second one when the jar re-serializes it into a Cookie header.
bool is_token_char(char c) {
    const auto u = static_cast<unsigned char>(c);
    if (u < 0x20 || u >= 0x7F) return false;  // CTLs, DEL, and non-ASCII
    switch (c) {
        case '(':
        case ')':
        case '<':
        case '>':
        case '@':
        case ',':
        case ';':
        case ':':
        case '\\':
        case '"':
        case '/':
        case '[':
        case ']':
        case '?':
        case '=':
        case '{':
        case '}':
        case ' ':
            return false;
        default:
            return true;
    }
}

bool is_valid_cookie_name(std::string_view name) {
    return !name.empty() && std::all_of(name.begin(), name.end(), is_token_char);
}

// True for the bytes that must never survive into a stored cookie, because the
// jar writes every field back out twice: into a `Cookie` request header, and
// into its own tab-separated file. A CTL corrupts both; a ';' forges a second
// cookie in the first.
//
// DEVIATION (deliberate, and what shipping browsers do): §4.1.1's cookie-octet
// also excludes SP, ',' and '"', and non-ASCII entirely. Real sites send all of
// those in values, and rejecting them would break pages for no security gain —
// none of them can terminate a header field or a TSV field. Only the injection
// set is enforced.
bool is_injection_byte(char c) {
    const auto u = static_cast<unsigned char>(c);
    return u < 0x20 || u == 0x7F || c == ';';
}

bool has_injection_byte(std::string_view text) {
    return std::any_of(text.begin(), text.end(), is_injection_byte);
}

int month_from_name(std::string_view token) {
    static constexpr std::string_view kMonths[] = {"jan", "feb", "mar", "apr", "may", "jun",
                                                   "jul", "aug", "sep", "oct", "nov", "dec"};
    if (token.size() < 3) return 0;
    const std::string prefix = Utils::to_lower(token.substr(0, 3));
    for (int i = 0; i < 12; ++i) {
        if (prefix == kMonths[i]) return i + 1;
    }
    return 0;
}

// Parses "h:m:s" out of a token, per the RFC's time production.
bool parse_time_token(std::string_view token, int& hour, int& minute, int& second) {
    const size_t first = token.find(':');
    if (first == std::string_view::npos) return false;
    const size_t next = token.find(':', first + 1);
    if (next == std::string_view::npos) return false;

    auto h = Utils::parse_long(token.substr(0, first), Utils::NumberParseMode::Strict);
    auto m = Utils::parse_long(token.substr(first + 1, next - first - 1), Utils::NumberParseMode::Strict);
    auto s = Utils::parse_long(token.substr(next + 1), Utils::NumberParseMode::Strict);
    if (!h || !m || !s) return false;
    if (*h > 23 || *m > 59 || *s > 59 || *h < 0 || *m < 0 || *s < 0) return false;
    hour = static_cast<int>(*h);
    minute = static_cast<int>(*m);
    second = static_cast<int>(*s);
    return true;
}

// RFC 6265bis §5.6.2 Max-Age: an optional '-' then digits, anything else
// ignored. Saturates rather than failing on overflow: `Max-Age=99999999999` is
// a valid "very long", and `long` is 32-bit on Windows, so parse_long refused it
// there and the cookie silently became a session cookie. The result is already
// clamped to [0, kMaxCookieAge] — a zero or negative age means "expire now".
std::optional<std::chrono::seconds> parse_max_age(std::string_view value) {
    const bool negative = !value.empty() && value.front() == '-';
    const std::string_view digits = negative ? value.substr(1) : value;
    if (digits.empty() || !std::all_of(digits.begin(), digits.end(), is_digit)) return std::nullopt;
    if (negative) return std::chrono::seconds{0};
    long long seconds = 0;
    for (const char c : digits) {
        seconds = seconds * 10 + (c - '0');
        if (seconds >= kMaxCookieAge.count()) return kMaxCookieAge;
    }
    return std::chrono::seconds{seconds};
}

std::string_view trim(std::string_view input) {
    return Utils::trim_ascii_whitespace(input);
}

// Splits "name=value"; a missing '=' yields an empty name so callers can reject.
std::pair<std::string_view, std::string_view> split_pair(std::string_view input) {
    const size_t eq = input.find('=');
    if (eq == std::string_view::npos) {
        return {trim(input), {}};
    }
    return {trim(input.substr(0, eq)), trim(input.substr(eq + 1))};
}

}  // namespace

std::optional<CookieTime> parse_cookie_date(std::string_view input) {
    int hour = -1, minute = -1, second = -1;
    int day = -1, month = 0, year = -1;

    size_t pos = 0;
    while (pos < input.size()) {
        while (pos < input.size() && is_date_delimiter(input[pos])) ++pos;
        const size_t start = pos;
        while (pos < input.size() && !is_date_delimiter(input[pos])) ++pos;
        const std::string_view token = input.substr(start, pos - start);
        if (token.empty()) continue;

        if (hour < 0 && parse_time_token(token, hour, minute, second)) {
            continue;
        }
        if (day < 0 && is_digit(token[0]) && token.size() <= 2) {
            if (auto value = Utils::parse_long(token, Utils::NumberParseMode::Strict);
                value && *value >= 1 && *value <= 31) {
                day = static_cast<int>(*value);
                continue;
            }
        }
        if (month == 0) {
            if (const int parsed = month_from_name(token); parsed != 0) {
                month = parsed;
                continue;
            }
        }
        if (year < 0 && is_digit(token[0])) {
            if (auto value = Utils::parse_long(token, Utils::NumberParseMode::Strict); value && *value >= 0) {
                year = static_cast<int>(*value);
                continue;
            }
        }
    }

    if (day < 0 || month == 0 || year < 0 || hour < 0) {
        return std::nullopt;
    }
    // RFC 6265 §5.1.1: two-digit years map into 1970-2069.
    if (year >= 70 && year <= 99) {
        year += 1900;
    } else if (year >= 0 && year <= 69) {
        year += 2000;
    }
    if (year < 1601) {
        return std::nullopt;
    }

    const std::chrono::year_month_day ymd{std::chrono::year{year}, std::chrono::month{static_cast<unsigned>(month)},
                                          std::chrono::day{static_cast<unsigned>(day)}};
    if (!ymd.ok()) {
        return std::nullopt;
    }
    // Computed in whole seconds, then clamped into what CookieTime can hold.
    // libstdc++ and libc++ count system_clock in nanoseconds, which spans only
    // 1677-2262, and `Expires=Fri, 31 Dec 9999 23:59:59 GMT` is a common
    // "never expires" sentinel: converting it directly overflowed. Start from
    // sys_seconds, not sys_days: MSVC's hours and minutes have an `int` rep, so
    // days + hours + minutes overflows 32 bits before seconds widens it.
    const std::chrono::sys_seconds date = std::chrono::sys_seconds{std::chrono::sys_days{ymd}} +
                                          std::chrono::hours{hour} + std::chrono::minutes{minute} +
                                          std::chrono::seconds{second};
    const auto earliest = std::chrono::ceil<std::chrono::seconds>(CookieTime::min());
    const auto latest = std::chrono::floor<std::chrono::seconds>(CookieTime::max());
    return std::chrono::time_point_cast<CookieClock::duration>(std::clamp(date, earliest, latest));
}

bool domain_matches(std::string_view host, std::string_view domain) {
    if (host.empty() || domain.empty()) return false;
    if (Utils::equals_ignore_case(host, domain)) return true;
    // Only a real subdomain matches, and never for an IP literal.
    if (is_ip_literal(host)) return false;
    if (host.size() <= domain.size()) return false;
    const size_t offset = host.size() - domain.size();
    if (host[offset - 1] != '.') return false;
    return Utils::equals_ignore_case(host.substr(offset), domain);
}

bool path_matches(std::string_view request_path, std::string_view cookie_path) {
    if (cookie_path.empty()) return false;
    if (request_path == cookie_path) return true;
    if (request_path.size() <= cookie_path.size()) return false;
    if (request_path.substr(0, cookie_path.size()) != cookie_path) return false;
    // "/foo" covers "/foo/bar" but must not cover "/foobar".
    return cookie_path.back() == '/' || request_path[cookie_path.size()] == '/';
}

std::string default_cookie_path(std::string_view request_path) {
    if (request_path.empty() || request_path.front() != '/') {
        return "/";
    }
    const size_t last_slash = request_path.find_last_of('/');
    if (last_slash == 0) {
        return "/";
    }
    return std::string(request_path.substr(0, last_slash));
}

std::string cookie_path_of_url(std::string_view url) {
    auto parts = parse_absolute_url(url);
    if (!parts) {
        return "/";
    }
    std::string_view path{parts->path};
    if (const size_t cut = path.find_first_of("?#"); cut != std::string_view::npos) {
        path = path.substr(0, cut);
    }
    if (path.empty()) {
        return "/";
    }
    return std::string(path);
}

std::optional<Cookie> parse_set_cookie(std::string_view header_value, std::string_view request_url, CookieTime now) {
    auto request = parse_absolute_url(request_url);
    if (!request) {
        return std::nullopt;
    }

    // §5.2: the name-value pair is everything before the first ';'.
    const size_t first_semi = header_value.find(';');
    const std::string_view pair = header_value.substr(0, first_semi);
    auto [name, value] = split_pair(pair);
    // A Set-Cookie with no '=' at all, or an empty name, is ignored entirely.
    if (name.empty() || pair.find('=') == std::string_view::npos) {
        return std::nullopt;
    }
    // §4.1.1 charset (story 9.0.3.3): the name must be a token, and neither name
    // nor value may carry a byte that could forge a second cookie or a second
    // field when the jar writes them back out.
    if (!is_valid_cookie_name(name) || has_injection_byte(value)) {
        return std::nullopt;
    }

    Cookie cookie;
    cookie.name = std::string(name);
    cookie.value = std::string(value);
    cookie.created = now;
    cookie.last_access = now;

    // Max-Age wins over Expires (§5.3 step 3), so track them separately and
    // resolve after the whole attribute list is read.
    std::optional<CookieTime> expires_attr;
    std::optional<std::chrono::seconds> max_age_attr;
    std::string domain_attr;
    std::string path_attr;

    size_t pos = first_semi == std::string_view::npos ? header_value.size() : first_semi + 1;
    while (pos < header_value.size()) {
        const size_t semi = header_value.find(';', pos);
        const std::string_view chunk =
            semi == std::string_view::npos ? header_value.substr(pos) : header_value.substr(pos, semi - pos);
        pos = semi == std::string_view::npos ? header_value.size() : semi + 1;

        auto [attr_name, attr_value] = split_pair(chunk);
        if (attr_name.empty()) continue;

        if (Utils::equals_ignore_case(attr_name, "expires")) {
            expires_attr = parse_cookie_date(attr_value);
        } else if (Utils::equals_ignore_case(attr_name, "max-age")) {
            max_age_attr = parse_max_age(attr_value);
        } else if (Utils::equals_ignore_case(attr_name, "domain")) {
            domain_attr = Utils::to_lower(attr_value);
        } else if (Utils::equals_ignore_case(attr_name, "path")) {
            path_attr = std::string(attr_value);
        } else if (Utils::equals_ignore_case(attr_name, "secure")) {
            cookie.secure = true;
        } else if (Utils::equals_ignore_case(attr_name, "httponly")) {
            cookie.http_only = true;
        } else if (Utils::equals_ignore_case(attr_name, "samesite")) {
            if (Utils::equals_ignore_case(attr_value, "strict")) {
                cookie.same_site = SameSite::Strict;
            } else if (Utils::equals_ignore_case(attr_value, "none")) {
                cookie.same_site = SameSite::None;
            } else {
                cookie.same_site = SameSite::Lax;
            }
        }
    }

    // RFC 6265bis §5.6.1-2: no cookie lives longer than the age limit, however
    // far out its Expires or Max-Age points. Clamping also keeps the arithmetic
    // in range — `Max-Age=9223372036854775807` overflowed the nanosecond
    // system_clock that GCC and Clang use.
    if (max_age_attr.has_value()) {
        // A zero or negative Max-Age means "expire now", which the jar turns into
        // a removal. parse_max_age has already clamped it.
        cookie.expires = now + *max_age_attr;
    } else if (expires_attr.has_value()) {
        cookie.expires = std::min(*expires_attr, now + kMaxCookieAge);
    }

    // §5.3 steps 5-6: a Domain the request host is not within is rejected
    // outright, so a page cannot set a cookie for an unrelated site.
    if (!domain_attr.empty()) {
        if (domain_attr.front() == '.') {
            domain_attr.erase(0, 1);
        }
    }
    if (domain_attr.empty()) {
        cookie.host_only = true;
        cookie.domain = request->host;
    } else if (is_public_suffix(domain_attr)) {
        // §5.3 step 5: a Domain that is a public suffix is only tolerated when it
        // IS the request host (a site literally served from `co.uk`), and then
        // only as a host-only cookie. Anything else would let a page on
        // `a.co.uk` plant a cookie that `b.co.uk` reads back.
        if (!Utils::equals_ignore_case(request->host, domain_attr)) {
            return std::nullopt;
        }
        cookie.host_only = true;
        cookie.domain = request->host;
    } else {
        if (!domain_matches(request->host, domain_attr)) {
            return std::nullopt;
        }
        cookie.host_only = false;
        cookie.domain = domain_attr;
    }

    cookie.path = (path_attr.empty() || path_attr.front() != '/') ? default_cookie_path(cookie_path_of_url(request_url))
                                                                  : path_attr;
    // Domain and path are re-serialized into the jar file just as name and value
    // are, so the same bytes are just as dangerous there (9.0.3.3). The host and
    // the default path come from a parsed URL and cannot carry them; an
    // attacker-supplied attribute can.
    if (has_injection_byte(cookie.domain) || has_injection_byte(cookie.path)) {
        return std::nullopt;
    }

    // RFC 6265bis §5.4: SameSite=None is only meaningful on a Secure cookie, and
    // announcing cross-site availability without it is rejected rather than
    // silently downgraded to Lax — a silent downgrade would look like it worked.
    if (cookie.same_site == SameSite::None && !cookie.secure) {
        return std::nullopt;
    }
    return cookie;
}

bool is_same_site(std::string_view request_host, std::string_view initiator_host) {
    // No initiator: a user-typed URL or bookmark, which is not a cross-site
    // request at all.
    if (initiator_host.empty()) return true;
    if (Utils::equals_ignore_case(request_host, initiator_host)) return true;

    // Same site means same registrable domain (9.0.3.1). An empty result means
    // there is no registrable domain at all — an IP literal, or a host that is
    // itself a public suffix — and two such hosts are same-site only when they
    // are the same host, which the equality check above already ruled out.
    const std::string_view request_site = registrable_domain(request_host);
    const std::string_view initiator_site = registrable_domain(initiator_host);
    if (request_site.empty() || initiator_site.empty()) return false;
    return Utils::equals_ignore_case(request_site, initiator_site);
}

bool same_site_allows(const Cookie& cookie, std::string_view request_host, const CookieRequestContext& context) {
    if (cookie.same_site == SameSite::None) {
        return true;  // explicitly cross-site (and Secure, enforced at parse).
    }
    if (is_same_site(request_host, context.initiator_host)) {
        return true;
    }
    // Cross-site from here on.
    if (cookie.same_site == SameSite::Strict) {
        return false;
    }
    // Lax rides a cross-site request only as a top-level navigation with a safe
    // method: following a link carries your session, a POST or a subresource
    // fetch does not.
    return context.top_level_navigation && context.safe_method;
}

}  // namespace Hummingbird::Core
