#include "platform/graphics/SDLGraphicsContext.h"

#include <SDL_blendmode.h>
#include <SDL_error.h>
#include <SDL_pixels.h>
#include <SDL_rect.h>
#include <SDL_render.h>
#include <SDL_surface.h>
#include <blend2d.h>
#include <blend2d/context.h>
#include <blend2d/font.h>
#include <blend2d/fontdefs.h>
#include <blend2d/format.h>
#include <blend2d/geometry.h>
#include <blend2d/glyphbuffer.h>
#include <blend2d/image.h>
#include <blend2d/rgba.h>
#include <stddef.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <ostream>
#include <utility>
#include <vector>

#include "core/GraphicsTypes.h"
#include "core/platform_api/IImageDecoder.h"
#include "core/utils/AssetPath.h"
#include "core/utils/Log.h"
#include "core/utils/WarnOnce.h"
#include "platform/graphics/Blend2DFontCache.h"
#include "platform/graphics/CacheUtils.h"

namespace Hummingbird::Platform {

namespace {

// The face a text run asked for, or the bundled default when that one cannot be
// loaded: missing, refused by AssetPath, or not a font (a web font whose
// download was an HTML error page). Chrome falls back the same way; before
// this, such text measured zero wide and painted nothing
// (T-FONT-FAILED-LOAD-FALLBACK-1). Measuring and drawing both come through
// here, so the width layout reserves is the width of the face that paints.
// `path` is the file actually used (the text cache keys on it).
struct LoadedFont {
    const FontSetup* setup = nullptr;
    const std::string* path = nullptr;
};

LoadedFont load_text_font(const TextStyle& style) {
    auto& cache = Blend2DFontCache::instance();
    const std::string& requested = Hummingbird::Core::Utils::resolve_asset_path_string(style.font_path);
    if (const FontSetup* setup = cache.get_or_load(requested, style.font_size)) {
        return {setup, &requested};
    }
    const std::string& fallback =
        Hummingbird::Core::Utils::resolve_asset_path_string(style.monospace ? kDefaultMonospaceFont : kDefaultSansFont);
    return {cache.get_or_load(fallback, style.font_size), &fallback};
}

// Warns once per codepoint when the shaped text falls back to the missing
// glyph (tofu), so font-coverage gaps surface in logs instead of only pixels.
void log_missing_glyphs(const std::vector<uint32_t>& codepoints, const BLGlyphBuffer& buffer,
                        const std::string& font_path) {
    if (buffer.size() != codepoints.size()) {
        return;  // Complex shaping changed cluster count; skip 1:1 mapping.
    }
    static Hummingbird::Core::Utils::WarnOnce warned;
    const uint32_t* glyphs = buffer.content();
    for (size_t i = 0; i < buffer.size(); ++i) {
        if (glyphs[i] != 0) {
            continue;
        }
        char key[16];
        std::snprintf(key, sizeof(key), "U+%04X", codepoints[i]);
        if (warned.should_log(key)) {
            HB_LOG_WARN("[text] font '" << font_path << "' has no glyph for " << key
                                        << "; rendering replacement box (no fallback chain yet)");
        }
    }
}
std::uint8_t apply_global_alpha(std::uint8_t alpha, float global_alpha) {
    const float clamped = std::clamp(global_alpha, 0.0f, 1.0f);
    return static_cast<std::uint8_t>(std::lround(static_cast<float>(alpha) * clamped));
}

bool is_outside_viewport(const Hummingbird::Layout::Rect& viewport, float x, float y, float width, float height) {
    if (viewport.width <= 0 || viewport.height <= 0) {
        return false;
    }
    if (y + height < viewport.y || y > viewport.y + viewport.height) {
        return true;
    }
    if (x + width < viewport.x || x > viewport.x + viewport.width) {
        return true;
    }
    return false;
}

bool resolve_target_dimensions(const TextMetrics& metrics, int& target_width, int& target_height) {
    target_width = static_cast<int>(std::ceil(metrics.width));
    target_height = static_cast<int>(std::ceil(metrics.height));
    return target_width > 0 && target_height > 0;
}

SDL_Texture* build_text_texture(SDL_Renderer* renderer, const std::string& text, const TextStyle& style,
                                const FontSetup& font_setup, int target_width, int target_height) {
    BLImage img(target_width, target_height, BL_FORMAT_PRGB32);
    BLContext ctx(img);

    // Clear to transparent; text will be blended over the target.
    ctx.clearAll();

    ctx.setFillStyle(BLRgba32(style.color.r, style.color.g, style.color.b, style.color.a));
    double baseline_y = font_setup.metrics.ascent;  // place baseline inside the image
    ctx.fillUtf8Text(BLPoint(0.0, baseline_y), font_setup.font, text.c_str());
    if (style.bold) {
        ctx.fillUtf8Text(BLPoint(0.5, baseline_y), font_setup.font, text.c_str());
    }
    ctx.end();

    BLImageData imgData;
    img.getData(&imgData);

    // Blend2D renders premultiplied alpha (PRGB32), but SDL_BLENDMODE_BLEND
    // expects straight alpha and multiplies by alpha again at composite time.
    // That second multiply darkens every antialiased edge pixel, leaving a
    // dark fringe around glyphs. Unpremultiply on the CPU: it works on every
    // SDL backend (custom blend modes do not), and the resulting texture is
    // cached, so this pass runs once per cache entry.
    std::vector<uint8_t> pixels(static_cast<size_t>(imgData.stride) * static_cast<size_t>(target_height));
    std::memcpy(pixels.data(), imgData.pixelData, pixels.size());
    for (int row = 0; row < target_height; ++row) {
        uint8_t* px = pixels.data() + static_cast<size_t>(row) * static_cast<size_t>(imgData.stride);
        for (int col = 0; col < target_width; ++col, px += 4) {
            const uint8_t alpha = px[3];
            if (alpha == 0 || alpha == 255) continue;
            px[0] = static_cast<uint8_t>((px[0] * 255 + alpha / 2) / alpha);
            px[1] = static_cast<uint8_t>((px[1] * 255 + alpha / 2) / alpha);
            px[2] = static_cast<uint8_t>((px[2] * 255 + alpha / 2) / alpha);
        }
    }

    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormatFrom(pixels.data(), target_width, target_height, 32,
                                                              imgData.stride, SDL_PIXELFORMAT_BGRA32);
    if (!surface) {
        HB_LOG_ERROR("[platform] Failed to create SDL_Surface from BLImage");
        return nullptr;
    }

    SDL_Texture* texture = SDL_CreateTextureFromSurface(renderer, surface);
    SDL_FreeSurface(surface);

    if (!texture) {
        HB_LOG_ERROR("[platform] Failed to create SDL_Texture from SDL_Surface");
        return nullptr;
    }

    SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
    return texture;
}

float compute_text_width(const BLTextMetrics& tm) {
    float width = static_cast<float>(tm.advance.x);
    float bbox_width = static_cast<float>(tm.boundingBox.x1 - tm.boundingBox.x0);
    if (width <= 0 && bbox_width > 0) {
        width = bbox_width;
    } else if (bbox_width > width) {
        width = bbox_width;
    }
    return width;
}

float compute_text_height(const BLFontMetrics& fm) {
    return fm.ascent + fm.descent + 1.0f;  // small pad to prevent clipping
}
}  // namespace

SDLGraphicsContext::SDLGraphicsContext(SDL_Renderer* renderer) : m_renderer(renderer) {
    if (m_renderer) {
        SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
    }
}

void SDLGraphicsContext::release_gpu_resources() {
    clear_image_caches();
    clear_text_caches();
    if (document_cache_) {
        SDL_DestroyTexture(document_cache_);
        document_cache_ = nullptr;
        document_cache_width_ = 0;
        document_cache_height_ = 0;
    }
    // Every texture is gone; forget the renderer so a later destructor cannot
    // try again against a device that may no longer exist.
    m_renderer = nullptr;
}

SDLGraphicsContext::~SDLGraphicsContext() {
    // Safe to repeat: release_gpu_resources clears the caches and drops the
    // renderer, so this is a no-op when the application released properly and a
    // last resort when it did not.
    release_gpu_resources();
}

void SDLGraphicsContext::set_viewport(const Hummingbird::Layout::Rect& viewport) {
    m_viewport = viewport;
    if (!m_renderer) return;
    if (viewport.width <= 0 || viewport.height <= 0) {
        SDL_RenderSetClipRect(m_renderer, nullptr);
    } else {
        SDL_Rect clip{static_cast<int>(viewport.x), static_cast<int>(viewport.y), static_cast<int>(viewport.width),
                      static_cast<int>(viewport.height)};
        SDL_RenderSetClipRect(m_renderer, &clip);
    }
}

void SDLGraphicsContext::clear(const Color& color) {
    if (m_renderer) {
        SDL_SetRenderDrawColor(m_renderer, color.r, color.g, color.b, apply_global_alpha(color.a, global_alpha_));
        SDL_RenderClear(m_renderer);
    }
}

void SDLGraphicsContext::present() {
    if (m_renderer) {
        SDL_RenderPresent(m_renderer);
    }
}

void SDLGraphicsContext::fill_rect(const Hummingbird::Layout::Rect& rect, const Color& color) {
    if (m_renderer) {
        if (is_outside_viewport(m_viewport, rect.x, rect.y, rect.width, rect.height)) {
            return;
        }
        SDL_SetRenderDrawColor(m_renderer, color.r, color.g, color.b, apply_global_alpha(color.a, global_alpha_));
        SDL_Rect sdl_rect = {(int)rect.x, (int)rect.y, (int)rect.width, (int)rect.height};
        SDL_RenderFillRect(m_renderer, &sdl_rect);
    }
}

void SDLGraphicsContext::set_global_alpha(float alpha) {
    global_alpha_ = std::clamp(alpha, 0.0f, 1.0f);
}

namespace {
Hummingbird::Layout::Rect intersect_rect(const Hummingbird::Layout::Rect& a, const Hummingbird::Layout::Rect& b) {
    const float x1 = std::max(a.x, b.x);
    const float y1 = std::max(a.y, b.y);
    const float x2 = std::min(a.x + a.width, b.x + b.width);
    const float y2 = std::min(a.y + a.height, b.y + b.height);
    return {x1, y1, std::max(0.0f, x2 - x1), std::max(0.0f, y2 - y1)};
}

SDL_Rect to_sdl_rect(const Hummingbird::Layout::Rect& r) {
    return SDL_Rect{static_cast<int>(std::floor(r.x)), static_cast<int>(std::floor(r.y)),
                    std::max(0, static_cast<int>(std::ceil(r.width))),
                    std::max(0, static_cast<int>(std::ceil(r.height)))};
}
}  // namespace

void SDLGraphicsContext::push_clip(const Hummingbird::Layout::Rect& rect) {
    Hummingbird::Layout::Rect clip = clip_stack_.empty() ? rect : intersect_rect(clip_stack_.back(), rect);
    clip_stack_.push_back(clip);
    if (m_renderer) {
        SDL_Rect r = to_sdl_rect(clip);
        SDL_RenderSetClipRect(m_renderer, &r);
    }
}

void SDLGraphicsContext::pop_clip() {
    if (clip_stack_.empty()) {
        return;
    }
    clip_stack_.pop_back();
    if (m_renderer) {
        if (clip_stack_.empty()) {
            SDL_RenderSetClipRect(m_renderer, nullptr);
        } else {
            SDL_Rect r = to_sdl_rect(clip_stack_.back());
            SDL_RenderSetClipRect(m_renderer, &r);
        }
    }
}

size_t SDLGraphicsContext::TextCacheKeyHash::operator()(const TextCacheKey& key) const {
    const size_t text_hash = std::hash<std::string>{}(key.text);
    const size_t path_hash = std::hash<std::string>{}(key.font_path);
    const auto size_bits = std::bit_cast<std::uint32_t>(key.font_size);
    size_t hash = text_hash ^ (path_hash + 0x9e3779b97f4a7c15ULL + (text_hash << 6) + (text_hash >> 2));
    hash ^= std::hash<std::uint32_t>{}(size_bits) + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2);
    hash ^= static_cast<size_t>(key.bold) << 1;
    hash ^= static_cast<size_t>(key.italic) << 2;
    hash ^= static_cast<size_t>(key.monospace) << 3;
    hash ^= static_cast<size_t>(key.color.r) << 8;
    hash ^= static_cast<size_t>(key.color.g) << 16;
    hash ^= static_cast<size_t>(key.color.b) << 24;
    hash ^= static_cast<size_t>(key.color.a) << 32;
    return hash;
}

