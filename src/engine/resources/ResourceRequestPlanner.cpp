#include "engine/resources/ResourceRequestPlanner.h"

#include <iterator>

#include "core/utils/Url.h"
#include "engine/resources/ResourceUrl.h"

namespace Hummingbird::Engine::ResourceRequestPlanning {

namespace {

// Document is fetched via ResourceLoader::navigate, never request_resources,
// so only its label and decode mode matter. Fonts are opaque binary blobs
// (TTF/OTF) stored raw for the font resolver's on-disk cache — no decode.
constexpr ResourceRequestOptions kResourceTypeTable[] = {
    {
        .type = ResourceType::Document,
        .type_label = "document",
        .attr_label = "href",
        .allow_fallback_network = true,
        .log_duplicates = false,
        .log_asset_load = false,
        .mark_ready_on_asset = false,
        .use_binary = false,
        .decode = ResourceDecode::None,
    },
    {
        .type = ResourceType::Stylesheet,
        .type_label = "stylesheet",
        .attr_label = "href",
        .allow_fallback_network = false,
        .log_duplicates = true,
        .log_asset_load = true,
        .mark_ready_on_asset = true,
        .use_binary = false,
        .decode = ResourceDecode::None,
    },
    {
        .type = ResourceType::Image,
        .type_label = "image",
        .attr_label = "src",
        .allow_fallback_network = true,
        .log_duplicates = false,
        .log_asset_load = false,
        .mark_ready_on_asset = false,
        .use_binary = true,
        .accepts_error_status = true,
        .decode = ResourceDecode::Image,
    },
    {
        .type = ResourceType::Font,
        .type_label = "font",
        .attr_label = "src",
        .allow_fallback_network = true,
        .log_duplicates = false,
        .log_asset_load = true,
        .mark_ready_on_asset = true,
        .use_binary = true,
        .decode = ResourceDecode::None,
    },
    {
        .type = ResourceType::Script,
        .type_label = "script",
        .attr_label = "src",
        .allow_fallback_network = false,
        .log_duplicates = true,
        .log_asset_load = true,
        .mark_ready_on_asset = true,
        .use_binary = false,
        .decode = ResourceDecode::None,
    },
};

static_assert(std::size(kResourceTypeTable) == kResourceTypeCount, "every ResourceType needs a descriptor table entry");
static_assert(
    [] {
        for (size_t i = 0; i < std::size(kResourceTypeTable); ++i) {
            if (kResourceTypeTable[i].type != static_cast<ResourceType>(i)) return false;
        }
        return true;
    }(),
    "descriptor table entries must be ordered by ResourceType value");

}  // namespace

const ResourceRequestOptions& request_options_for(ResourceType type) {
    return kResourceTypeTable[static_cast<size_t>(type)];
}

ResolvedRequestUrl resolve_request_url(std::string_view base_url, std::string_view raw_url) {
    auto resolved = resolve_resource_url(base_url, raw_url);
    return {resolved.key, resolved.resolved};
}

bool is_ok_status(long status) {
    return status >= 200 && status <= 299;
}

bool is_successful_response(const ResourceRequestOptions& options, long status, NetworkError error, bool body_empty) {
    if (error != NetworkError::None || body_empty) return false;
    if (options.accepts_error_status) return status >= 100 && status <= 599;
    return is_ok_status(status);
}

bool may_read_local_assets(std::string_view document_url) {
    return Core::is_builtin_demo_site_url(document_url);
}

}  // namespace Hummingbird::Engine::ResourceRequestPlanning
