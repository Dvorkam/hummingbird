#include "platform/graphics/Blend2DFontCache.h"

#include <bit>
#include <cstdint>
#include <ostream>
#include <utility>

#include "core/utils/Log.h"
#include "core/utils/PathEncoding.h"
#include "platform/graphics/CacheUtils.h"

namespace Hummingbird::Platform {

Blend2DFontCache& Blend2DFontCache::instance() {
    static Blend2DFontCache cache;
    return cache;
}

size_t Blend2DFontCache::FontKeyHash::operator()(const FontKey& key) const {
    const size_t path_hash = std::hash<std::string>{}(key.path);
    const auto size_bits = std::bit_cast<std::uint32_t>(key.size);
    const size_t size_hash = std::hash<std::uint32_t>{}(size_bits);
    return path_hash ^ (size_hash + 0x9e3779b97f4a7c15ULL + (path_hash << 6) + (path_hash >> 2));
}

const FontSetup* Blend2DFontCache::get_or_load(const std::string& font_path, float font_size) {
    std::lock_guard<std::mutex> lock(mutex_);
    FontKey key{font_path, font_size};
    auto it = entries_.find(key);
    if (it != entries_.end()) {
        it->second.last_used = ++tick_;
        return &it->second.setup;
    }

    // The file is stat'ed only for a path that has failed before (to see
    // whether it changed) or fails now (to remember when). A font that loads
    // never is: this runs on every cache miss, and a miss is every new size
    // of every face.
    if (auto failed = failed_.find(font_path); failed != failed_.end()) {
        if (failed->second == modification_time(font_path)) {
            return nullptr;
        }
        failed_.erase(failed);  // the file changed since it failed: try it again
    }

    Entry entry;
    if (!load_font_setup(font_path, font_size, entry.setup)) {
        failed_[font_path] = modification_time(font_path);
        return nullptr;
    }
    entry.last_used = ++tick_;
    auto [inserted, ok] = entries_.emplace(std::move(key), std::move(entry));
    if (!ok) {
        return nullptr;
    }
    evict_if_needed();
    return &inserted->second.setup;
}

void Blend2DFontCache::set_max_entries(size_t max_entries) {
    std::lock_guard<std::mutex> lock(mutex_);
    max_entries_ = max_entries;
    evict_if_needed();
}

size_t Blend2DFontCache::entry_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_.size();
}

bool Blend2DFontCache::has_entry(const std::string& font_path, float font_size) const {
    std::lock_guard<std::mutex> lock(mutex_);
    FontKey key{font_path, font_size};
    return entries_.find(key) != entries_.end();
}

bool Blend2DFontCache::has_failed(const std::string& font_path) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return failed_.find(font_path) != failed_.end();
}

std::filesystem::file_time_type Blend2DFontCache::modification_time(const std::string& font_path) {
    std::error_code ec;
    // path_from_utf8, never a path constructor: `font_path` is UTF-8 (Blend2D
    // opens it as such below), and both standard constructors throw or
    // misread on Windows (PathEncoding.h). The u8string one that stood here
    // threw on the code-page bytes its callers then passed, on every text run.
    const auto time = std::filesystem::last_write_time(Core::Utils::path_from_utf8(font_path), ec);
    return ec ? std::filesystem::file_time_type{} : time;
}

bool Blend2DFontCache::load_font_setup(const std::string& font_path, float font_size, FontSetup& out) {
    BLResult err = out.face.createFromFile(font_path.c_str());
    if (err != BL_SUCCESS) {
        // WARN, once per file (get_or_load remembers it): the text still paints,
        // in the caller's fallback face.
        HB_LOG_WARN("[font] cannot load font '" << font_path << "' (err=" << err
                                                << "); its text falls back to the default face");
        return false;
    }

    out.font.createFromFace(out.face, font_size);
    out.metrics = out.font.metrics();
    return true;
}

void Blend2DFontCache::evict_if_needed() {
    while (entries_.size() > max_entries_) {
        auto victim = CacheUtils::find_lru_entry(entries_, [](const Entry& entry) { return entry.last_used; });
        if (victim == entries_.end()) {
            break;
        }
        entries_.erase(victim);
    }
}

}  // namespace Hummingbird::Platform
