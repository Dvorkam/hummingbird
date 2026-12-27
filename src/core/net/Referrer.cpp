#include "core/net/Referrer.h"

#include <cstddef>

#include "core/net/Origin.h"
#include "core/utils/StringUtils.h"
#include "core/utils/Url.h"

namespace Hummingbird::Core {

namespace {

constexpr size_t kMaxReferrerLength = 4096;

std::string_view trim(std::string_view text) {
    const auto is_space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r'; };
    while (!text.empty() && is_space(text.front())) text.remove_prefix(1);
    while (!text.empty() && is_space(text.back())) text.remove_suffix(1);
    return text;
}

// Never reveal a secure page to an insecure destination.
bool is_downgrade(const Origin& source, const Origin& target) {
    return source.scheme() == "https" && target.scheme() != "https";
}

}  // namespace

std::string_view to_string(ReferrerPolicy policy) {
    switch (policy) {
        case ReferrerPolicy::NoReferrer:
            return "no-referrer";
        case ReferrerPolicy::NoReferrerWhenDowngrade:
            return "no-referrer-when-downgrade";
        case ReferrerPolicy::SameOrigin:
            return "same-origin";
        case ReferrerPolicy::Origin:
            return "origin";
        case ReferrerPolicy::StrictOrigin:
            return "strict-origin";
        case ReferrerPolicy::OriginWhenCrossOrigin:
            return "origin-when-cross-origin";
        case ReferrerPolicy::StrictOriginWhenCrossOrigin:
            return "strict-origin-when-cross-origin";
        case ReferrerPolicy::UnsafeUrl:
            break;
    }
    return "unsafe-url";
}

std::optional<ReferrerPolicy> parse_referrer_policy_token(std::string_view token) {
    for (ReferrerPolicy policy :
         {ReferrerPolicy::NoReferrer, ReferrerPolicy::NoReferrerWhenDowngrade, ReferrerPolicy::SameOrigin,
          ReferrerPolicy::Origin, ReferrerPolicy::StrictOrigin, ReferrerPolicy::OriginWhenCrossOrigin,
          ReferrerPolicy::StrictOriginWhenCrossOrigin, ReferrerPolicy::UnsafeUrl}) {
        if (Utils::equals_ignore_case(token, to_string(policy))) return policy;
    }
    return std::nullopt;
}

std::optional<ReferrerPolicy> parse_referrer_policy_header(const HttpHeaders& response_headers) {
    std::optional<ReferrerPolicy> policy;
    for (std::string_view value : response_headers.get_all("Referrer-Policy")) {
        while (true) {
            const size_t comma = value.find(',');
            if (auto parsed = parse_referrer_policy_token(trim(value.substr(0, comma)))) {
                policy = parsed;
            }
            if (comma == std::string_view::npos) break;
            value.remove_prefix(comma + 1);
        }
    }
    return policy;
}

std::optional<ReferrerPolicy> parse_meta_referrer_content(std::string_view content) {
    content = trim(content);
    if (Utils::equals_ignore_case(content, "never")) return ReferrerPolicy::NoReferrer;
    if (Utils::equals_ignore_case(content, "default")) return kDefaultReferrerPolicy;
    if (Utils::equals_ignore_case(content, "always")) return ReferrerPolicy::UnsafeUrl;
    if (Utils::equals_ignore_case(content, "origin-when-crossorigin")) return ReferrerPolicy::OriginWhenCrossOrigin;
    return parse_referrer_policy_token(content);
}

std::optional<std::string> compute_referrer_header(std::string_view source_url, std::string_view target_url,
                                                   ReferrerPolicy policy) {
    // A user-initiated navigation has no initiating document, so no referrer.
    if (source_url.empty() || policy == ReferrerPolicy::NoReferrer) {
        return std::nullopt;
    }

    auto source_origin = Origin::parse(source_url);
    auto target_origin = Origin::parse(target_url);
    // A source with no tuple origin cannot be a referrer; a non-web target is
    // not something we fetch, but guard anyway rather than leak the source.
    if (!source_origin || !target_origin) {
        return std::nullopt;
    }

    // serialize() already omits a default port.
    const std::string origin_only = source_origin->serialize() + "/";
    // The full URL, minus the fragment and any credentials (Referrer Policy:
    // "strip url for use as a referrer") — and the origin instead when it is
    // too long to be worth sending.
    std::string full_url = strip_url_credentials(url_without_fragment(source_url));
    if (full_url.size() > kMaxReferrerLength) {
        full_url = origin_only;
    }

    const bool same_origin = *source_origin == *target_origin;
    const bool downgrade = is_downgrade(*source_origin, *target_origin);

    switch (policy) {
        case ReferrerPolicy::NoReferrer:
            return std::nullopt;
        case ReferrerPolicy::Origin:
            return origin_only;
        case ReferrerPolicy::UnsafeUrl:
            return full_url;
        case ReferrerPolicy::StrictOrigin:
            if (downgrade) return std::nullopt;
            return origin_only;
        case ReferrerPolicy::StrictOriginWhenCrossOrigin:
            if (same_origin) return full_url;
            if (downgrade) return std::nullopt;
            return origin_only;
        case ReferrerPolicy::SameOrigin:
            if (same_origin) return full_url;
            return std::nullopt;
        case ReferrerPolicy::OriginWhenCrossOrigin:
            if (same_origin) return full_url;
            return origin_only;
        case ReferrerPolicy::NoReferrerWhenDowngrade:
            if (downgrade) return std::nullopt;
            return full_url;
    }
    return std::nullopt;
}

std::optional<std::string> compute_origin_header(std::string_view source_url) {
    auto origin = Origin::parse(source_url);
    if (!origin) {
        return std::nullopt;
    }
    return origin->serialize();  // no trailing slash, unlike a cross-origin Referer
}

std::optional<std::string> compute_request_origin_header(std::string_view source_url, std::string_view target_url,
                                                         ReferrerPolicy policy) {
    auto source_origin = Origin::parse(source_url);
    if (!source_origin) {
        return std::nullopt;
    }
    auto target_origin = Origin::parse(target_url);
    bool withheld = false;
    switch (policy) {
        case ReferrerPolicy::NoReferrer:
            withheld = true;
            break;
        case ReferrerPolicy::NoReferrerWhenDowngrade:
        case ReferrerPolicy::StrictOrigin:
        case ReferrerPolicy::StrictOriginWhenCrossOrigin:
            withheld = target_origin && is_downgrade(*source_origin, *target_origin);
            break;
        case ReferrerPolicy::SameOrigin:
            withheld = !target_origin || *source_origin != *target_origin;
            break;
        case ReferrerPolicy::Origin:
        case ReferrerPolicy::OriginWhenCrossOrigin:
        case ReferrerPolicy::UnsafeUrl:
            break;
    }
    return withheld ? std::string("null") : source_origin->serialize();
}

}  // namespace Hummingbird::Core
