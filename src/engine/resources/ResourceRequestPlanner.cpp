#include "engine/resources/ResourceRequestPlanner.h"

#include <iterator>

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

bool is_builtin_demo_site_url(std::string_view url) {
    for (std::string_view prefix : {"http://example.dev", "https://example.dev"}) {
        if (url.rfind(prefix, 0) != 0) continue;
        if (url.size() == prefix.size()) return true;
        const char next = url[prefix.size()];
        if (next == '/' || next == '?') return true;
    }
    return false;
}

bool may_read_local_assets(std::string_view document_url) {
    return is_builtin_demo_site_url(document_url);
}

bool is_public_asset_reference(std::string_view reference) {
    if (reference == "assets/stub.css") return true;

    std::string_view rest;
    for (std::string_view subtree : {"assets/icons/", "assets/logos/", "assets/fonts/", "assets/stub/"}) {
        if (reference.rfind(subtree, 0) == 0) {
            rest = reference.substr(subtree.size());
            break;
        }
    }
    if (rest.empty()) return false;

    // Walk the remaining segments. Every one must be non-empty, must not start
    // with '.', and may only use the portable filename characters.
    size_t segment_start = 0;
    for (size_t i = 0; i <= rest.size(); ++i) {
        if (i == rest.size() || rest[i] == '/') {
            if (i == segment_start || rest[segment_start] == '.') return false;
            segment_start = i + 1;
            continue;
        }
        const char c = rest[i];
        const bool portable = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                              c == '_' || c == '-';
        if (!portable) return false;
    }
    return true;
}

}  // namespace Hummingbird::Engine::ResourceRequestPlanning
