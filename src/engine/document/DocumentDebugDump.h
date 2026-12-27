#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_set>

namespace Hummingbird::Engine::DebugDump {

// `HB_DEBUG_DUMP_DOCUMENTS=<directory>` writes every document body the
// pipeline parses and every linked stylesheet it styles with into that
// directory, byte for byte as received, each beside a `.url.txt` naming where
// it came from:
//
//   001-document.html     001-document.url.txt
//   002-stylesheet.css    002-stylesheet.url.txt
//
// It exists because a fixture has to be the page that failed, and some pages
// cannot be fetched a second time: DuckDuckGo's bot-check page is served to
// our browser and not to curl, so four tickets were written from a
// description of it (T-DDG-CHALLENGE-PAGE-1). With the flag set, the user's
// own session leaves the page on disk.
//
// Off by default: one environment read per process, then a cached answer.
// The directory is created when missing. Numbers count up per process in the
// order things arrived, so a run reads top to bottom as the session went.
// Each stylesheet URL is written once per process, however often the page is
// restyled. Inline `<style>` blocks are part of the document file. Built-in
// pages (about:, the error pages) are written too: they are documents.

// The writer behind the flag; a class so that a test can point one at a
// temporary directory without touching the process environment.
class Writer {
public:
    // Creates `directory` when missing. ok() is false when that failed, and
    // every write is then a no-op.
    explicit Writer(std::filesystem::path directory);

    bool ok() const { return ok_; }

    // The document body handed to the parser. Its URL is not known yet at
    // that point (the pipeline learns it with the first style pass);
    // note_document_url writes the sidecar of the latest document then, once.
    void write_document(std::string_view html);
    void note_document_url(std::string_view url);
    // One linked stylesheet as it came from the resource store.
    void write_stylesheet(std::string_view url, std::string_view css);

private:
    void write_file(const std::string& name, std::string_view bytes) const;

    std::filesystem::path directory_;
    bool ok_ = false;
    int next_index_ = 1;
    int document_awaiting_url_ = 0;  // 0: none
    std::unordered_set<std::string> stylesheets_written_;
};

// The process-wide writer named by the flag, or nullptr when the flag is
// unset (the usual case: callers test the pointer and do nothing else).
Writer* active();

}  // namespace Hummingbird::Engine::DebugDump
