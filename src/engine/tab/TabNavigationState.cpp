#include "engine/tab/TabNavigationState.h"

#include <utility>

#include "core/utils/Url.h"

namespace Hummingbird::Engine {

SecurityState TabNavigationState::security_state_for_url(std::string_view url) {
    auto parsed = Core::parse_absolute_url(url);
    if (!parsed) return SecurityState::Unknown;
    if (parsed->scheme == "https") return SecurityState::Secure;
    if (parsed->scheme == "http") return SecurityState::InsecureHttp;
    return SecurityState::Unknown;
}

void TabNavigationState::begin_navigation(std::string normalized_url, SecurityState initial_state) {
    requested_url_ = std::move(normalized_url);
    security_state_ = initial_state;
    pending_commit_url_.reset();
}

void TabNavigationState::begin_navigation_from_input(std::string_view url) {
    std::string normalized = Core::normalize_input_url(url);
    // The TARGET's scheme, read before the move. This once read
    // `requested_url_` -- the URL being navigated AWAY from -- so leaving an
    // https page for an http one kept the padlock until the new document
    // committed.
    const SecurityState initial_state = security_state_for_url(normalized);
    begin_navigation(std::move(normalized), initial_state);
}

void TabNavigationState::update_requested_url(std::string_view effective_url) {
    if (!effective_url.empty()) {
        requested_url_ = std::string(effective_url);
    }
}

void TabNavigationState::set_pending_commit_url(std::string url) {
    pending_commit_url_ = std::move(url);
}

std::optional<std::string> TabNavigationState::consume_pending_commit_url() {
    if (!pending_commit_url_) {
        return std::nullopt;
    }
    auto url = std::move(pending_commit_url_);
    pending_commit_url_.reset();
    return url;
}

void TabNavigationState::clear_pending_commit_url() {
    pending_commit_url_.reset();
}

}  // namespace Hummingbird::Engine
