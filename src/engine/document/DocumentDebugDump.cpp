#include "engine/document/DocumentDebugDump.h"

#include <cstdio>
#include <fstream>
#include <memory>
#include <ostream>
#include <system_error>
#include <utility>

#include "core/utils/Log.h"
#include "core/utils/PathEncoding.h"

namespace Hummingbird::Engine::DebugDump {

namespace {
std::string numbered_name(int index, std::string_view suffix) {
    char prefix[16];
    std::snprintf(prefix, sizeof(prefix), "%03d-", index);
    return std::string(prefix) + std::string(suffix);
}
}  // namespace

Writer::Writer(std::filesystem::path directory) : directory_(std::move(directory)) {
    std::error_code error;
    std::filesystem::create_directories(directory_, error);
    if (error) {
        HB_LOG_WARN("[dump] cannot create " << Core::Utils::path_to_utf8(directory_) << ": " << error.message());
        return;
    }
    ok_ = true;
}

void Writer::write_file(const std::string& name, std::string_view bytes) const {
    // Binary: the point of the file is that it is what arrived, and text mode
    // would rewrite every line ending on Windows.
    std::ofstream out(directory_ / Core::Utils::path_from_utf8(name), std::ios::binary | std::ios::trunc);
    if (!out) {
        HB_LOG_WARN("[dump] cannot write " << name);
        return;
    }
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

void Writer::write_document(std::string_view html) {
    if (!ok_) {
        return;
    }
    const int index = next_index_++;
    const std::string name = numbered_name(index, "document.html");
    write_file(name, html);
    document_awaiting_url_ = index;
    HB_LOG_INFO("[dump] " << name << " bytes=" << html.size());
}

void Writer::note_document_url(std::string_view url) {
    if (!ok_ || document_awaiting_url_ == 0) {
        return;
    }
    write_file(numbered_name(document_awaiting_url_, "document.url.txt"), url);
    document_awaiting_url_ = 0;
}

void Writer::write_stylesheet(std::string_view url, std::string_view css) {
    if (!ok_ || !stylesheets_written_.emplace(url).second) {
        return;
    }
    const int index = next_index_++;
    const std::string name = numbered_name(index, "stylesheet.css");
    write_file(name, css);
    write_file(numbered_name(index, "stylesheet.url.txt"), url);
    HB_LOG_INFO("[dump] " << name << " bytes=" << css.size() << " url=" << url);
}

Writer* active() {
    static const std::unique_ptr<Writer> writer = []() -> std::unique_ptr<Writer> {
        const std::string directory = Core::Utils::environment_variable("HB_DEBUG_DUMP_DOCUMENTS");
        if (directory.empty()) {
            return nullptr;
        }
        auto created = std::make_unique<Writer>(Core::Utils::path_from_utf8(directory));
        if (!created->ok()) {
            return nullptr;
        }
        HB_LOG_INFO("[dump] writing received documents and stylesheets to " << directory);
        return created;
    }();
    return writer.get();
}

}  // namespace Hummingbird::Engine::DebugDump