size_t SDLGraphicsContext::ImageCacheKeyHash::operator()(const ImageCacheKey& key) const {
    size_t hash = std::hash<std::uint32_t>{}(key.ref.index);
    hash ^= std::hash<std::uint32_t>{}(key.ref.generation) + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2);
    hash ^= std::hash<const ImageBitmap*>{}(key.image) + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2);
    hash ^= std::hash<int>{}(key.width) + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2);
    hash ^= std::hash<int>{}(key.height) + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2);
    hash ^= std::hash<int>{}(static_cast<int>(key.format)) + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2);
    return hash;
}

SDLGraphicsContext::ImageCache& SDLGraphicsContext::current_image_cache() {
    return image_caches_[text_cache_owner_];
}

bool SDLGraphicsContext::should_cache_image(const Hummingbird::Layout::Rect& dest) const {
    return is_cacheable_draw(dest, image_cache_margin_factor_);
}

// Caching is per owner (a tab), never for owner 0 (the chrome), and only for
// draws within `margin_factor` viewport-heights of the visible area, so a long
// page's offscreen content does not evict what is on screen.
bool SDLGraphicsContext::is_cacheable_draw(const Hummingbird::Layout::Rect& dest, float margin_factor) const {
    if (text_cache_owner_ == 0) {
        return false;
    }
    if (m_viewport.width <= 0.0f || m_viewport.height <= 0.0f) {
        return true;
    }
    const float margin = m_viewport.height * margin_factor;
    Hummingbird::Layout::Rect expanded{m_viewport.x, m_viewport.y - margin, m_viewport.width,
                                       m_viewport.height + margin * 2.0f};
    return !is_outside_viewport(expanded, dest.x, dest.y, dest.width, dest.height);
}

