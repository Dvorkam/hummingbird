#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/platform_api/IGraphicsContext.h"
#include "core/platform_api/IImageDecoder.h"
#include "layout/RenderObject.h"
#include "layout/geometry/Geometry.h"

// Forward declaration
struct SDL_Renderer;
struct SDL_Texture;

namespace Hummingbird::Platform {

class SDLGraphicsContext : public IGraphicsContext {
public:
    SDLGraphicsContext(SDL_Renderer* renderer);
    ~SDLGraphicsContext() override;

    void set_viewport(const Hummingbird::Layout::Rect& viewport) override;
    void clear(const Color& color) override;
    void present() override;
    void fill_rect(const Hummingbird::Layout::Rect& rect, const Color& color) override;
    void draw_image(ResourceRef image, const Hummingbird::Layout::Rect& dest) override;
    void draw_image(const ImageBitmap& image, const Hummingbird::Layout::Rect& dest) override;
    void set_resource_resolver(const IResourceResolver* resolver) override { resource_resolver_ = resolver; }
    const IResourceResolver* resource_resolver() const override { return resource_resolver_; }

private:
    // Shared by both entry points; `ref` is the cache identity (null for a
    // caller-owned bitmap).
    void draw_image_impl(const ImageBitmap& image, const Hummingbird::Layout::Rect& dest, ResourceRef ref);

public:
    TextMetrics measure_text(const std::string& text, const TextStyle& style) override;
    void draw_text(const std::string& text, float x, float y, const TextStyle& style) override;
    void draw_text_with_metrics(const std::string& text, float x, float y, const TextStyle& style,
                                const TextMetrics& metrics) override;
    void set_global_alpha(float alpha) override;
    void set_text_cache_owner(std::uint64_t owner_id) override;
    void release_gpu_resources() override;
    void push_clip(const Hummingbird::Layout::Rect& rect) override;
    void pop_clip() override;
    bool begin_document_cache(const Hummingbird::Layout::Rect& viewport) override;
    void end_document_cache() override;
    void draw_document_cache() override;
    bool read_pixels(ImageBitmap& out) override;

private:
    struct ImageCacheKey {
        // Keyed on the RESOURCE as well as the bitmap (T-GFX-IMAGE-CACHE-KEY-1).
        // The address alone is not identity: entries outlive the bitmaps they
        // were made from, so a freed bitmap replaced by a new one at the same
        // address with matching dimensions hit the entry and drew the WRONG
        // image. The ref scopes the address to one resource of one document.
        ResourceRef ref{};
        // The resolved bitmap, for a ref as much as for a caller-owned one. One
        // ref names several bitmaps over time: an animated image resolves to its
        // CURRENT frame, every frame the same size, so a key without the frame
        // served frame one forever and froze every animated GIF on screen.
        // Caller-owned bitmaps (null ref) key on this alone.
        const ImageBitmap* image = nullptr;
        int width = 0;
        int height = 0;
        PixelFormat format = PixelFormat::BGRA32;

        bool operator==(const ImageCacheKey& other) const {
            return ref == other.ref && image == other.image && width == other.width && height == other.height &&
                   format == other.format;
        }
    };

    struct ImageCacheKeyHash {
        size_t operator()(const ImageCacheKey& key) const;
    };

    struct ImageCacheEntry {
        SDL_Texture* texture = nullptr;
        size_t bytes = 0;
        size_t last_used = 0;
    };

    struct ImageCache {
        std::unordered_map<ImageCacheKey, ImageCacheEntry, ImageCacheKeyHash> entries;
        size_t bytes = 0;
        size_t tick = 0;
    };

    struct TextCacheKey {
        std::string text;
        std::string font_path;
        float font_size = 0.0f;
        bool bold = false;
        bool italic = false;
        bool monospace = false;
        Color color{0, 0, 0, 255};

        bool operator==(const TextCacheKey& other) const {
            return text == other.text && font_path == other.font_path && font_size == other.font_size &&
                   bold == other.bold && italic == other.italic && monospace == other.monospace &&
                   color.r == other.color.r && color.g == other.color.g && color.b == other.color.b &&
                   color.a == other.color.a;
        }
    };

    struct TextCacheKeyHash {
        size_t operator()(const TextCacheKey& key) const;
    };

    struct TextCacheEntry {
        SDL_Texture* texture = nullptr;
        int width = 0;
        int height = 0;
        size_t bytes = 0;
        size_t last_used = 0;
    };

    struct TextCache {
        std::unordered_map<TextCacheKey, TextCacheEntry, TextCacheKeyHash> entries;
        size_t bytes = 0;
        size_t tick = 0;
    };

    bool is_cacheable_draw(const Hummingbird::Layout::Rect& dest, float margin_factor) const;

    ImageCache& current_image_cache();
    bool should_cache_image(const Hummingbird::Layout::Rect& dest) const;
    void evict_image_cache(ImageCache& cache);
    void clear_image_caches();

    TextCache& current_text_cache();
    bool should_cache_text(const Hummingbird::Layout::Rect& dest) const;
    void evict_text_cache(TextCache& cache);
    void clear_text_caches();

    SDL_Renderer* m_renderer = nullptr;
    Hummingbird::Layout::Rect m_viewport{0, 0, 0, 0};
    std::unordered_map<std::uint64_t, ImageCache> image_caches_;
    std::unordered_map<std::uint64_t, TextCache> text_caches_;
    std::uint64_t text_cache_owner_ = 0;
    // Injected by the engine, which owns the store. Null in contexts that
    // never draw resource-backed images.
    const IResourceResolver* resource_resolver_ = nullptr;
    size_t image_cache_max_bytes_ = 64 * 1024 * 1024;
    size_t image_cache_max_entry_bytes_ = 8 * 1024 * 1024;
    float image_cache_margin_factor_ = 1.0f;
    size_t text_cache_max_bytes_ = 16 * 1024 * 1024;
    size_t text_cache_max_entry_bytes_ = 512 * 1024;
    size_t text_cache_max_text_length_ = 256;
    float text_cache_margin_factor_ = 1.0f;
    SDL_Texture* document_cache_ = nullptr;
    int document_cache_width_ = 0;
    int document_cache_height_ = 0;
    float global_alpha_ = 1.0f;
    // Nested clip rectangles (each already intersected with its parent).
    std::vector<Hummingbird::Layout::Rect> clip_stack_;
};

}  // namespace Hummingbird::Platform
