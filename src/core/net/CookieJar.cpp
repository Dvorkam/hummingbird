#include "core/net/CookieJar.h"

#include <algorithm>
#include <fstream>
#include <sstream>

#include "core/utils/Log.h"
#include "core/utils/ParseUtils.h"
#include "core/utils/PathEncoding.h"
#include "core/utils/ProfilePath.h"
#include "core/utils/StringUtils.h"
#include "core/utils/Url.h"

namespace Hummingbird::Core {

namespace {

bool scheme_is_secure(std::string_view scheme) {
    return Utils::equals_ignore_case(scheme, "https");
}

}  // namespace

bool CookieJar::store_from_header(std::string_view request_url, std::string_view set_cookie_value, CookieTime now) {
    return store(request_url, set_cookie_value, now, Source::Http, {});
}

bool CookieJar::store_from_script(std::string_view document_url, std::string_view cookie_string, CookieTime now) {
    return store(document_url, cookie_string, now, Source::Script, {});
}

bool CookieJar::store(std::string_view request_url, std::string_view set_cookie_value, CookieTime now, Source source,
                      const CookieRequestContext& context) {
    const auto request = parse_absolute_url(request_url);
    if (!request) {
        return false;
    }
    auto parsed = parse_set_cookie(set_cookie_value, request_url, now);
    if (!parsed) {
        return false;
    }

    // RFC 6265bis §5.7: a script may not create an HttpOnly cookie. The flag
    // means "no script ever touches this", and a script-made one would be the
    // contradiction that lets XSS plant what it then cannot be blamed for.
    if (source == Source::Script && parsed->http_only) {
        HB_LOG_DEBUG("[cookies] refusing HttpOnly cookie from script: " << parsed->name);
        return false;
    }

    // RFC 6265bis storage algorithm: an insecure response cannot create any
    // Secure cookie. Enforce this at the jar boundary shared by HTTP and
    // document.cookie, before the more specific name-prefix guarantees below.
    if (parsed->secure && !scheme_is_secure(request->scheme)) {
        HB_LOG_DEBUG("[cookies] refusing Secure cookie from insecure origin: " << parsed->name);
        return false;
    }
    // ...nor overwrite or shadow one ("Leave Secure Cookies Alone", RFC
    // 6265bis §5.7). Refusing to CREATE a Secure cookie over http is not
    // enough on its own: a network attacker on http://bank could still replace
    // the Secure session cookie bank set over https with one of its choosing,
    // which is session fixation by another route.
    if (!parsed->secure && !scheme_is_secure(request->scheme) && shadows_secure_cookie(*parsed)) {
        HB_LOG_DEBUG("[cookies] refusing insecure cookie that would shadow a Secure one: " << parsed->name);
        return false;
    }

    // RFC 6265bis §5.7, the same-site-flag step. Before the lookup of a stored
    // cookie, so one refused here does not replace or delete it either. (One
    // marked SameSite=None; Secure is not refused and does, as in browsers.)
    if (!same_site_allows_setting(*parsed, request->host, context)) {
        HB_LOG_DEBUG("[cookies] refusing a cookie set in another site's page without SameSite=None: " << parsed->name);
        return false;
    }

    // Cookie name prefixes (RFC 6265bis §5.5). `__Secure-` and `__Host-` are a
    // promise the NAME makes about the cookie, which a server relies on: seeing
    // `__Host-session` back is supposed to guarantee it was set over https, by
    // this exact host, for the whole origin — so a subdomain, or a
    // man-in-the-middle on http, cannot have planted it.
    //
    // Accepting a prefixed cookie that does not meet the conditions turns that
    // guarantee into a lie, which is worse than not supporting prefixes at all:
    // a site can defend itself against an engine it knows ignores them, not
    // against one that says yes and means no.
    //
    // Found by the T-COOKIE-CONFORMANCE-VECTORS-1 table on its first run.
    //
    // **Matched CASE-INSENSITIVELY, and the spec is asymmetric about this in a
    // way that is easy to read the wrong way round.** RFC 6265bis §4.1.3 tells
    // SERVERS to use a case-sensitive match when producing a prefixed cookie;
    // §5.4 tells USER AGENTS the opposite — "UAs MUST match the prefix string
    // case-insensitively". We are a user agent, so §5.4 is the rule that binds
    // us, and it is a MUST.
    //
    // The reason is a real bypass (httpwg/http-extensions#2231, closed by
    // #2236): cookie NAMES are case-sensitive, but plenty of server frameworks
    // compare them case-insensitively. An attacker who can set an insecure
    // `__secure-session` on a site whose backend lowercases names gets it
    // treated as the protected `__Secure-session` — the guarantee laundered
    // through a case difference. Matching case-insensitively here closes that,
    // and costs only that a page cannot store an unprotected cookie whose name
    // happens to look like a prefix.
    //
    // Note what this does NOT do: the cookies stay distinct. `__Secure-a` and
    // `__secure-a` both face the conditions and remain two different cookies.
    const auto has_prefix = [](std::string_view name, std::string_view prefix) {
        return name.size() >= prefix.size() && Utils::equals_ignore_case(name.substr(0, prefix.size()), prefix);
    };
    if (has_prefix(parsed->name, "__Host-")) {
        const bool root_path = parsed->path == "/";
        if (!parsed->secure || !parsed->host_only || !root_path) {
            HB_LOG_DEBUG(
                "[cookies] refusing __Host- cookie that does not meet the prefix conditions: " << parsed->name);
            return false;
        }
    } else if (has_prefix(parsed->name, "__Secure-")) {
        if (!parsed->secure) {
            HB_LOG_DEBUG("[cookies] refusing __Secure- cookie without the Secure attribute: " << parsed->name);
            return false;
        }
    }

    // §6.1: refuse an oversized cookie outright rather than store it and evict
    // something real to make room. Applies to a replacement too — a cookie may
    // not grow past the cap by being re-set.
    if (parsed->name.size() + parsed->value.size() > kMaxCookieBytes) {
        HB_LOG_DEBUG("[cookies] refusing oversized cookie: " << parsed->name);
        return false;
    }

    // §5.3 step 11: a same-identity cookie replaces the stored one. Preserve the
    // original creation time so the send-order tiebreak stays stable across a
    // refresh, which is what makes ordering deterministic for a session cookie
    // the server keeps re-setting.
    auto existing = std::find_if(cookies_.begin(), cookies_.end(),
                                 [&](const Cookie& cookie) { return cookie.same_identity_as(*parsed); });
    if (existing != cookies_.end()) {
        // A script may not replace (or, with Max-Age=0, delete) an HttpOnly
        // cookie either — otherwise XSS that cannot READ the session could
        // still swap it for one it chose.
        if (source == Source::Script && existing->http_only) {
            HB_LOG_DEBUG("[cookies] refusing script overwrite of HttpOnly cookie: " << parsed->name);
            return false;
        }
        parsed->created = existing->created;
        *existing = std::move(*parsed);
        // An update that lands already-expired (Max-Age=0, or a past Expires) is
        // how servers delete a cookie.
        if (existing->is_expired(now)) {
            cookies_.erase(existing);
        }
        return true;
    }

    if (parsed->is_expired(now)) {
        // Deleting a cookie that is not stored is a no-op, not a stored corpse.
        return true;
    }
    evict_for(parsed->domain, now);
    cookies_.push_back(std::move(*parsed));
    return true;
}

bool CookieJar::shadows_secure_cookie(const Cookie& incoming) const {
    return std::any_of(cookies_.begin(), cookies_.end(), [&](const Cookie& stored) {
        return stored.secure && stored.name == incoming.name &&
               (domain_matches(stored.domain, incoming.domain) || domain_matches(incoming.domain, stored.domain)) &&
               path_matches(incoming.path, stored.path);
    });
}

namespace {
// RFC 6265 §5.3 step 11's ordering: the least-recently-used cookie, with
// creation time breaking a tie so eviction is deterministic under test (two
// cookies stored at the same `now` are otherwise indistinguishable).
bool less_recently_used(const Cookie& a, const Cookie& b) {
    if (a.last_access != b.last_access) return a.last_access < b.last_access;
    return a.created < b.created;
}
}  // namespace

size_t CookieJar::evict_for(std::string_view incoming_domain, CookieTime now) {
    const auto same_domain = [&](const Cookie& cookie) {
        return Utils::equals_ignore_case(cookie.domain, incoming_domain);
    };
    const size_t in_domain = static_cast<size_t>(std::count_if(cookies_.begin(), cookies_.end(), same_domain));
    if (in_domain < kMaxPerDomain && cookies_.size() < kMaxTotal) {
        return 0;  // room for one more on both counts: nothing to do
    }

    // Step 11's first pass: expired cookies are evicted before any live one.
    size_t dropped = purge_expired(now);

    // Per-domain cap, then the global one. Each loop leaves room for the
    // incoming cookie, hence `>=` rather than `>`.
    while (static_cast<size_t>(std::count_if(cookies_.begin(), cookies_.end(), same_domain)) >= kMaxPerDomain) {
        auto victim = cookies_.end();
        for (auto it = cookies_.begin(); it != cookies_.end(); ++it) {
            if (!same_domain(*it)) continue;
            if (victim == cookies_.end() || less_recently_used(*it, *victim)) victim = it;
        }
        if (victim == cookies_.end()) break;
        cookies_.erase(victim);
        ++dropped;
    }
    while (cookies_.size() >= kMaxTotal) {
        auto victim = std::min_element(cookies_.begin(), cookies_.end(), less_recently_used);
        if (victim == cookies_.end()) break;
        cookies_.erase(victim);
        ++dropped;
    }
    return dropped;
}

size_t CookieJar::trim_to_limits(CookieTime now) {
    size_t dropped = 0;
    if (cookies_.size() > kMaxTotal) {
        dropped += purge_expired(now);
    }
    // Per-domain first: a jar can be under the total cap while one domain is far
    // over its own.
    std::vector<std::string> domains;
    for (const auto& cookie : cookies_) {
        if (std::find(domains.begin(), domains.end(), cookie.domain) == domains.end()) {
            domains.push_back(cookie.domain);
        }
    }
    for (const std::string& domain : domains) {
        const auto in_domain = [&](const Cookie& cookie) { return cookie.domain == domain; };
        while (static_cast<size_t>(std::count_if(cookies_.begin(), cookies_.end(), in_domain)) > kMaxPerDomain) {
            auto victim = cookies_.end();
            for (auto it = cookies_.begin(); it != cookies_.end(); ++it) {
                if (!in_domain(*it)) continue;
                if (victim == cookies_.end() || less_recently_used(*it, *victim)) victim = it;
            }
            if (victim == cookies_.end()) break;
            cookies_.erase(victim);
            ++dropped;
        }
    }
    while (cookies_.size() > kMaxTotal) {
        auto victim = std::min_element(cookies_.begin(), cookies_.end(), less_recently_used);
        if (victim == cookies_.end()) break;
        cookies_.erase(victim);
        ++dropped;
    }
    return dropped;
}

size_t CookieJar::store_from_response(std::string_view request_url, const HttpHeaders& headers, CookieTime now,
                                      const CookieRequestContext& context) {
    size_t accepted = 0;
    for (std::string_view value : headers.get_all("Set-Cookie")) {
        if (store(request_url, value, now, Source::Http, context)) {
            ++accepted;
        }
    }
    return accepted;
}

std::vector<Cookie> CookieJar::cookies_for(std::string_view request_url, CookieTime now,
                                           const CookieRequestContext& context) {
    auto request = parse_absolute_url(request_url);
    if (!request) {
        return {};
    }
    const std::string path = cookie_path_of_url(request_url);
    const bool secure_transport = scheme_is_secure(request->scheme);

    std::vector<Cookie> matched;
    for (auto& cookie : cookies_) {
        if (cookie.is_expired(now)) continue;
        // HttpOnly exists precisely so an XSS payload cannot read the session
        // cookie, so this filter is the whole point of the flag.
        if (cookie.http_only && context.script_access) continue;
        if (!same_site_allows(cookie, request->host, context)) continue;
        // A host-only cookie goes back to exactly the host that set it; anything
        // else may also travel to subdomains.
        if (cookie.host_only) {
            if (!Utils::equals_ignore_case(request->host, cookie.domain)) continue;
        } else if (!domain_matches(request->host, cookie.domain)) {
            continue;
        }
        if (!path_matches(path, cookie.path)) continue;
        if (cookie.secure && !secure_transport) continue;
        // §5.3: retrieval is what makes a cookie "recently used", and that is the
        // only thing last_access feeds (story 9.0.3.2).
        cookie.last_access = now;
        matched.push_back(cookie);
    }

    // §5.4 step 2: longer paths first; equal paths ordered by creation time.
    std::stable_sort(matched.begin(), matched.end(), [](const Cookie& a, const Cookie& b) {
        if (a.path.size() != b.path.size()) {
            return a.path.size() > b.path.size();
        }
        return a.created < b.created;
    });
    return matched;
}

std::string CookieJar::cookie_header_for(std::string_view request_url, CookieTime now,
                                         const CookieRequestContext& context) {
    std::string header;
    for (const auto& cookie : cookies_for(request_url, now, context)) {
        if (!header.empty()) {
            header += "; ";
        }
        header += cookie.name;
        header += '=';
        header += cookie.value;
    }
    return header;
}

std::string CookieJar::script_visible_cookies(std::string_view document_url, CookieTime now) {
    CookieRequestContext context;
    context.script_access = true;
    // JS reads its own document's cookies, so the initiator is the document
    // itself: always same-site, never a cross-site read.
    if (auto parts = parse_absolute_url(document_url)) {
        context.initiator_host = parts->host;
    }
    return cookie_header_for(document_url, now, context);
}

size_t CookieJar::purge_expired(CookieTime now) {
    const size_t before = cookies_.size();
    cookies_.erase(
        std::remove_if(cookies_.begin(), cookies_.end(), [&](const Cookie& cookie) { return cookie.is_expired(now); }),
        cookies_.end());
    return before - cookies_.size();
}

// --- persistence (story 8.1.4) ----------------------------------------------

namespace {
// A version tag so a format change is detected rather than misparsed. Bumping
// it discards the old file: pre-alpha, the correct format wins over preserving
// saved sessions, and the CHANGELOG says so.
//
// v2 (story 9.0.3.2) added the last-access column. Without it, LRU eviction
// silently degraded to creation order after every restart — the jar would
// sacrifice a cookie you use constantly in favor of one you never touch.
constexpr std::string_view kFileHeader = "HBCOOKIES\t2";
// Columns per record. Bump alongside kFileHeader whenever this changes.
constexpr size_t kFieldCount = 11;

long long to_epoch_seconds(CookieTime time) {
    return std::chrono::duration_cast<std::chrono::seconds>(time.time_since_epoch()).count();
}

CookieTime from_epoch_seconds(long long seconds) {
    return CookieTime{} + std::chrono::seconds{seconds};
}

// The TSV format cannot represent a field containing a tab or newline. Since
// story 9.0.3.3, parse_set_cookie rejects those bytes outright and load_from
// cannot produce them (it splits on exactly those characters), so nothing should
// ever fail this check — it stays as a guard on the serialization boundary,
// where the cost of being wrong is a corrupt cookie file rather than one lost
// cookie. Reaching it means a parse bug, hence the warning.
bool is_serializable(const Cookie& cookie) {
    for (const std::string* field : {&cookie.name, &cookie.value, &cookie.domain, &cookie.path}) {
        if (field->find_first_of("\t\r\n") != std::string::npos) return false;
    }
    return true;
}

std::vector<std::string> split_tabs(const std::string& line) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        const size_t tab = line.find('\t', start);
        if (tab == std::string::npos) {
            parts.push_back(line.substr(start));
            return parts;
        }
        parts.push_back(line.substr(start, tab - start));
        start = tab + 1;
    }
}
}  // namespace