void SDLGraphicsContext::evict_image_cache(ImageCache& cache) {
    while (cache.bytes > image_cache_max_bytes_ && !cache.entries.empty()) {
        auto victim =
            CacheUtils::find_lru_entry(cache.entries, [](const ImageCacheEntry& entry) { return entry.last_used; });
        if (victim == cache.entries.end()) {
            break;
        }
        if (victim->second.texture) {
            SDL_DestroyTexture(victim->second.texture);
        }
        cache.bytes -= victim->second.bytes;
        HB_LOG_DEBUG("[perf] image cache evict owner=" << text_cache_owner_ << " bytes=" << victim->second.bytes
                                                       << " size=" << victim->first.width << "x"
                                                       << victim->first.height);
        cache.entries.erase(victim);
    }
}

void SDLGraphicsContext::clear_image_caches() {
    for (auto& [owner, cache] : image_caches_) {
        for (auto& [key, entry] : cache.entries) {
            if (entry.texture) {
                SDL_DestroyTexture(entry.texture);
            }
        }
    }
    image_caches_.clear();
}

SDLGraphicsContext::TextCache& SDLGraphicsContext::current_text_cache() {
    return text_caches_[text_cache_owner_];
}

bool SDLGraphicsContext::should_cache_text(const Hummingbird::Layout::Rect& dest) const {
    return is_cacheable_draw(dest, text_cache_margin_factor_);
}

