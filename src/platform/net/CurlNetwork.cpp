#include "platform/net/CurlNetwork.h"

#include <curl/curl.h>
#include <stddef.h>

#include <functional>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

#include "core/net/Cors.h"
#include "core/utils/Log.h"
#include "core/utils/Url.h"
#include "platform/net/CurlTlsConfig.h"
#include "platform/net/NetworkRequestUtils.h"

namespace Hummingbird::Platform {

std::atomic<int> CurlNetwork::s_instances{0};
std::mutex CurlNetwork::s_global_mutex;

namespace {
struct CurlResponseMeta {
    long status = 0;
    long ssl_verify_result = 0;
    std::string effective_url;
    std::string content_type;
};

size_t write_callback(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* out = static_cast<std::string*>(userdata);
    out->append(ptr, size * nmemb);
    return size * nmemb;
}

// curl delivers one header line per call, including the status line and the
// blank separator; HttpHeaders::add_raw_line skips both.
size_t header_callback(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* headers = static_cast<Core::HttpHeaders*>(userdata);
    const size_t bytes = size * nmemb;
    headers->add_raw_line(std::string_view(ptr, bytes));
    return bytes;
}

// Fallbacks used when the caller names no deadline. The engine normally does
// (ResourceLoader owns the whole-request budget, story 9.1.3), so these are a
// backstop for a direct INetwork user rather than the real policy.
constexpr long kDefaultConnectTimeoutMs = 5000;
constexpr long kDefaultTotalTimeoutMs = 15000;

// Lets a transfer in progress be abandoned when the browser is closing.
//
// curl calls this periodically; returning non-zero aborts with
// CURLE_ABORTED_BY_CALLBACK. Without it a transfer is uninterruptible once
// started, and since `NetworkThreadPool::shutdown` JOINS its workers, closing
// the browser blocked until the slowest request hit its own timeout — up to the
// full 15s request budget. Observed on a page whose nine webfonts were pointed
// at an unreachable host: the window hung, then every request reported at once
// as the deadlines expired together, and only then did the process exit.
int abort_when_stopping(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    const auto* stopping = static_cast<const std::atomic<bool>*>(clientp);
    return (stopping && stopping->load(std::memory_order_relaxed)) ? 1 : 0;
}

void apply_common_curl_options(CURL* curl, const std::string& url, std::string& body_buffer,
                               Core::HttpHeaders& header_buffer, const NetworkRequestOptions& options,
                               const std::atomic<bool>* stopping) {
    // ResourceLoader strips credentials from every URL it sends; this is the
    // backstop for a direct INetwork user, since libcurl turns `user:pass@` in
    // the URL into Basic auth. Hummingbird never sends URL credentials.
    // CURLOPT_URL copies the string, so the temporary is enough.
    curl_easy_setopt(curl, CURLOPT_URL, Core::strip_url_credentials(url).c_str());
    // The ENGINE follows redirects, not curl (story 8.3.1). Letting curl do it
    // hides intermediate hops, so their Set-Cookie headers never reach the jar
    // and no per-hop cookie/method policy is possible. A 3xx is therefore
    // returned here as an ordinary response, with its Location header intact,
    // and ResourceLoader::send_request drives the chain.
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body_buffer);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, header_callback);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &header_buffer);
    // Refuse everything but http/https. libcurl's defaults include file://,
    // ftp:// and more, so without this a page could link (or a server redirect)
    // to `file://localhost/C:/…` and have the engine read local disk and render
    // it as a document. REDIR_PROTOCOLS is set as well even though the engine
    // now drives redirects itself — belt and braces, since a backend change
    // must not silently reopen this.
#if LIBCURL_VERSION_NUM >= 0x075500  // 7.85.0
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
#else
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
#endif
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, CurlNetwork::accept_encoding());
    // No User-Agent is set here: the engine attaches identity (User-Agent +
    // Sec-CH-UA) per target origin at the ResourceLoader choke point, so it can
    // vary by the site's chosen IdentityMode. A "User-Agent:" header in the
    // request list overrides curl's built-in default.
    // Deadlines come from the caller so the engine can spend ONE budget across a
    // whole redirect chain (story 9.1.3). Before that these were hardcoded here,
    // and since the engine drives the redirect loop each hop is a separate call,
    // so a 20-hop chain could run 20x this limit before anything gave up.
    const long connect_ms = options.connect_timeout_ms > 0 ? options.connect_timeout_ms : kDefaultConnectTimeoutMs;
    const long total_ms = options.total_timeout_ms > 0 ? options.total_timeout_ms : kDefaultTotalTimeoutMs;
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, connect_ms);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, total_ms);

    // A deadline bounds how long a request may take; this bounds how long a
    // SHUTDOWN may take. They are different problems and both are needed: the
    // deadline still has to be generous enough for a slow page to load.
    if (stopping) {
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, abort_when_stopping);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, stopping);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    }
}