std::filesystem::path CookieJar::default_path() {
    return Utils::profile_path("cookies.tsv", "HB_COOKIES_FILE");
}

size_t CookieJar::save_to(const std::filesystem::path& path, CookieTime now) const {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        HB_LOG_WARN("[cookies] could not write " << Utils::path_to_utf8(path));
        return 0;
    }
    file << kFileHeader << '\n';

    size_t written = 0;
    for (const auto& cookie : cookies_) {
        // Session cookies die with the process by definition.
        if (cookie.is_session()) continue;
        // No point writing a corpse: load_from would drop it anyway, and it
        // would otherwise sit in the file until the next clean shutdown.
        if (cookie.is_expired(now)) continue;
        if (!is_serializable(cookie)) {
            HB_LOG_WARN("[cookies] unserializable cookie reached the jar: " << cookie.name);
            continue;
        }
        file << cookie.name << '\t' << cookie.value << '\t' << cookie.domain << '\t' << cookie.path << '\t'
             << to_epoch_seconds(*cookie.expires) << '\t' << to_epoch_seconds(cookie.created) << '\t'
             << (cookie.host_only ? 1 : 0) << '\t' << (cookie.secure ? 1 : 0) << '\t' << (cookie.http_only ? 1 : 0)
             << '\t' << static_cast<int>(cookie.same_site) << '\t' << to_epoch_seconds(cookie.last_access) << '\n';
        ++written;
    }
    return written;
}