void SDLGraphicsContext::evict_text_cache(TextCache& cache) {
    while (cache.bytes > text_cache_max_bytes_ && !cache.entries.empty()) {
        auto victim =
            CacheUtils::find_lru_entry(cache.entries, [](const TextCacheEntry& entry) { return entry.last_used; });
        if (victim == cache.entries.end()) {
            break;
        }
        if (victim->second.texture) {
            SDL_DestroyTexture(victim->second.texture);
        }
        cache.bytes -= victim->second.bytes;
        HB_LOG_DEBUG("[perf] text cache evict owner=" << text_cache_owner_ << " bytes=" << victim->second.bytes
                                                      << " text_len=" << victim->first.text.size());
        cache.entries.erase(victim);
    }
}

void SDLGraphicsContext::clear_text_caches() {
    for (auto& [owner, cache] : text_caches_) {
        for (auto& [key, entry] : cache.entries) {
            if (entry.texture) {
                SDL_DestroyTexture(entry.texture);
            }
        }
    }
    text_caches_.clear();
}

void SDLGraphicsContext::draw_image(ResourceRef image, const Hummingbird::Layout::Rect& dest) {
    // The resolve happens here and nowhere earlier: this is the last moment
    // before the pixels are handed to SDL, so the pointer cannot outlive the
    // call. A reference that no longer resolves — freed, evicted, or minted for
    // a previous document — simply draws nothing, which is the normal case for a
    // resource that has not arrived yet.
    if (!resource_resolver_) {
        return;
    }
    const ImageBitmap* resolved = resource_resolver_->resolve_image(image);
    if (!resolved) {
        return;
    }
    draw_image_impl(*resolved, dest, image);
}

