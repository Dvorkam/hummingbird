#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "core/net/HttpHeaders.h"
#include "core/net/RequestFilter.h"

namespace Hummingbird::Core {

// The request headers that say what a request is FOR and where it came from:
// `Accept` (Fetch, "fetch" step 13), `Accept-Language` (same step) and the
// Fetch Metadata headers `Sec-Fetch-Dest/Mode/Site/User` (W3C Fetch Metadata
// Request Headers §2).
//
// These describe OUR request truthfully; none of them is an identity claim.
// A server uses them to tell a navigation from a subresource load and a
// same-site request from a cross-site one, and a client that sends none of
// them is indistinguishable from a script. Identity lives in BrowserIdentity.h
// and is not touched here.
//
// DELIBERATELY NOT SENT: `Upgrade-Insecure-Requests: 1`. That header tells the
// server we can handle the `upgrade-insecure-requests` CSP directive
// (Upgrade Insecure Requests §3.2.1), and the engine has no CSP at all — so
// sending it would be a claim about a capability we do not have
// (T-NET-UPGRADE-INSECURE-REQUESTS-1).

// Fetch's default `Accept` value for a request with this destination. A
// script-initiated fetch that set its own `Accept` keeps it; see
// `apply_request_metadata`.
std::string_view default_accept(RequestDestination destination);

// `Sec-Fetch-Dest`: the request's destination in Fetch's vocabulary. A
// script-initiated fetch has the empty destination, serialized as "empty".
std::string_view sec_fetch_dest(RequestDestination destination);

// `Sec-Fetch-Mode`: the request's mode AS THE ENGINE ACTUALLY TREATS IT.
//   Document -> navigate; Fetch -> cors (fetch()'s default mode, and what
//   ResourceLoader enforces); stylesheets, images and scripts -> no-cors (no
//   `crossorigin` attribute is honoured yet).
// Fonts say `no-cors` too, which is the truth and not the standard: CSS Fonts
// requires font loads to be CORS requests, and the loader does not apply CORS
// to them (T-NET-FONT-CORS-1). The header changes when the behaviour does.
std::string_view sec_fetch_mode(RequestDestination destination);

// The relationship between a request's initiator and its target (Fetch
// Metadata §2.3). Ordered so that a redirect chain can only move to the right:
// see `widen_fetch_site`.
enum class FetchSite : std::uint8_t {
    SameOrigin,
    SameSite,
    CrossSite,
    // The user caused the request through the browser's own UI (address bar,
    // bookmark, history, reload): there is no initiating site at all.
    None,
};

std::string_view to_string(FetchSite site);

// The relationship for ONE hop. `initiator_url` is the document that caused the
// request; empty, or one of the browser's own `about:` pages (the bookmarks
// page is UI, not a site), means the user did, which is `None`. Any other
// initiator without a tuple origin is opaque and therefore cross-site. Same
// site is schemeful: `http://a.test` and `https://a.test` are cross-site.
FetchSite fetch_site_for_hop(std::string_view initiator_url, std::string_view target_url);

// Combines the relationship accumulated over a redirect chain's earlier hops
// with this hop's (Fetch Metadata §2.3 walks the request's whole URL list): a
// chain that left the site once is cross-site for good, even if it comes back.
// `None` is decided by the first hop and is never widened.
FetchSite widen_fetch_site(FetchSite chain_so_far, FetchSite hop);

// Whether `url` is a potentially trustworthy URL (Secure Contexts §3.1) as far
// as the engine can fetch one: https, or http to a loopback host. Fetch
// Metadata headers are only ever sent to these (§2: "if r's url is not a
// potentially trustworthy URL, return").
bool is_potentially_trustworthy_url(std::string_view url);

// --- Accept-Language ---------------------------------------------------------
//
// One owner for the value. The setting is a comma-separated list of language
// tags in preference order ("cs-CZ,cs,en"); the header gives each later tag a
// lower q-value ("cs-CZ,cs;q=0.9,en;q=0.8").
//
// The default is "en", NOT the operating system's locale. The OS locale is
// what other browsers use and would serve a non-English user better, but it is
// also a fingerprinting bit the user never chose to publish, and reading it
// needs a platform adapter; until there is a visible setting for it
// (T-NET-ACCEPT-LANGUAGE-SETTING-1) the browser says the one thing that is true
// of every build. `HB_ACCEPT_LANGUAGE` overrides it.
inline constexpr std::string_view kDefaultAcceptLanguageSetting = "en";

// Builds the header value from a setting. An empty or malformed setting (a tag
// that is not `*` or RFC 5646-shaped alphanumeric subtags) yields the value for
// the default setting, so a typo cannot put arbitrary text on the wire.
std::string accept_language_from_setting(std::string_view setting);

// The header value for this process: `HB_ACCEPT_LANGUAGE` if set, else the
// default. Read once.
const std::string& default_accept_language();

// Everything `apply_request_metadata` needs to know about one hop.
struct RequestMetadata {
    RequestDestination destination = RequestDestination::Document;
    // This hop's URL.
    std::string_view url;
    // Already widened over the chain's earlier hops.
    FetchSite site = FetchSite::None;
    // A navigation started by a user gesture (or through the browser UI). Only
    // meaningful for `Document`; `Sec-Fetch-User` is never sent otherwise.
    bool user_activated = false;
    // The `Accept-Language` value; empty sends none.
    std::string_view accept_language;
};

// Writes the headers above into `headers` for one hop.
//
// `Accept` and `Accept-Language` are added only when ABSENT: both are
// CORS-safelisted request headers a page may set on its own fetch(), and the
// page's choice wins. The `Sec-Fetch-*` set is the engine's alone (`Sec-` is a
// forbidden prefix for script) and is rewritten on every hop — and REMOVED when
// the hop is not potentially trustworthy, because a redirect chain reuses the
// previous hop's headers and an https -> http redirect must not carry them over.
void apply_request_metadata(HttpHeaders& headers, const RequestMetadata& metadata);

}  // namespace Hummingbird::Core
