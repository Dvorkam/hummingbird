#include "engine/tab/TabDocumentReadyPolicy.h"

#include "core/utils/Log.h"
#include "engine/document/DocumentPipeline.h"
#include "engine/resources/ResourceLoader.h"
#include "engine/tab/TabNavigationState.h"

namespace Hummingbird::Engine {

SecurityState TabDocumentReadyPolicy::decide_security_state(const ResourceLoader& loader,
                                                            std::string_view requested_url,
                                                            NetworkError document_error) {
    if (document_error == NetworkError::TlsVerificationFailed) {
        return SecurityState::InsecureTls;
    }
    if (loader.is_insecure_allowed_for_url(requested_url)) {
        return SecurityState::InsecureTls;
    }
    return TabNavigationState::security_state_for_url(requested_url);
}

void TabDocumentReadyPolicy::log_discovered_resources(const DocumentPipeline& pipeline) {
    if (!pipeline.stylesheet_links().empty()) {
        HB_LOG_INFO("[pipeline] discovered stylesheet links: " << pipeline.stylesheet_links().size());
    }
    if (!pipeline.image_links().empty()) {
        HB_LOG_INFO("[pipeline] discovered image sources: " << pipeline.image_links().size());
    }
    if (!pipeline.background_image_links().empty()) {
        HB_LOG_INFO("[pipeline] discovered background images: " << pipeline.background_image_links().size());
    }
}

void TabDocumentReadyPolicy::request_discovered_resources(ResourceLoader& loader, const DocumentPipeline& pipeline,
                                                          std::string_view base_url) {
    loader.request_stylesheets(pipeline.stylesheet_links(), base_url);
    loader.request_images(pipeline.image_links(), base_url);
}

}  // namespace Hummingbird::Engine
