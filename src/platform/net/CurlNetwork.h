#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "core/platform_api/INetwork.h"
#include "platform/net/NetworkThreadPool.h"

namespace Hummingbird::Platform {

class CurlNetwork : public INetwork {
public:
    CurlNetwork();
    ~CurlNetwork() override;

    void get(const std::string& url, std::function<void(NetworkResponse)> callback,
             const NetworkRequestOptions& options = {}) override;
    void post(const std::string& url, std::string_view body, std::function<void(NetworkResponse)> callback,
              const NetworkRequestOptions& options = {}) override;
    void request(const std::string& url, std::string_view method, std::string_view body,
                 std::function<void(NetworkResponse)> callback, const NetworkRequestOptions& options = {}) override;

    void shutdown() override;

    static constexpr const char* accept_encoding() { return kAcceptEncoding; }

    // The raw "Name: value" lines handed to libcurl, which writes each one onto
    // the wire verbatim. A field whose name is not a token or whose value
    // carries CR, LF or NUL is dropped here: the engine refuses them earlier,
    // and this is the last point before a stray line break becomes a smuggled
    // header. `content_type` is the transport's own field and is emitted only
    // when the caller's headers do not already name one, so a fetch() that
    // set Content-Type does not go out with two.
    static std::vector<std::string> request_header_lines(std::string_view content_type,
                                                         const Core::HttpHeaders& headers);

    // The URL handed to libcurl for |url|: without its fragment (HTTP never
    // sends one, and libcurl refuses the whole URL over a space in it; the
    // engine leaves fragments as the page wrote them, T-URL-FRAGMENT-ENCODE-1)
    // and without credentials (a backstop: ResourceLoader strips them first,
    // and libcurl would turn them into Basic auth).
    static std::string transport_url(std::string_view url);

    bool ok() const { return m_initialized.load(std::memory_order_relaxed); }

private:
    std::atomic<bool> m_initialized{false};
    Hummingbird::Platform::NetworkThreadPool thread_pool_;

    // libcurl global lifetime management (process-wide)
    static std::atomic<int> s_instances;
    static std::mutex s_global_mutex;

    static constexpr const char* kAcceptEncoding = "";
};

}  // namespace Hummingbird::Platform
