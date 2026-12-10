#pragma once

#include <blend2d.h>

#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>

namespace Hummingbird::Platform {

struct FontSetup {
    BLFontFace face;
    BLFont font;
    BLFontMetrics metrics;
};

class Blend2DFontCache {
public:
    static Blend2DFontCache& instance();

    // The face at `font_path` (UTF-8, as resolve_asset_path_string returns it)
    // and `font_size`, or nullptr when the file cannot be
    // loaded (missing, refused by AssetPath, not a font). A failure is
    // remembered and logged ONCE per file: the caller falls back to a default
    // face, and before this a page with one broken web font retried the load
    // and logged an error for every text run it measured or drew. The failure
    // is forgotten when the file's modification time changes, so a font cache
    // file that is rewritten with good bytes is tried again.
    const FontSetup* get_or_load(const std::string& font_path, float font_size);
    void set_max_entries(size_t max_entries);
    size_t entry_count() const;
    bool has_entry(const std::string& font_path, float font_size) const;
    bool has_failed(const std::string& font_path) const;

private:
    struct FontKey {
        std::string path;
        float size = 0.0f;

        bool operator==(const FontKey& other) const { return size == other.size && path == other.path; }
    };

    struct FontKeyHash {
        size_t operator()(const FontKey& key) const;
    };

    struct Entry {
        FontSetup setup;
        size_t last_used = 0;
    };

    Blend2DFontCache() = default;

    bool load_font_setup(const std::string& font_path, float font_size, FontSetup& out);
    static std::filesystem::file_time_type modification_time(const std::string& font_path);
    void evict_if_needed();

    mutable std::mutex mutex_;
    std::unordered_map<FontKey, Entry, FontKeyHash> entries_;
    // Files that failed to load, with their modification time at the failure.
    std::unordered_map<std::string, std::filesystem::file_time_type> failed_;
    size_t tick_ = 0;
    size_t max_entries_ = 32;
};

}  // namespace Hummingbird::Platform