void SDLGraphicsContext::draw_image(const ImageBitmap& image, const Hummingbird::Layout::Rect& dest) {
    draw_image_impl(image, dest, ResourceRef{});
}

void SDLGraphicsContext::draw_image_impl(const ImageBitmap& image, const Hummingbird::Layout::Rect& dest,
                                         ResourceRef ref) {
    if (!m_renderer) {
        return;
    }
    if (image.width <= 0 || image.height <= 0 || image.pixels.empty()) {
        return;
    }
    if (dest.width <= 0.0f || dest.height <= 0.0f) {
        return;
    }
    if (is_outside_viewport(m_viewport, dest.x, dest.y, dest.width, dest.height)) {
        return;
    }

    SDL_Texture* texture = nullptr;
    bool cached = false;

    const size_t entry_bytes =
        static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * sizeof(std::uint32_t);
    const bool cache_allowed = should_cache_image(dest) && entry_bytes <= image_cache_max_entry_bytes_;

    ImageCache* cache = nullptr;
    ImageCacheKey key;
    if (cache_allowed) {
        cache = &current_image_cache();
        key.ref = ref;
        // Always the resolved bitmap too: an animated resource resolves to a
        // different frame under the same ref (see ImageCacheKey).
        key.image = &image;
        key.width = image.width;
        key.height = image.height;
        key.format = image.format;

        auto it = cache->entries.find(key);
        if (it != cache->entries.end()) {
            it->second.last_used = ++cache->tick;
            texture = it->second.texture;
            cached = true;
        }
    }

    if (!texture) {
        // SDL reads exactly stride*height bytes out of the buffer we hand it and
        // takes our word for the dimensions, so a bitmap whose declared size
        // exceeds its pixel data is a silent heap OVERREAD — an access violation
        // with no message, which is the hardest possible failure to trace back
        // here. Nothing structurally guarantees the two agree: ImageBitmap is a
        // port type any decoder can fill in. Check it at the boundary where the
        // pointer is about to escape into C.
        // No real image is anywhere near this large; a bitmap claiming to be is
        // not an image at all. Checked FIRST and separately from the consistency
        // test below, because when the object has been freed every field is
        // garbage — `pixels.size()` included — so comparing them to each other
        // can pass on nonsense. Catching it by plausibility is what turns a
        // silent use-after-free into a line that says so
        // (T-CRASH-IMAGE-HEAVY-PAGE-1).
        constexpr int kMaxPlausibleDimension = 1 << 16;
        if (image.width <= 0 || image.height <= 0 || image.stride <= 0 || image.width > kMaxPlausibleDimension ||
            image.height > kMaxPlausibleDimension) {
            HB_LOG_ERROR("[platform] implausible image bitmap "
                         << image.width << "x" << image.height << " stride=" << image.stride
                         << " — this is not an image; almost certainly a freed or uninitialised ImageBitmap");
            return;
        }
        const size_t required = static_cast<size_t>(image.stride) * static_cast<size_t>(image.height);
        if (image.pixels.size() < required) {
            HB_LOG_ERROR("[platform] refusing an inconsistent image bitmap: "
                         << image.width << "x" << image.height << " stride=" << image.stride << " needs=" << required
                         << " has=" << image.pixels.size());
            return;
        }

        SDL_Surface* surface =
            SDL_CreateRGBSurfaceWithFormatFrom(const_cast<std::uint8_t*>(image.pixels.data()), image.width,
                                               image.height, 32, image.stride, SDL_PIXELFORMAT_BGRA32);
        if (!surface) {
            // Report what SDL actually said rather than guessing at the cause. An
            // earlier version of this line asserted "almost certainly out of
            // memory", which was wrong and cost real debugging time: SDL was
            // reporting an invalid pitch — a malformed bitmap, not an exhausted
            // heap.
            HB_LOG_ERROR("[platform] SDL_CreateRGBSurfaceWithFormatFrom failed for "
                         << image.width << "x" << image.height << " stride=" << image.stride
                         << " (SDL: " << SDL_GetError() << ")");
            return;
        }

        texture = SDL_CreateTextureFromSurface(m_renderer, surface);
        SDL_FreeSurface(surface);
        if (!texture) {
            HB_LOG_ERROR("[platform] Failed to create SDL_Texture from image");
            return;
        }

        SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);

        if (cache_allowed && cache) {
            ImageCacheEntry entry;
            entry.texture = texture;
            entry.bytes = entry_bytes;
            entry.last_used = ++cache->tick;
            cache->bytes += entry.bytes;
            cache->entries.emplace(std::move(key), entry);
            evict_image_cache(*cache);
            cached = true;
        }
    }

    SDL_Rect dest_rect = {static_cast<int>(dest.x), static_cast<int>(dest.y), static_cast<int>(dest.width),
                          static_cast<int>(dest.height)};
    SDL_SetTextureAlphaMod(texture, apply_global_alpha(255, global_alpha_));
    SDL_RenderCopy(m_renderer, texture, nullptr, &dest_rect);

    if (!cached) {
        SDL_DestroyTexture(texture);
    }
}

