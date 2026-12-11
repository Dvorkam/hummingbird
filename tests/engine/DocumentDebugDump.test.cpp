// HB_DEBUG_DUMP_DOCUMENTS (T-DDG-CHALLENGE-PAGE-1 step 0): the writer behind
// the flag. What it must guarantee is that the files ARE what arrived, since
// they become regression fixtures: no line-ending translation, no truncation
// at a NUL, and a URL beside each file.

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>

#include "core/utils/PathEncoding.h"
#include "engine/document/DocumentDebugDump.h"
#include "test_utils/NonAsciiNames.h"

namespace {
namespace fs = std::filesystem;
using Hummingbird::Engine::DebugDump::Writer;

class DocumentDebugDumpTest : public ::testing::Test {
protected:
    void SetUp() override {
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        // A non-ASCII folder: the flag's value is a UTF-8 path and must be
        // opened as one (the rule in PathEncoding.h).
        root_ = fs::temp_directory_path() /
                Hummingbird::Core::Utils::path_from_utf8(std::string("hb-dump-") + info->name() + "-" +
                                                         Hummingbird::Test::kCzechName);
        std::error_code error;
        fs::remove_all(root_, error);
    }
    void TearDown() override {
        std::error_code error;
        fs::remove_all(root_, error);
    }

    std::string read(const char* name) const {
        std::ifstream in(root_ / name, std::ios::binary);
        EXPECT_TRUE(in.good()) << name << " was not written";
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    bool exists(const char* name) const {
        std::error_code error;
        return fs::exists(root_ / name, error);
    }

    fs::path root_;
};

TEST_F(DocumentDebugDumpTest, WritesTheDocumentByteForByteWithItsUrlBeside) {
    Writer writer(root_);
    ASSERT_TRUE(writer.ok());
    // CRLF, a lone LF, a NUL and a non-ASCII byte pair: each is something a
    // text-mode or C-string write would change.
    const char raw[] = "<p>a\r\nb\nc\0d\xC5\xBE</p>";
    const std::string html(raw, sizeof(raw) - 1);
    ASSERT_EQ(html.size(), 17u);
    writer.write_document(html);
    EXPECT_EQ(read("001-document.html"), html);
    EXPECT_FALSE(exists("001-document.url.txt")) << "the URL is not known until the first style pass";

    writer.note_document_url("https://example.test/a?b=c");
    EXPECT_EQ(read("001-document.url.txt"), "https://example.test/a?b=c");
}

TEST_F(DocumentDebugDumpTest, TheUrlIsWrittenOncePerDocument) {
    Writer writer(root_);
    writer.write_document("<p>one</p>");
    writer.note_document_url("https://example.test/one");
    // Every later style pass names the URL again; it must not be rewritten
    // (a pushState would otherwise replace the address the bytes came from).
    writer.note_document_url("https://example.test/pushed");
    EXPECT_EQ(read("001-document.url.txt"), "https://example.test/one");

    writer.write_document("<p>two</p>");
    writer.note_document_url("https://example.test/two");
    EXPECT_EQ(read("002-document.html"), "<p>two</p>");
    EXPECT_EQ(read("002-document.url.txt"), "https://example.test/two");
}

TEST_F(DocumentDebugDumpTest, AStylesheetIsWrittenOncePerUrlAndNumberedInArrivalOrder) {
    Writer writer(root_);
    writer.write_document("<p>page</p>");
    writer.write_stylesheet("https://example.test/a.css", "a{color:red}\r\n");
    // A restyle hands the same sheet over again.
    writer.write_stylesheet("https://example.test/a.css", "a{color:red}\r\n");
    writer.write_stylesheet("https://example.test/b.css", "b{}");

    EXPECT_EQ(read("002-stylesheet.css"), "a{color:red}\r\n");
    EXPECT_EQ(read("002-stylesheet.url.txt"), "https://example.test/a.css");
    EXPECT_EQ(read("003-stylesheet.css"), "b{}");
    EXPECT_EQ(read("003-stylesheet.url.txt"), "https://example.test/b.css");
    EXPECT_FALSE(exists("004-stylesheet.css"));
}

TEST_F(DocumentDebugDumpTest, ADirectoryThatCannotBeCreatedTurnsTheWriterOff) {
    // A FILE where the directory should be: create_directories fails.
    std::error_code error;
    fs::create_directories(root_, error);
    const fs::path blocker = root_ / "blocker";
    { std::ofstream(blocker) << "x"; }
    Writer writer(blocker / "dump");
    EXPECT_FALSE(writer.ok());
    writer.write_document("<p>x</p>");  // must be a no-op, not a crash
    writer.note_document_url("https://example.test/");
    writer.write_stylesheet("https://example.test/a.css", "a{}");
    EXPECT_FALSE(fs::exists(blocker / "dump", error));
}
}  // namespace
