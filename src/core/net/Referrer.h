#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "core/net/HttpHeaders.h"

namespace Hummingbird::Core {

// A document's referrer policy (W3C Referrer Policy §3): how much of its URL a
// request it initiates may reveal in `Referer`.
enum class ReferrerPolicy : std::uint8_t {
    NoReferrer,
    NoReferrerWhenDowngrade,
    SameOrigin,
    Origin,
    StrictOrigin,
    OriginWhenCrossOrigin,
    StrictOriginWhenCrossOrigin,
    UnsafeUrl,
};

// What applies when a document states no policy (Referrer Policy §3, "default
// referrer policy").
inline constexpr ReferrerPolicy kDefaultReferrerPolicy = ReferrerPolicy::StrictOriginWhenCrossOrigin;

std::string_view to_string(ReferrerPolicy policy);

// One policy token ("origin", "no-referrer", ...), compared ASCII
// case-insensitively. Nullopt for anything else, including the empty string.
std::optional<ReferrerPolicy> parse_referrer_policy_token(std::string_view token);

// The policy a response's `Referrer-Policy` header(s) state (§8.1): every
// comma-separated token of every field is read in order and the LAST one that
// is a known policy wins, so a server can list a fallback first
// ("no-referrer, strict-origin-when-cross-origin") for clients that do not
// know the newer token. Nullopt when no field names a known policy — the
// caller then keeps whatever applied before.
std::optional<ReferrerPolicy> parse_referrer_policy_header(const HttpHeaders& response_headers);

// The policy a `<meta name="referrer" content="...">` states (HTML, "referrer"
// pragma): a policy token, or one of the four legacy keywords HTML still maps
// (`never`, `default`, `always`, `origin-when-crossorigin`). Nullopt for
// anything else, which leaves the document's policy unchanged.
std::optional<ReferrerPolicy> parse_meta_referrer_content(std::string_view content);

// Computes the `Referer` header value a request from the document at
// `source_url` should carry when fetching `target_url` under `policy`
// (Referrer Policy §8.3). For the default, `strict-origin-when-cross-origin`:
//
//   * same origin  -> the full source URL (minus fragment and credentials);
//   * cross origin -> the source origin only ("scheme://host[:port]/");
//   * any TLS downgrade (https source -> http target) -> no header at all;
//   * a source with no tuple origin (empty, or a non-web scheme) -> none.
//
// Returns nullopt when no `Referer` should be sent. `source_url` empty models a
// user-initiated navigation (address bar, bookmark, history), which browsers
// send with no referrer — exactly what nullopt expresses here.
//
// A full URL longer than 4096 characters is reduced to the origin (§8.3 step 6).
//
// KNOWN GAPS (T-NET-REFERRER-1): per-element `referrerpolicy` and
// `rel="noreferrer"` are not yet honored, and "downgrade" is https -> non-https
// rather than the standard's potentially-trustworthy comparison.
std::optional<std::string> compute_referrer_header(std::string_view source_url, std::string_view target_url,
                                                   ReferrerPolicy policy = kDefaultReferrerPolicy);

// The serialized origin of `source_url` ("scheme://host[:port]", no trailing
// slash), or nullopt when the source has no tuple origin.
std::optional<std::string> compute_origin_header(std::string_view source_url);

// The `Origin` header value for a non-GET/HEAD request that is NOT a CORS
// request (a form POST), initiated by the document at `source_url`: its
// serialized origin, which unlike Referer is never reduced to a path. Servers
// that reject a refererless/originless POST as CSRF (Hacker News among them)
// require it.
//
// The referrer policy still governs it (Fetch, "serializing a request
// origin"): where the policy would withhold the referrer entirely —
// `no-referrer` always, a downgrade under the `strict-*` and
// `no-referrer-when-downgrade` policies, a cross-origin target under
// `same-origin` — the value is the literal "null", so a document that asked not
// to be named is not named through the other header. Nullopt when the source
// has no tuple origin.
std::optional<std::string> compute_request_origin_header(std::string_view source_url, std::string_view target_url,
                                                         ReferrerPolicy policy);

}  // namespace Hummingbird::Core