void SDLGraphicsContext::draw_text(const std::string& text, float x, float y, const TextStyle& style) {
    if (!m_renderer) {
        return;
    }

    TextMetrics metrics = measure_text(text, style);
    draw_text_with_metrics(text, x, y, style, metrics);
}

void SDLGraphicsContext::draw_text_with_metrics(const std::string& text, float x, float y, const TextStyle& style,
                                                const TextMetrics& metrics) {
    if (!m_renderer) {
        return;
    }

    int target_width = 0;
    int target_height = 0;
    if (!resolve_target_dimensions(metrics, target_width, target_height)) {
        HB_LOG_DEBUG("[draw_text] measured zero size for '" << text << "'");
        return;
    }
    if (is_outside_viewport(m_viewport, x, y, target_width, target_height)) return;

    const LoadedFont loaded = load_text_font(style);
    const FontSetup* font_setup = loaded.setup;
    if (!font_setup) return;
    const std::string& resolved_font = *loaded.path;

    SDL_Texture* texture = nullptr;
    bool cached = false;

    const size_t entry_bytes =
        static_cast<size_t>(target_width) * static_cast<size_t>(target_height) * sizeof(std::uint32_t);
    const bool cache_allowed =
        should_cache_text({x, y, static_cast<float>(target_width), static_cast<float>(target_height)}) &&
        !text.empty() && text.size() <= text_cache_max_text_length_ && entry_bytes <= text_cache_max_entry_bytes_;

    TextCache* cache = nullptr;
    TextCacheKey key;
    if (cache_allowed) {
        cache = &current_text_cache();
        key.text = text;
        key.font_path = resolved_font;
        key.font_size = style.font_size;
        key.bold = style.bold;
        key.italic = style.italic;
        key.monospace = style.monospace;
        key.color = style.color;

        auto it = cache->entries.find(key);
        if (it != cache->entries.end()) {
            it->second.last_used = ++cache->tick;
            texture = it->second.texture;
            cached = true;
        }
    }

    if (!texture) {
        texture = build_text_texture(m_renderer, text, style, *font_setup, target_width, target_height);
        if (!texture) return;

        if (cache_allowed && cache) {
            TextCacheEntry entry;
            entry.texture = texture;
            entry.width = target_width;
            entry.height = target_height;
            entry.bytes = entry_bytes;
            entry.last_used = ++cache->tick;
            cache->bytes += entry.bytes;
            cache->entries.emplace(std::move(key), entry);
            evict_text_cache(*cache);
            cached = true;
        }
    }

    SDL_Rect dest_rect = {(int)x, (int)y, target_width, target_height};

    static bool logged = false;
    if (!logged) {
        HB_LOG_DEBUG("[draw_text] text='" << text << "' at (" << x << ", " << y << ") size=(" << target_width << ", "
                                          << target_height << ") font=" << resolved_font);
        logged = true;
    }

    SDL_SetTextureAlphaMod(texture, apply_global_alpha(255, global_alpha_));
    SDL_RenderCopy(m_renderer, texture, NULL, &dest_rect);

    if (!cached) {
        SDL_DestroyTexture(texture);
    }
}