// A deadline that expired is not the same failure as a host that will not
// resolve, and the difference is visible: the error page says so, and from
// 9.1.1 a fetch promise rejects with a timeout-shaped reason.
NetworkError classify_curl_error(CURLcode res) {
    if (is_tls_verification_error(res)) return NetworkError::TlsVerificationFailed;
    if (res == CURLE_OPERATION_TIMEDOUT) return NetworkError::Timeout;
    return NetworkError::CurlError;
}

// Reports a transfer that did not complete.
//
// Shared by the GET and POST paths, which previously carried the same log line
// twice and would have needed the shutdown case added to each.
//
// A transfer abandoned because the browser is closing is NOT a failure and must
// not read as one: every in-flight request aborts at once during shutdown, so
// warning here turned an ordinary close into a wall of alarming output about
// requests nobody was waiting for any more.
void log_transfer_failure(std::string_view url, CURLcode res, const CurlResponseMeta& meta, size_t bytes) {
    if (res == CURLE_ABORTED_BY_CALLBACK) {
        HB_LOG_DEBUG("[network] request abandoned at shutdown: " << url);
        return;
    }
    HB_LOG_WARN("[network] curl failed: url=" << url << " code=" << res << " err=" << curl_easy_strerror(res)
                                              << " status=" << meta.status << " ssl_verify=" << meta.ssl_verify_result
                                              << " effective=" << meta.effective_url
                                              << " content_type=" << meta.content_type << " bytes=" << bytes);
}

bool is_writable_field(std::string_view name, std::string_view value) {
    return Core::Cors::is_http_token(name) && Core::Cors::is_valid_header_value(value);
}

// On an HTTP error, dump what the server actually said: its response headers
// (a rate limiter's `Retry-After`, a `Server`/`X-*` diagnostic) and a preview of
// the body. At DEBUG, because response headers can include `Set-Cookie` values
// and this is noisy — it is a debugging aid, not release console output. The
// one-line "http error: status=..." above it stays at WARN.
void log_http_error_details(std::string_view url, const Core::HttpHeaders& headers, std::string_view body) {
    for (const auto& field : headers.fields()) {
        HB_LOG_DEBUG("[network]   <- " << field.name << ": " << field.value);
    }
    constexpr size_t kPreview = 300;
    std::string_view preview = body.substr(0, kPreview);
    HB_LOG_DEBUG("[network]   <- body(" << body.size() << "B): " << preview << (body.size() > kPreview ? "..." : ""));
    (void)url;
}

CurlResponseMeta collect_response_meta(CURL* curl) {
    CurlResponseMeta meta{};
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &meta.status);
    curl_easy_getinfo(curl, CURLINFO_SSL_VERIFYRESULT, &meta.ssl_verify_result);

    char* content_type_ptr = nullptr;
    curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &content_type_ptr);
    if (content_type_ptr) {
        meta.content_type = content_type_ptr;
    }

    char* effective = nullptr;
    curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &effective);
    if (effective) {
        meta.effective_url = effective;
    }
    return meta;
}
}  // namespace

std::vector<std::string> CurlNetwork::request_header_lines(std::string_view content_type,
                                                           const Core::HttpHeaders& headers) {
    std::vector<std::string> lines;
    if (!content_type.empty() && !headers.contains("Content-Type")) {
        if (is_writable_field("Content-Type", content_type)) {
            lines.push_back("Content-Type: " + std::string(content_type));
        } else {
            HB_LOG_WARN("[network] dropping malformed Content-Type");
        }
    }
    for (const auto& field : headers.fields()) {
        if (!is_writable_field(field.name, field.value)) {
            HB_LOG_WARN("[network] dropping malformed request header field");
            continue;
        }
        lines.push_back(field.name + ": " + field.value);
    }
    return lines;
}

CurlNetwork::CurlNetwork() {
    // Ensure curl_global_init is done once.
    {
        std::lock_guard<std::mutex> lg(s_global_mutex);
        const int n = ++s_instances;
        if (n == 1) {
            if (curl_global_init(CURL_GLOBAL_DEFAULT) != 0) {
                // Roll back instance count on failure.
                --s_instances;
                m_initialized.store(false, std::memory_order_relaxed);
                return;
            }
        }
    }

    m_initialized.store(true, std::memory_order_relaxed);
}

