#include "core/net/FetchMetadata.h"

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include "core/net/Cookie.h"
#include "core/net/Origin.h"
#include "core/utils/Log.h"
#include "core/utils/PathEncoding.h"

namespace Hummingbird::Core {

namespace {

bool is_ascii_alpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool is_ascii_alnum(char c) {
    return is_ascii_alpha(c) || (c >= '0' && c <= '9');
}

std::string_view trim(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
    return text;
}

// `*`, or 1-8 letter primary subtag followed by 1-8 alphanumeric subtags
// (RFC 4647 §2.1 language-range, which is what Accept-Language carries).
bool is_language_range(std::string_view tag) {
    if (tag == "*") return true;
    bool first = true;
    while (true) {
        const size_t dash = tag.find('-');
        const std::string_view subtag = tag.substr(0, dash);
        if (subtag.empty() || subtag.size() > 8) return false;
        for (char c : subtag) {
            if (first ? !is_ascii_alpha(c) : !is_ascii_alnum(c)) return false;
        }
        if (dash == std::string_view::npos) return true;
        tag.remove_prefix(dash + 1);
        first = false;
    }
}

std::optional<std::vector<std::string_view>> parse_language_setting(std::string_view setting) {
    std::vector<std::string_view> tags;
    while (true) {
        const size_t comma = setting.find(',');
        const std::string_view tag = trim(setting.substr(0, comma));
        if (!is_language_range(tag)) return std::nullopt;
        if (std::find(tags.begin(), tags.end(), tag) == tags.end()) tags.push_back(tag);
        if (comma == std::string_view::npos) break;
        setting.remove_prefix(comma + 1);
    }
    return tags;
}

bool is_loopback_host(std::string_view host) {
    if (host == "localhost" || host == "[::1]" || host == "::1") return true;
    constexpr std::string_view kLocalhostSuffix = ".localhost";
    if (host.size() > kLocalhostSuffix.size() &&
        host.substr(host.size() - kLocalhostSuffix.size()) == kLocalhostSuffix) {
        return true;
    }
    // 127.0.0.0/8: four dotted decimal parts, the first being 127.
    if (host.rfind("127.", 0) != 0) return false;
    int dots = 0;
    for (char c : host) {
        if (c == '.') {
            ++dots;
        } else if (c < '0' || c > '9') {
            return false;
        }
    }
    return dots == 3 && host.back() != '.';
}

}  // namespace

std::string_view default_accept(RequestDestination destination) {
    switch (destination) {
        case RequestDestination::Document:
            return "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8";
        case RequestDestination::Stylesheet:
            return "text/css,*/*;q=0.1";
        case RequestDestination::Image:
            return "image/png,image/svg+xml,image/*;q=0.8,*/*;q=0.5";
        case RequestDestination::Font:
        case RequestDestination::Script:
        case RequestDestination::Fetch:
        case RequestDestination::Count:
            break;
    }
    return "*/*";
}

std::string_view sec_fetch_dest(RequestDestination destination) {
    switch (destination) {
        case RequestDestination::Document:
            return "document";
        case RequestDestination::Stylesheet:
            return "style";
        case RequestDestination::Image:
            return "image";
        case RequestDestination::Font:
            return "font";
        case RequestDestination::Script:
            return "script";
        case RequestDestination::Fetch:
        case RequestDestination::Count:
            break;
    }
    return "empty";
}

std::string_view sec_fetch_mode(RequestDestination destination) {
    switch (destination) {
        case RequestDestination::Document:
            return "navigate";
        case RequestDestination::Fetch:
            return "cors";
        case RequestDestination::Stylesheet:
        case RequestDestination::Image:
        case RequestDestination::Font:
        case RequestDestination::Script:
        case RequestDestination::Count:
            break;
    }
    return "no-cors";
}

std::string_view to_string(FetchSite site) {
    switch (site) {
        case FetchSite::SameOrigin:
            return "same-origin";
        case FetchSite::SameSite:
            return "same-site";
        case FetchSite::CrossSite:
            return "cross-site";
        case FetchSite::None:
            break;
    }
    return "none";
}

FetchSite fetch_site_for_hop(std::string_view initiator_url, std::string_view target_url) {
    if (initiator_url.empty() || initiator_url.rfind("about:", 0) == 0) {
        return FetchSite::None;
    }
    const auto initiator = Origin::parse(initiator_url);
    const auto target = Origin::parse(target_url);
    if (!initiator || !target) {
        return FetchSite::CrossSite;
    }
    if (*initiator == *target) {
        return FetchSite::SameOrigin;
    }
    if (initiator->scheme() == target->scheme() && is_same_site(target->host(), initiator->host())) {
        return FetchSite::SameSite;
    }
    return FetchSite::CrossSite;
}

FetchSite widen_fetch_site(FetchSite chain_so_far, FetchSite hop) {
    if (chain_so_far == FetchSite::None || hop == FetchSite::None) {
        return FetchSite::None;
    }
    return std::max(chain_so_far, hop);
}

bool is_potentially_trustworthy_url(std::string_view url) {
    const auto origin = Origin::parse(url);
    if (!origin) return false;
    if (origin->scheme() == "https") return true;
    return is_loopback_host(origin->host());
}

std::string accept_language_from_setting(std::string_view setting) {
    auto tags = parse_language_setting(setting);
    if (!tags) {
        tags = parse_language_setting(kDefaultAcceptLanguageSetting);
    }
    std::string value;
    int tenths = 10;
    for (std::string_view tag : *tags) {
        if (!value.empty()) value += ",";
        value += tag;
        if (tenths < 10) {
            value += ";q=0.";
            value += static_cast<char>('0' + tenths);
        }
        // Ten tags reach q=0.1; anything after shares it rather than reach q=0,
        // which means "not acceptable".
        if (tenths > 1) --tenths;
    }
    return value;
}

const std::string& default_accept_language() {
    static const std::string value = [] {
        const std::string setting = Utils::environment_variable("HB_ACCEPT_LANGUAGE");
        if (!setting.empty() && !parse_language_setting(setting)) {
            HB_LOG_WARN("[network] HB_ACCEPT_LANGUAGE is not a list of language tags; using '"
                        << kDefaultAcceptLanguageSetting << "'");
        }
        // An empty setting is malformed too, so unset falls through to the default.
        return accept_language_from_setting(setting);
    }();
    return value;
}

void apply_request_metadata(HttpHeaders& headers, const RequestMetadata& metadata) {
    if (!headers.contains("Accept")) {
        headers.set("Accept", default_accept(metadata.destination));
    }
    if (!metadata.accept_language.empty() && !headers.contains("Accept-Language")) {
        headers.set("Accept-Language", metadata.accept_language);
    }

    if (!is_potentially_trustworthy_url(metadata.url)) {
        for (const char* name : {"Sec-Fetch-Dest", "Sec-Fetch-Mode", "Sec-Fetch-Site", "Sec-Fetch-User"}) {
            headers.remove(name);
        }
        return;
    }
    headers.set("Sec-Fetch-Dest", sec_fetch_dest(metadata.destination));
    headers.set("Sec-Fetch-Mode", sec_fetch_mode(metadata.destination));
    headers.set("Sec-Fetch-Site", to_string(metadata.site));
    if (metadata.destination == RequestDestination::Document && metadata.user_activated) {
        headers.set("Sec-Fetch-User", "?1");
    } else {
        headers.remove("Sec-Fetch-User");
    }
}

}  // namespace Hummingbird::Core
