#include "core/net/HttpCache.h"

#include <algorithm>

#include "core/utils/Log.h"
#include "core/utils/StringUtils.h"

namespace Hummingbird::Core {

namespace {

// Headers a 304 must not carry over onto the stored response. RFC 9111 §4.3.4
// says a 304's headers update the stored ones, but these describe the 304
// itself — copying its `Content-Length: 0` onto a revived 200 would claim the
// body we are about to serve is empty.
bool is_hop_or_body_header(std::string_view name) {
    const std::string lower = Utils::to_lower(name);
    return lower == "content-length" || lower == "transfer-encoding" || lower == "connection" ||
           lower == "keep-alive" || lower == "trailer" || lower == "upgrade";
}

}  // namespace

size_t HttpCache::Entry::footprint() const {
    size_t total = body.size() + url.size() + method.size() + etag.size() + last_modified.size();
    for (const auto& field : headers.fields()) {
        total += field.name.size() + field.value.size();
    }
    for (const auto& name : vary_names) {
        total += name.size();
    }
    for (const auto& value : vary_values) {
        total += value.size();
    }
    return total;
}

std::chrono::seconds HttpCache::Entry::current_age(CacheTime now) const {
    auto resident = std::chrono::seconds(0);
    if (now > received_at) {
        resident = std::chrono::duration_cast<std::chrono::seconds>(now - received_at);
    }
    return initial_age + resident;
}

bool HttpCache::Entry::is_fresh(CacheTime now) const {
    if (always_revalidate) return false;
    return current_age(now) < lifetime;
}

bool HttpCache::Entry::matches(const HttpHeaders& request_headers, CredentialsClass request_credentials) const {
    // A response fetched with a session is never handed to a request without one,
    // nor the reverse. This is the rule story 9.3.2 was asked to decide: the cache
    // is per-profile, so this is not about separating users — it is about not
    // letting an anonymous request read a personalized answer that happens to be
    // sitting in memory.
    if (credentials != request_credentials) return false;

    const auto values = selecting_header_values(vary_names, request_headers);
    return values == vary_values;
}

HttpCache::Entry* HttpCache::find(std::string_view method, std::string_view url, const HttpHeaders& request_headers,
                                  CredentialsClass request_credentials) {
    for (auto& entry : entries_) {
        if (entry.url != url || !Utils::equals_ignore_case(entry.method, method)) continue;
        if (!entry.matches(request_headers, request_credentials)) continue;
        return &entry;
    }
    return nullptr;
}

HttpCache::Lookup HttpCache::lookup(std::string_view method, std::string_view url, const HttpHeaders& request_headers,
                                    CacheTime now) {
    std::lock_guard<std::mutex> lg(mutex_);
    Entry* entry = find(method, url, request_headers, credentials_class(request_headers));
    if (!entry) {
        ++stats_.misses;
        return {};
    }

    entry->last_access = now;

    Lookup result;
    result.etag = entry->etag;
    result.last_modified = entry->last_modified;
    result.age = entry->current_age(now);

    if (!entry->is_fresh(now)) {
        // Stale with no way to ask "is it still good?" is the one case where the
        // entry is worthless: an unconditional refetch would replace it anyway,
        // and keeping it around only costs memory.
        if (entry->etag.empty() && entry->last_modified.empty()) {
            bytes_ -= entry->footprint();
            entries_.erase(entries_.begin() + (entry - entries_.data()));
            ++stats_.misses;
            return {};
        }
        result.outcome = Outcome::MustRevalidate;
        ++stats_.revalidations;
        return result;
    }

    result.outcome = Outcome::Fresh;
    result.status = entry->status;
    result.headers = entry->headers;
    result.body = entry->body;
    ++stats_.hits;
    return result;
}

Storability HttpCache::store(std::string_view method, std::string_view url, long status,
                             const HttpHeaders& request_headers, const HttpHeaders& response_headers, std::string body,
                             CacheTime now) {
    const Storability verdict = storability(method, status, request_headers, response_headers);
    if (verdict != Storability::Storable) {
        return verdict;
    }

    Entry candidate;
    candidate.method = Utils::to_upper(method);
    candidate.url = std::string(url);
    candidate.status = status;
    // Strip the headers that must never live in a cache entry (9.3.2). This is
    // what lets a response that sets a cookie be cached at all: the body is
    // reusable, the session state is not, and separating them beats refusing the
    // whole response as 9.3.1 did.
    for (const auto& field : response_headers.fields()) {
        if (is_uncacheable_response_header(field.name)) continue;
        candidate.headers.add(field.name, field.value);
    }
    candidate.body = std::move(body);
    candidate.received_at = now;
    candidate.last_access = now;

    // The secondary key, taken from the request that actually produced this
    // response — not from the next one that comes looking.
    candidate.vary_names = vary_field_names(response_headers);
    candidate.vary_values = selecting_header_values(candidate.vary_names, request_headers);
    candidate.credentials = credentials_class(request_headers);

    const Freshness freshness = compute_freshness(response_headers, now);
    candidate.lifetime = freshness.lifetime;
    candidate.initial_age = freshness.initial_age;
    candidate.always_revalidate = freshness.always_revalidate;

    const Validators validators = extract_validators(response_headers);
    candidate.etag = validators.etag;
    candidate.last_modified = validators.last_modified;

    // A response that is stale on arrival AND has no validator can never be
    // reused: it would fail every freshness check and offer nothing to
    // revalidate with. Storing it would be pure memory cost.
    if (candidate.lifetime.count() <= 0 && !validators.any()) {
        return Storability::NothingToReuse;
    }

    const size_t footprint = candidate.footprint();
    if (footprint > kMaxEntryBytes) {
        // One oversized response must not be able to flush everything else out.
        return Storability::TooLarge;
    }

    std::lock_guard<std::mutex> lg(mutex_);
    // Replace only the variant this response is for; the URL's other variants are
    // still valid answers to their own requests.
    if (Entry* existing = find(method, url, request_headers, candidate.credentials)) {
        bytes_ -= existing->footprint();
        entries_.erase(entries_.begin() + (existing - entries_.data()));
    }
    evict_variants_of(method, url);
    evict_for(footprint);
    bytes_ += footprint;
    entries_.push_back(std::move(candidate));
    ++stats_.stores;
    stats_.bytes = bytes_;
    stats_.entries = entries_.size();
    return Storability::Storable;
}

std::optional<HttpCache::Lookup> HttpCache::refresh_from_not_modified(std::string_view method, std::string_view url,
                                                                      const HttpHeaders& request_headers,
                                                                      const HttpHeaders& not_modified_headers,
                                                                      CacheTime now) {
    std::lock_guard<std::mutex> lg(mutex_);
    // The same variant the conditional request was built from, not merely "the
    // entry for this URL": a 304 confirms the copy we asked about.
    Entry* entry = find(method, url, request_headers, credentials_class(request_headers));
    if (!entry) {
        return std::nullopt;
    }

    // RFC 9111 §4.3.4: the 304's headers update the stored ones. This is how a
    // server extends a response's life ("still good, and now for another hour")
    // without resending it, so skipping it would make every later use revalidate
    // again immediately.
    //
    // The update changes the entry's footprint, so it leaves the byte total for
    // the duration and re-enters it afterwards. Without that, eviction later
    // subtracted a footprint that was never added: a grown entry wrapped the
    // unsigned total, and from then on every store evicted the whole cache.
    bytes_ -= entry->footprint();
    for (const auto& field : not_modified_headers.fields()) {
        if (is_hop_or_body_header(field.name) || is_uncacheable_response_header(field.name)) continue;
        entry->headers.set(field.name, field.value);
    }

    const Freshness freshness = compute_freshness(entry->headers, now);
    entry->received_at = now;
    entry->last_access = now;
    entry->lifetime = freshness.lifetime;
    entry->always_revalidate = freshness.always_revalidate;
    // The revalidated response was generated NOW as far as this cache is
    // concerned, so any Age the CDN reported on the 304 applies from here.
    entry->initial_age = freshness.initial_age;

    const Validators validators = extract_validators(entry->headers);
    entry->etag = validators.etag;
    entry->last_modified = validators.last_modified;
    bytes_ += entry->footprint();

    Lookup result;
    result.outcome = Outcome::Fresh;
    result.status = entry->status;
    result.headers = entry->headers;
    result.body = entry->body;
    result.etag = entry->etag;
    result.last_modified = entry->last_modified;
    result.age = entry->current_age(now);
    ++stats_.not_modified;
    return result;
}

void HttpCache::evict_variants_of(std::string_view method, std::string_view url) {
    const auto count_variants = [&] {
        size_t count = 0;
        for (const auto& entry : entries_) {
            if (entry.url == url && Utils::equals_ignore_case(entry.method, method)) ++count;
        }
        return count;
    };

    // One URL must not be able to crowd out every other through `Vary`. The
    // victim is drawn from THIS URL's variants, so a page churning one header
    // pays for it itself instead of flushing the rest of the cache.
    while (count_variants() + 1 > kMaxVariantsPerUrl) {
        auto victim = entries_.end();
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->url != url || !Utils::equals_ignore_case(it->method, method)) continue;
            if (victim == entries_.end() || it->last_access < victim->last_access) victim = it;
        }
        if (victim == entries_.end()) break;
        bytes_ -= victim->footprint();
        entries_.erase(victim);
        ++stats_.evictions;
    }
}

void HttpCache::evict_for(size_t incoming) {
    const auto least_recently_used = [](const Entry& a, const Entry& b) { return a.last_access < b.last_access; };
    while (!entries_.empty() && (bytes_ + incoming > kMaxBytes || entries_.size() + 1 > kMaxEntries)) {
        auto victim = std::min_element(entries_.begin(), entries_.end(), least_recently_used);
        bytes_ -= victim->footprint();
        entries_.erase(victim);
        ++stats_.evictions;
    }
}

HttpCache::Stats HttpCache::stats() const {
    std::lock_guard<std::mutex> lg(mutex_);
    Stats snapshot = stats_;
    snapshot.bytes = bytes_;
    snapshot.entries = entries_.size();
    return snapshot;
}

void HttpCache::clear() {
    std::lock_guard<std::mutex> lg(mutex_);
    entries_.clear();
    bytes_ = 0;
    stats_.bytes = 0;
    stats_.entries = 0;
}

}  // namespace Hummingbird::Core