CurlNetwork::~CurlNetwork() {
    shutdown();

    if (m_initialized.load(std::memory_order_relaxed)) {
        std::lock_guard<std::mutex> lg(s_global_mutex);
        const int n = --s_instances;
        if (n == 0) curl_global_cleanup();
    }
}

void CurlNetwork::shutdown() {
    thread_pool_.shutdown();
}

void CurlNetwork::get(const std::string& url, std::function<void(NetworkResponse)> callback,
                      const NetworkRequestOptions& options) {
    request(url, "GET", {}, std::move(callback), options);
}

void CurlNetwork::post(const std::string& url, std::string_view body, std::function<void(NetworkResponse)> callback,
                       const NetworkRequestOptions& options) {
    request(url, "POST", body, std::move(callback), options);
}

void CurlNetwork::request(const std::string& url, std::string_view method, std::string_view body,
                          std::function<void(NetworkResponse)> callback, const NetworkRequestOptions& options) {
    if (!ok()) {
        if (callback) callback(Hummingbird::Platform::make_response(url));
        return;
    }
    if (Hummingbird::Platform::respond_if_stopping(thread_pool_.stopping(), callback, url)) return;
    // CURLOPT_CUSTOMREQUEST is written onto the request line verbatim, so a
    // method that is not a token could carry a whole second request.
    if (!Core::Cors::is_http_token(method)) {
        HB_LOG_WARN("[network] refusing request with a malformed method: url=" << url);
        NetworkResponse refused = Hummingbird::Platform::make_response(url);
        refused.error = NetworkError::CurlError;
        if (callback) callback(std::move(refused));
        return;
    }

    auto cb = std::move(callback);
    const std::string method_copy(method);
    const std::string request_body(body);
    const bool allow_insecure = options.allow_insecure;
    const std::string content_type =
        options.content_type.empty() && method == "POST" ? "application/x-www-form-urlencoded" : options.content_type;
    Core::HttpHeaders request_headers = options.headers;
    const NetworkRequestOptions call_options = options;
    thread_pool_.submit([url, method_copy, request_body, cb = std::move(cb), this, allow_insecure, content_type,
                         call_options, request_headers = std::move(request_headers)]() mutable {
        if (Hummingbird::Platform::respond_if_stopping(thread_pool_.stopping(), cb, url)) return;
        std::string response_body;
        NetworkResponse response = Hummingbird::Platform::make_response(url);
        CURL* curl = curl_easy_init();
        if (!curl) {
            HB_LOG_WARN("[network] curl init failed: url=" << url);
            if (cb) cb(std::move(response));
            return;
        }

        apply_common_curl_options(curl, url, response_body, response.headers, call_options,
                                  thread_pool_.stopping_flag());
        if (method_copy == "HEAD") {
            curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
        } else if (method_copy == "POST") {
            // CURLOPT_POST is required even for an empty body; otherwise curl
            // silently issues GET, which is the bug this port exists to prevent.
            curl_easy_setopt(curl, CURLOPT_POST, 1L);
        }
        if (!request_body.empty() || method_copy == "POST") {
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request_body.c_str());
            curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(request_body.size()));
        }
        if (method_copy != "GET" && method_copy != "POST" && method_copy != "HEAD") {
            curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method_copy.c_str());
        } else if (method_copy == "GET" && !request_body.empty()) {
            // CURLOPT_POSTFIELDS changes curl's inferred verb to POST. Restore
            // the caller's explicit method after installing the request body.
            curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "GET");
        }

        struct curl_slist* headers = nullptr;
        for (const std::string& line : request_header_lines(content_type, request_headers)) {
            headers = curl_slist_append(headers, line.c_str());
        }
        if (headers) {
            curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        }

        Hummingbird::Platform::apply_tls_options(curl, allow_insecure);

        CURLcode res = curl_easy_perform(curl);
        CurlResponseMeta meta = collect_response_meta(curl);
        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);

        if (res != CURLE_OK) {
            response.error = classify_curl_error(res);
            log_transfer_failure(url, res, meta, response_body.size());
        } else if (meta.status >= 400) {
            HB_LOG_WARN("[network] http error: url=" << url << " status=" << meta.status << " effective="
                                                     << meta.effective_url << " content_type=" << meta.content_type
                                                     << " bytes=" << response_body.size());
            log_http_error_details(url, response.headers, response_body);
        }

        if (res == CURLE_OK || !response_body.empty()) {
            response.body = std::move(response_body);
            response.status = meta.status;
            response.effective_url = std::move(meta.effective_url);
        }
        if (cb) cb(std::move(response));
    });
}

}  // namespace Hummingbird::Platform