size_t CookieJar::load_from(const std::filesystem::path& path, CookieTime now) {
    cookies_.clear();
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return 0;  // First run: no file yet is entirely normal.
    }

    std::string line;
    if (!std::getline(file, line)) {
        return 0;
    }
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line != kFileHeader) {
        HB_LOG_WARN("[cookies] unrecognized cookie file format, starting empty: " << Utils::path_to_utf8(path));
        return 0;
    }

    size_t loaded = 0;
    size_t skipped = 0;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        const auto parts = split_tabs(line);
        if (parts.size() != kFieldCount) {
            ++skipped;
            continue;
        }
        const auto expires = Utils::parse_long(parts[4], Utils::NumberParseMode::Strict);
        const auto created = Utils::parse_long(parts[5], Utils::NumberParseMode::Strict);
        const auto same_site = Utils::parse_long(parts[9], Utils::NumberParseMode::Strict);
        const auto last_access = Utils::parse_long(parts[10], Utils::NumberParseMode::Strict);
        if (parts[0].empty() || !expires || !created || !same_site || !last_access || *same_site < 0 ||
            *same_site > 2) {
            ++skipped;
            continue;
        }

        Cookie cookie;
        cookie.name = parts[0];
        cookie.value = parts[1];
        cookie.domain = parts[2];
        cookie.path = parts[3];
        cookie.expires = from_epoch_seconds(*expires);
        cookie.created = from_epoch_seconds(*created);
        cookie.host_only = parts[6] == "1";
        cookie.secure = parts[7] == "1";
        cookie.http_only = parts[8] == "1";
        cookie.same_site = static_cast<SameSite>(*same_site);

        // Purge on load: a cookie that expired while the browser was closed must
        // not come back to life.
        if (cookie.is_expired(now)) continue;
        cookie.last_access = from_epoch_seconds(*last_access);
        cookies_.push_back(std::move(cookie));
        ++loaded;
    }

    if (skipped > 0) {
        HB_LOG_WARN("[cookies] skipped " << skipped << " malformed line(s) in " << Utils::path_to_utf8(path));
    }
    // The file is as untrusted as the network that filled it — an oversized jar
    // on disk must not become an oversized jar in memory (§6.1, story 9.0.3.2).
    if (const size_t dropped = trim_to_limits(now); dropped > 0) {
        HB_LOG_WARN("[cookies] dropped " << dropped << " cookie(s) over the storage limits on load");
        loaded -= std::min(loaded, dropped);
    }
    return loaded;
}

}  // namespace Hummingbird::Core