TextMetrics SDLGraphicsContext::measure_text(const std::string& text, const TextStyle& style) {
    if (text.empty()) {
        return {};
    }

    const LoadedFont loaded = load_text_font(style);
    const FontSetup* font_setup = loaded.setup;
    if (!font_setup) return {0, 0};
    const std::string& resolved_font = *loaded.path;

    BLGlyphBuffer glyphBuffer;
    glyphBuffer.setUtf8Text(text.c_str());
    std::vector<uint32_t> codepoints(glyphBuffer.content(), glyphBuffer.content() + glyphBuffer.size());
    font_setup->font.shape(glyphBuffer);
    log_missing_glyphs(codepoints, glyphBuffer, resolved_font);

    BLTextMetrics tm;
    font_setup->font.getTextMetrics(glyphBuffer, tm);

    // Prefer advance width but guard with bounding box to avoid clipping.
    float width = compute_text_width(tm);

    // Simple approximations for bold/italic when only a regular font is available.
    if (style.bold) width += 1.0f;
    if (style.italic) width += 1.0f;

    // Use font metrics for a consistent line height with a small fudge for descenders.
    float height = compute_text_height(font_setup->metrics);

    static bool logged = false;
    if (!logged) {
        HB_LOG_DEBUG("[measure_text] path=" << resolved_font << " text='" << text << "' size=" << style.font_size
                                            << " -> (" << width << ", " << height << ")");
        logged = true;
    }

    TextMetrics metrics;
    metrics.width = width;
    metrics.height = height;
    metrics.ascent = font_setup->metrics.ascent;
    metrics.descent = font_setup->metrics.descent;
    metrics.underline_position = font_setup->metrics.underlinePosition;
    metrics.underline_thickness = font_setup->metrics.underlineThickness;
    return metrics;
}

void SDLGraphicsContext::set_text_cache_owner(std::uint64_t owner_id) {
    text_cache_owner_ = owner_id;
}

bool SDLGraphicsContext::read_pixels(ImageBitmap& out) {
    if (!m_renderer) return false;
    int width = 0;
    int height = 0;
    if (SDL_GetRendererOutputSize(m_renderer, &width, &height) != 0 || width <= 0 || height <= 0) {
        HB_LOG_WARN("[platform] read_pixels: no output size: " << SDL_GetError());
        return false;
    }
    ImageBitmap bitmap;
    bitmap.width = width;
    bitmap.height = height;
    bitmap.stride = width * 4;
    bitmap.format = PixelFormat::BGRA32;
    bitmap.pixels.resize(static_cast<size_t>(bitmap.stride) * static_cast<size_t>(height));
    // A null rect reads the whole output, not the clip rect set_viewport left
    // behind. The conversion to BGRA32 fills alpha with 255 when the target
    // has none, which is what a screenshot of an opaque page should carry.
    if (SDL_RenderReadPixels(m_renderer, nullptr, SDL_PIXELFORMAT_BGRA32, bitmap.pixels.data(), bitmap.stride) != 0) {
        HB_LOG_WARN("[platform] SDL_RenderReadPixels failed: " << SDL_GetError());
        return false;
    }
    out = std::move(bitmap);
    return true;
}

bool SDLGraphicsContext::begin_document_cache(const Hummingbird::Layout::Rect& viewport) {
    if (!m_renderer) return false;
    const int width = static_cast<int>(viewport.width);
    const int height = static_cast<int>(viewport.height);
    if (width <= 0 || height <= 0) return false;

    if (!document_cache_ || width != document_cache_width_ || height != document_cache_height_) {
        if (document_cache_) {
            SDL_DestroyTexture(document_cache_);
        }
        document_cache_ =
            SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, width, height);
        if (!document_cache_) {
            document_cache_width_ = 0;
            document_cache_height_ = 0;
            return false;
        }
        SDL_SetTextureBlendMode(document_cache_, SDL_BLENDMODE_BLEND);
        document_cache_width_ = width;
        document_cache_height_ = height;
    }

    if (SDL_SetRenderTarget(m_renderer, document_cache_) != 0) {
        return false;
    }
    SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(m_renderer, 0, 0, 0, 0);
    SDL_RenderClear(m_renderer);
    SDL_RenderSetClipRect(m_renderer, nullptr);
    return true;
}

void SDLGraphicsContext::end_document_cache() {
    if (!m_renderer) return;
    SDL_SetRenderTarget(m_renderer, nullptr);
    SDL_RenderSetClipRect(m_renderer, nullptr);
}

void SDLGraphicsContext::draw_document_cache() {
    if (!m_renderer || !document_cache_) return;
    SDL_Rect dst{0, 0, document_cache_width_, document_cache_height_};
    SDL_SetTextureAlphaMod(document_cache_, apply_global_alpha(255, global_alpha_));
    SDL_RenderCopy(m_renderer, document_cache_, nullptr, &dst);
}

}  // namespace Hummingbird::Platform
